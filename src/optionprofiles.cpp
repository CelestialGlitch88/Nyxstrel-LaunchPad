// A custom minecraft launcher built to run Minecraft Java, Bedrock and Rust edition.
// Copyright (C) 2026  GalacticLagg19
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
// Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
// option) any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
// implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License
// for more details.
//
// You should have received a copy of the GNU General Public License along with this program. If not, see
// <https://www.gnu.org/licenses/>.

#include "optionprofiles.hpp"
#include "launch.hpp"
#include "http.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <chrono>
#include <regex>
#include <set>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::vector<std::string> read_lines(const fs::path& file) {
    std::vector<std::string> lines;
    std::ifstream f(file);
    for (std::string l; std::getline(f, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(l);
    }
    return lines;
}

// Starting points, not rules: edit or delete them freely. Values use options.txt's own formats.
void write_starters() {
    struct S { const char* name; const char* desc; std::map<std::string, std::string> o; };
    // Keys as written by Minecraft 26.x (checked against a real options.txt). Since the graphics
    // presets replaced graphicsMode, the look is set through the individual keys.
    const S starters[] = {
        {"Performance", "Low render distance and simple graphics for weak hardware.",
         {{"renderDistance", "6"}, {"simulationDistance", "6"}, {"particles", "2"}, {"entityShadows", "false"},
          {"biomeBlendRadius", "0"}, {"mipmapLevels", "0"}, {"enableVsync", "false"}, {"maxFps", "60"}, {"ao", "false"},
          {"cutoutLeaves", "false"}, {"improvedTransparency", "false"}, {"weatherRadius", "5"}, {"entityDistanceScaling", "0.5"}}},
        {"Balanced", "A middle ground for everyday play.",
         {{"renderDistance", "12"}, {"simulationDistance", "8"}, {"particles", "1"}, {"entityShadows", "true"},
          {"biomeBlendRadius", "2"}, {"mipmapLevels", "2"}, {"enableVsync", "true"}, {"maxFps", "120"}, {"ao", "true"},
          {"cutoutLeaves", "false"}, {"improvedTransparency", "false"}, {"weatherRadius", "5"}, {"entityDistanceScaling", "1.0"}}},
        {"Recording", "Far view and full detail for videos and screenshots.",
         {{"renderDistance", "20"}, {"simulationDistance", "12"}, {"particles", "0"}, {"entityShadows", "true"},
          {"biomeBlendRadius", "5"}, {"mipmapLevels", "4"}, {"enableVsync", "true"}, {"maxFps", "60"}, {"ao", "true"},
          {"cutoutLeaves", "true"}, {"improvedTransparency", "true"}, {"weatherRadius", "10"}, {"entityDistanceScaling", "1.0"}}},
        {"PvP", "Uncapped frame rate and minimal effects.",
         {{"renderDistance", "8"}, {"simulationDistance", "5"}, {"particles", "2"}, {"entityShadows", "false"},
          {"enableVsync", "false"}, {"maxFps", "260"}, {"ao", "false"}, {"cutoutLeaves", "false"},
          {"improvedTransparency", "false"}, {"weatherRadius", "5"}}}};
    std::string err;
    for (auto& s : starters) save_profile({s.name, s.desc, s.o}, err);
}


// ---- version awareness -------------------------------------------------------------------------------
// Real release times of every Mojang version, from the version manifest, cached for a week. Gates in the
// table below are version ids; comparing release times makes snapshots and releases sortable together.
fs::path times_cache() { return minecraft_dir() / APP_DIR / "cache" / "version_times.json"; }

// Downloads Mojang's manifest and rewrites the cache. False when offline.
bool fetch_manifest_cache() {
    std::string body, err;
    json m = http_get_string("https://piston-meta.mojang.com/mc/game/version_manifest_v2.json", body, err) ? json::parse(body, nullptr, false) : json();
    if (!m.is_object() || !m.contains("versions")) return false;
    json out = json::object();
    for (auto& v : m["versions"]) out[v.value("id", "")] = v.value("releaseTime", "");
    std::error_code ec;
    fs::create_directories(times_cache().parent_path(), ec);
    std::ofstream(times_cache(), std::ios::trunc) << out.dump();
    return true;
}

void read_times_cache(std::map<std::string, std::string>& times) {
    times.clear();
    std::ifstream f(times_cache());
    json j = json::parse(f, nullptr, false);
    if (j.is_object()) for (auto& [k, v] : j.items()) if (v.is_string()) times[k] = v.get<std::string>();
}

std::map<std::string, std::string>& manifest_times() {
    static std::map<std::string, std::string> times;
    static bool loaded = false;
    if (loaded) return times;
    loaded = true;
    std::error_code ec;
    bool fresh = false;
    if (fs::exists(times_cache(), ec)) fresh = fs::file_time_type::clock::now() - fs::last_write_time(times_cache(), ec) < std::chrono::hours(24 * 7);
    if (!fresh) fetch_manifest_cache();
    read_times_cache(times);
    return times;
}

// A version missing from the cached manifest may simply be newer than the cache: look once more, online, per run.
// Returns false when it could not check (offline), so "not listed" is then not proof of anything.
bool refresh_on_miss(const std::string& id) {
    static bool tried = false, ok = false;
    auto& t = manifest_times();
    if (t.count(id)) return true;
    if (!tried) {
        tried = true;
        ok = fetch_manifest_cache();
        if (ok) read_times_cache(t);
    }
    return ok;
}

// 1 = the version is at or after `gate`, 0 = before it, -1 = can't tell (no release time known).
int at_or_after(const VersionCtx& c, const char* gate) {
    auto& t = manifest_times();
    auto g = t.find(gate);
    if (c.release_time.size() < 19 || g == t.end() || g->second.size() < 19) return -1;
    // 1.0-1.7.x predate every gate here, but 1.7.10 shipped after the first 1.8 snapshots, so dates alone misplace it.
    static const std::regex pre18("^1\\.[0-7](\\.|$)");
    if (std::regex_search(c.id, pre18) && g->second.compare(0, 7, "2014-06") >= 0) return 0;
    return c.release_time.compare(0, 19, g->second, 0, 19) >= 0 ? 1 : 0;
}

// Alpha, Beta, Classic and Infdev: ids a1.2.3_04, b1.7.3, c0.30_01c, inf-20100618, rd-132211.
bool is_old(const std::string& id) {
    static const std::regex re("^(a|b|c|inf-|rd-)[0-9]");
    return std::regex_search(id, re);
}
// The original flat schema: Alpha up to 1.6.4 (before 1.7.2's chunk render distance and per-channel sound).
bool is_flat(const VersionCtx& c) {
    static const std::regex re("^1\\.[0-6](\\.|$)");
    return is_old(c.id) || std::regex_search(c.id, re) || at_or_after(c, "1.7.2") == 0;
}

// since/until are version ids (until is exclusive). since == nullptr is a soft gate at 14w25a (1.8): before it
// the key is only written if the file already has it. era: 0 modern only, 1 modern and Alpha/Beta, 2 Alpha/Beta only.
struct Def { const char *key, *label, *kind, *note, *def, *since, *until; int era; bool soft = false, softUntil = false; };   // soft: before `since` the key is only written if the file has it
const std::vector<Def>& defs() {
    static const std::vector<Def> d = {
        {"renderDistance", "Render distance", "int", "chunks, 2-32", "12", "1.7.2", nullptr, 0},
        {"simulationDistance", "Simulation distance", "int", "chunks, 5-32", "12", "21w38a", nullptr, 0},
        {"entityDistanceScaling", "Entity distance", "float", "0.5-5.0", "1.0", nullptr, nullptr, 0},
        {"particles", "Particles", "enum", "0 all, 1 decreased, 2 minimal", "0", nullptr, nullptr, 0},
        {"entityShadows", "Entity shadows", "bool", "", "true", nullptr, nullptr, 0},
        {"biomeBlendRadius", "Biome blend", "int", "0-7", "2", "18w15a", nullptr, 0},
        {"mipmapLevels", "Mipmap levels", "int", "0-4", "4", nullptr, nullptr, 0},
        {"enableVsync", "VSync", "bool", "", "true", nullptr, nullptr, 0},
        {"maxFps", "Max frame rate", "int", "10-260, 260 = unlimited", "120", nullptr, nullptr, 0},
        {"ao", "Smooth lighting", "bool", "", "true", nullptr, nullptr, 1},
        {"graphicsMode", "Graphics", "enum", "0 fast, 1 fancy, 2 fabulous", "1", "20w27a", "26.3", 0, false, true},   // 26.3 exposed the graphics preset button; 26.4 files have graphicsPreset and no graphicsMode
        {"fancyGraphics", "Fancy graphics", "bool", "", "true", nullptr, "20w27a", 1},
        {"renderClouds", "Clouds", "text", "true, false or fast", "true", "14w25a", nullptr, 0},
        {"clouds", "Clouds", "bool", "", "true", nullptr, "14w25a", 0},
        {"guiScale", "GUI scale", "int", "0 = auto", "0", nullptr, nullptr, 0},
        {"gamma", "Brightness", "float", "0-1", "0.5", nullptr, nullptr, 0},
        {"fov", "Field of view", "float", "-1..1, degrees = 70 + 40 x value", "0.0", nullptr, nullptr, 0},
        {"fullscreen", "Fullscreen", "bool", "", "false", nullptr, nullptr, 0},
        {"bobView", "View bobbing", "bool", "", "true", nullptr, nullptr, 1},
        {"attackIndicator", "Attack indicator", "enum", "0 off, 1 crosshair, 2 hotbar", "1", "15w31a", nullptr, 0},
        {"screenEffectScale", "Distortion effects", "float", "0-1", "1.0", nullptr, nullptr, 0},
        {"fovEffectScale", "FOV effects", "float", "0-1", "1.0", nullptr, nullptr, 0},
        {"darknessEffectScale", "Darkness pulsing", "float", "0-1", "1.0", "22w15a", nullptr, 0},
        {"cutoutLeaves", "Cutout leaves", "bool", "26.x", "true", "26.1", nullptr, 0},
        {"improvedTransparency", "Improved transparency", "bool", "26.x", "false", "26.1", nullptr, 0},
        {"weatherRadius", "Weather radius", "int", "26.x", "10", "26.1", nullptr, 0},
        {"soundCategory_master", "Master volume", "float", "0-1", "1.0", "1.7.2", nullptr, 0},
        {"soundCategory_music", "Music", "float", "0-1", "1.0", "1.7.2", nullptr, 0},
        {"soundCategory_record", "Jukebox/Note blocks", "float", "0-1", "1.0", "1.7.2", nullptr, 0},
        {"soundCategory_weather", "Weather", "float", "0-1", "1.0", "1.7.2", nullptr, 0},
        {"soundCategory_block", "Blocks", "float", "0-1", "1.0", "1.7.2", nullptr, 0},
        {"soundCategory_hostile", "Hostile creatures", "float", "0-1", "1.0", "1.7.2", nullptr, 0},
        {"soundCategory_neutral", "Friendly creatures", "float", "0-1", "1.0", "1.7.2", nullptr, 0},
        {"soundCategory_player", "Players", "float", "0-1", "1.0", "1.7.2", nullptr, 0},
        {"soundCategory_ambient", "Ambient/Environment", "float", "0-1", "1.0", "1.7.2", nullptr, 0},
        {"showSubtitles", "Subtitles", "bool", "", "false", nullptr, nullptr, 0},
        {"directionalAudio", "Directional audio", "bool", "", "false", "22w11a", nullptr, 0},
        {"mouseSensitivity", "Mouse sensitivity", "float", "0-1", "0.5", nullptr, nullptr, 1},
        {"invertYMouse", "Invert mouse", "bool", "", "false", nullptr, nullptr, 1},
        {"toggleSprint", "Toggle sprint", "bool", "", "false", nullptr, nullptr, 0},
        {"toggleCrouch", "Toggle crouch", "bool", "", "false", nullptr, nullptr, 0},
        {"autoJump", "Auto-jump", "bool", "", "true", nullptr, nullptr, 0},
        {"rawMouseInput", "Raw input", "bool", "", "true", nullptr, nullptr, 0},
        {"discrete_mouse_scroll", "Discrete scrolling", "bool", "", "false", nullptr, nullptr, 0},
        {"mouseWheelSensitivity", "Scroll sensitivity", "float", "", "1.0", "18w21a", nullptr, 0},
        {"chatOpacity", "Chat text opacity", "float", "0-1", "1.0", nullptr, nullptr, 0},
        {"chatScale", "Chat text size", "float", "0-1", "1.0", nullptr, nullptr, 0},
        {"chatWidth", "Chat width", "float", "0-1", "1.0", nullptr, nullptr, 0},
        {"chatHeightFocused", "Focused chat height", "float", "0-1", "1.0", nullptr, nullptr, 0},
        {"chatHeightUnfocused", "Unfocused chat height", "float", "0-1", "0.4375", nullptr, nullptr, 0},
        {"chatLineSpacing", "Line spacing", "float", "0-1", "0.0", nullptr, nullptr, 0},
        {"textBackgroundOpacity", "Text background opacity", "float", "0-1", "0.5", nullptr, nullptr, 0},
        {"chatColors", "Chat colors", "bool", "", "true", nullptr, nullptr, 0},
        {"chatLinks", "Web links", "bool", "", "true", nullptr, nullptr, 0},
        {"autoSuggestions", "Command suggestions", "bool", "", "true", "17w47a", nullptr, 0},
        {"hideMatchedNames", "Hide matched names", "bool", "", "true", "1.16.4-rc1", nullptr, 0},
        {"reducedDebugInfo", "Reduced debug info", "bool", "", "false", nullptr, nullptr, 0},
        {"hideLightningFlashes", "Hide lightning flashes", "bool", "", "false", "21w37a", nullptr, 0},
        {"pauseOnLostFocus", "Pause on lost focus", "bool", "", "true", nullptr, nullptr, 0},
        {"advancedItemTooltips", "Advanced tooltips (F3+H)", "bool", "", "false", nullptr, nullptr, 0},
        {"forceUnicodeFont", "Force Unicode font", "bool", "", "false", nullptr, nullptr, 0},
        {"narrator", "Narrator", "enum", "0 off, 1 all, 2 chat, 3 system", "0", "17w06a", nullptr, 0},
        {"darkMojangStudiosBackground", "Dark loading background", "bool", "", "false", "21w13a", nullptr, 0},
        {"allowServerListing", "Allow server listings", "bool", "", "true", "1.18-pre2", nullptr, 0},
        {"realmsNotifications", "Realms notifications", "bool", "", "true", nullptr, nullptr, 0},
        {"skipMultiplayerWarning", "Skip multiplayer warning", "bool", "", "false", "1.15.2-pre1", nullptr, 0},
        {"showAutosaveIndicator", "Autosave indicator", "bool", "", "true", "21w42a", nullptr, 0},
        {"modelPart_cape", "Skin: cape", "bool", "", "true", nullptr, nullptr, 0},
        {"modelPart_jacket", "Skin: jacket", "bool", "", "true", nullptr, nullptr, 0},
        {"modelPart_left_sleeve", "Skin: left sleeve", "bool", "", "true", nullptr, nullptr, 0},
        {"modelPart_right_sleeve", "Skin: right sleeve", "bool", "", "true", nullptr, nullptr, 0},
        {"modelPart_left_pants_leg", "Skin: left pants leg", "bool", "", "true", nullptr, nullptr, 0},
        {"modelPart_right_pants_leg", "Skin: right pants leg", "bool", "", "true", nullptr, nullptr, 0},
        {"modelPart_hat", "Skin: hat", "bool", "", "true", nullptr, nullptr, 0},
        {"mainHand", "Main hand", "text", "left or right", "right", "15w31a", nullptr, 0},
        {"lang", "Language", "text", "e.g. en_us", "en_us", nullptr, nullptr, 0},
        {"difficulty", "Difficulty", "enum", "0 peaceful .. 3 hard", "2", nullptr, nullptr, 1},
        // From a 26.4 options.txt. Their first-appearance versions aren't known, so before 26.1 they are written only if the file has them.
        {"soundCategory_voice", "Voice/Speech", "float", "0-1", "1.0", "1.19", nullptr, 0, true},
        {"soundCategory_ui", "UI sounds", "float", "0-1", "1.0", "26.1", nullptr, 0, true},
        {"graphicsPreset", "Graphics preset", "text", "fast, fancy, fabulous or custom", "\"custom\"", "26.3", nullptr, 0, true},
        {"chunkSectionFadeInTime", "Chunk fade-in time", "float", "seconds", "0.75", "26.1", nullptr, 0, true},
        {"cloudRange", "Cloud range", "int", "chunks", "32", "26.1", nullptr, 0, true},
        {"improvedFog", "Improved fog", "bool", "", "true", "26.1", nullptr, 0, true},
        {"inactivityFpsLimit", "Inactivity FPS limit", "text", "minimized or afk", "\"afk\"", "1.19", nullptr, 0, true},
        {"textureFiltering", "Texture filtering", "enum", "0 none .. 3", "0", "26.1", nullptr, 0, true},
        {"maxAnisotropyBit", "Anisotropic filtering", "int", "bit exponent", "2", "26.1", nullptr, 0, true},
        {"glintSpeed", "Enchant glint speed", "float", "0-1", "0.5", "1.19", nullptr, 0, true},
        {"glintStrength", "Enchant glint strength", "float", "0-1", "0.75", "1.19", nullptr, 0, true},
        {"vignette", "Vignette", "bool", "", "true", "26.1", nullptr, 0, true},
        {"exclusiveFullscreen", "Exclusive fullscreen", "bool", "", "false", "26.1", nullptr, 0, true},
        {"preferredGraphicsBackend", "Graphics backend", "text", "default or a backend name", "\"default\"", "26.1", nullptr, 0, true},
        {"preferDXGIPresent", "Prefer DXGI present", "bool", "Windows", "false", "26.1", nullptr, 0, true},
        {"prioritizeChunkUpdates", "Chunk builder", "enum", "0 threaded, 1 semi, 2 fully blocking", "0", "21w37a", nullptr, 0},
        {"japaneseGlyphVariants", "Japanese glyph variants", "bool", "", "false", "1.19", nullptr, 0, true},
        {"damageTiltStrength", "Damage tilt", "float", "0-1", "1.0", "1.19", nullptr, 0, true},
        {"highContrast", "High contrast", "bool", "", "false", "1.19", nullptr, 0, true},
        {"highContrastBlockOutline", "High contrast block outline", "bool", "", "false", "1.19", nullptr, 0, true},
        {"narratorHotkey", "Narrator hotkey", "bool", "", "true", "23w33a", nullptr, 0},
        {"touchscreen", "Touchscreen mode", "bool", "", "false", "1.19", nullptr, 0, true},
        {"invertXMouse", "Invert horizontal mouse", "bool", "", "false", "26.1", nullptr, 0, true},
        {"toggleAttack", "Toggle attack", "bool", "", "false", "26.1", nullptr, 0, true},
        {"toggleUse", "Toggle use", "bool", "", "false", "26.1", nullptr, 0, true},
        {"sprintWindow", "Sprint window", "int", "ticks", "7", "26.1", nullptr, 0, true},
        {"rotateWithMinecart", "Rotate with minecart", "bool", "", "false", "1.19", nullptr, 0, true},
        {"operatorItemsTab", "Operator items tab", "bool", "", "false", "1.19", nullptr, 0, true},
        {"hideSplashTexts", "Hide splash texts", "bool", "", "false", "1.19", nullptr, 0, true},
        {"chatVisibility", "Chat visibility", "enum", "0 shown, 1 commands only, 2 hidden", "0", "1.19", nullptr, 0, true},
        {"chatLinksPrompt", "Confirm web links", "bool", "", "true", "1.19", nullptr, 0, true},
        {"chatDelay", "Chat delay", "float", "seconds", "0.0", "1.19", nullptr, 0, true},
        {"backgroundForChatOnly", "Background for chat only", "bool", "", "true", "1.19", nullptr, 0, true},
        {"hideServerAddress", "Hide server address", "bool", "", "false", "1.19", nullptr, 0, true},
        {"notificationDisplayTime", "Notification time", "float", "x default", "1.0", "1.19", nullptr, 0, true},
        {"saveChatDrafts", "Save chat drafts", "bool", "", "false", "26.1", nullptr, 0, true},
        {"onlyShowSecureChat", "Only show secure chat", "bool", "", "false", "1.19", nullptr, 0, true},
        {"sharePresence", "Share presence", "text", "all, friends or none", "\"all\"", "26.1", nullptr, 0, true},
        {"inGameNotification", "In-game notification", "bool", "", "false", "26.1", nullptr, 0, true},
        {"allowCursorChanges", "Allow cursor changes", "bool", "", "true", "26.1", nullptr, 0, true},
        {"quitShortcuts", "Quit shortcuts", "bool", "", "true", "26.1", nullptr, 0, true},
        {"ctrlClickEmulatesRightClick", "Ctrl-click = right click", "bool", "macOS", "false", "26.1", nullptr, 0, true},
        {"useNativeTransport", "Native transport", "bool", "", "true", "1.19", nullptr, 0, true},
        {"syncChunkWrites", "Synchronous chunk writes", "bool", "", "false", "1.19", nullptr, 0, true},
        {"panoramaScrollSpeed", "Panorama speed", "float", "", "1.0", "1.19", nullptr, 0, true},
        {"menuBackgroundBlurriness", "Menu background blur", "int", "0-10", "1", "1.19", nullptr, 0, true},
        {"musicToast", "Music toast", "text", "never, pause_and_toast or toast", "\"never\"", "26.1", nullptr, 0, true},
        {"musicFrequency", "Music frequency", "text", "DEFAULT, FREQUENT or CONSTANT", "\"CONSTANT\"", "26.1", nullptr, 0, true},
        {"macFullscreenMenuVisibility", "Mac fullscreen menu bar", "bool", "macOS", "false", "26.1", nullptr, 0, true},
        {"glDebugVerbosity", "OpenGL debug verbosity", "int", "0-4", "1", "1.13-pre2", nullptr, 0},
        {"debugGuiScale", "Debug GUI scale", "int", "-1 = same as GUI", "-1", "26.1", nullptr, 0, true},
        {"overrideWidth", "Window width override", "int", "0 = none", "0", nullptr, nullptr, 0},
        {"overrideHeight", "Window height override", "int", "0 = none", "0", nullptr, nullptr, 0},
        {"soundDevice", "Sound device", "text", "empty = default", "\"\"", "21w37a", nullptr, 0},
        // Alpha / Beta / Classic only. Which of these a given build has varies, so they are written only if the file has them.
        {"viewDistance", "Render distance", "enum", "0 far, 1 normal, 2 short, 3 tiny", "1", nullptr, "1.7.2", 2},
        {"music", "Music", "float", "0-1", "1.0", nullptr, "1.7.2", 2},
        {"sound", "Sound", "float", "0-1", "1.0", nullptr, "1.7.2", 2},
        {"anaglyph3d", "3D anaglyph", "bool", "", "false", nullptr, nullptr, 2},
        {"fpsLimit", "Frame rate limit", "enum", "0 max, 1 balanced, 2 power saver", "0", nullptr, nullptr, 2},
        {"limitFramerate", "Limit frame rate", "bool", "", "false", nullptr, nullptr, 2},
    };
    return d;
}

enum class Fit { Yes, No, Maybe };   // Maybe: write only if the file already has the key
Fit fit_of(const Def& d, const VersionCtx& c) {
    if (is_old(c.id)) return d.era == 0 ? Fit::No : Fit::Maybe;
    if (d.era == 2 && !is_flat(c)) return Fit::No;
    Fit r = Fit::Yes;
    int s = at_or_after(c, d.since ? d.since : "14w25a");
    if (s < 0 || (s == 0 && (!d.since || d.soft))) r = Fit::Maybe;
    else if (s == 0) return Fit::No;
    if (d.until) {
        int u = at_or_after(c, d.until);
        if (u < 0) r = Fit::Maybe;
        else if (u == 1) { if (!d.softUntil) return Fit::No; r = Fit::Maybe; }
    }
    return r;
}


// ---- LWJGL 2 keycodes (before 17w43a) <-> the key.* names used since ---------------------------------
const std::map<std::string, int>& key_codes() {
    static std::map<std::string, int> m = [] {
        std::map<std::string, int> k;
        const char* letters = "qwertyuiop";  int row1[] = {16,17,18,19,20,21,22,23,24,25};
        for (int i = 0; i < 10; ++i) k[std::string("key.keyboard.") + letters[i]] = row1[i];
        const char* r2 = "asdfghjkl"; for (int i = 0; i < 9; ++i) k[std::string("key.keyboard.") + r2[i]] = 30 + i;
        const char* r3 = "zxcvbnm";   for (int i = 0; i < 7; ++i) k[std::string("key.keyboard.") + r3[i]] = 44 + i;
        for (int d = 1; d <= 9; ++d) k["key.keyboard." + std::to_string(d)] = 1 + d;
        k["key.keyboard.0"] = 11;
        for (int f = 1; f <= 10; ++f) k["key.keyboard.f" + std::to_string(f)] = 58 + f;
        k["key.keyboard.f11"] = 87; k["key.keyboard.f12"] = 88;
        const std::pair<const char*, int> o[] = {{"escape",1},{"minus",12},{"equal",13},{"backspace",14},{"tab",15},{"left.bracket",26},
            {"right.bracket",27},{"enter",28},{"left.control",29},{"semicolon",39},{"apostrophe",40},{"grave.accent",41},{"left.shift",42},
            {"backslash",43},{"comma",51},{"period",52},{"slash",53},{"right.shift",54},{"left.alt",56},{"space",57},{"caps.lock",58},
            {"right.control",157},{"right.alt",184},{"home",199},{"up",200},{"page.up",201},{"left",203},{"right",205},{"end",207},
            {"down",208},{"page.down",209},{"insert",210},{"delete",211},{"unknown",0}};
        for (auto& e : o) k[std::string("key.keyboard.") + e.first] = e.second;
        k["key.mouse.left"] = -100; k["key.mouse.right"] = -99; k["key.mouse.middle"] = -98;
        for (int b = 4; b <= 8; ++b) k["key.mouse." + std::to_string(b)] = -100 + (b - 1);
        return k;
    }();
    return m;
}
std::string key_to_legacy(const std::string& v) {   // "key.keyboard.w" -> "17"; "" if unknown
    auto& m = key_codes(); auto it = m.find(v);
    return it == m.end() ? "" : std::to_string(it->second);
}
std::string key_from_legacy(const std::string& v) {  // "17" -> "key.keyboard.w"
    char* end = nullptr; long n = std::strtol(v.c_str(), &end, 10);
    if (v.empty() || *end) return "";
    for (auto& [name, code] : key_codes()) if (code == n) return name;
    return "";
}
bool lower_case_lang(const std::string& v) { for (char c : v) if (std::isupper(static_cast<unsigned char>(c))) return false; return true; }

const Def* find_def(const std::string& key);

// A value spelled the way `v` expects it (keybind format, gamma limits, string quoting, language casing).
// Returns false to drop the option, with the reason in `why`.
bool fix_value(const std::string& key, std::string& val, const VersionCtx& v, const std::map<std::string, std::string>& existing, std::string& why) {
    if (key.rfind("key_", 0) == 0 && val.find(':') == std::string::npos) {   // keybinds: LWJGL 2 numbers before 17w43a, names after
        int s = at_or_after(v, "17w43a");
        bool isName = val.rfind("key.", 0) == 0;
        if (s == 0 && isName) { std::string c = key_to_legacy(val); if (c.empty()) { why = "no pre-1.13 keycode for " + val; return false; } val = c; }
        else if (s == 1 && !isName) { std::string n = key_from_legacy(val); if (n.empty()) { why = "unknown keycode " + val; return false; } val = n; }
    } else if (key == "gamma" && at_or_after(v, "1.19") == 1) {   // 1.19+ rejects values outside 0-1 and resets them
        double g = std::atof(val.c_str());
        if (g > 1.0 || g < 0.0) { val = g > 1.0 ? "1.0" : "0.0"; why = "clamped to 0-1 (1.19+ rejects values outside it)"; }
    } else if (key == "lang") {   // mimic the file's casing (en_US vs en_us); it changed mid-history
        auto e = existing.find("lang");
        if (e == existing.end()) { why = "language: no existing value to match the casing of"; return false; }
        size_t u = val.find('_');
        if (u != std::string::npos) {
            std::string lo = val, up = val.substr(u + 1);
            for (auto& ch : lo) ch = std::tolower(static_cast<unsigned char>(ch));
            for (auto& ch : up) ch = std::toupper(static_cast<unsigned char>(ch));
            val = lower_case_lang(e->second) ? lo : lo.substr(0, u + 1) + up;
        }
    } else if (const Def* d = find_def(key); d && std::string(d->kind) == "text" && key != "lang") {   // quoted strings from 1.19 on (as in 26.4), bare words before
        bool quoted = val.size() >= 2 && val.front() == '"';
        std::string bare = quoted ? val.substr(1, val.size() - 2) : val;
        int s = at_or_after(v, "1.19");
        if (s == 1) val = "\"" + bare + "\""; else if (s == 0) val = bare;
    }
    return true;
}

const Def* find_def(const std::string& key) {
    for (auto& d : defs()) if (key == d.key) return &d;
    return nullptr;
}

bool truthy(const std::string& v) { return v == "true" || v == "1" || v == "2"; }

} // namespace

fs::path profiles_dir() { return minecraft_dir() / APP_DIR / "option_profiles"; }

bool valid_profile_name(const std::string& n) {
    if (n.empty() || n.size() > 60 || n.front() == '.' || n.front() == ' ') return false;
    return std::all_of(n.begin(), n.end(), [](unsigned char c) { return std::isalnum(c) || c == ' ' || c == '-' || c == '_' || c == '.'; });
}

std::vector<std::string> list_profiles() {
    std::error_code ec;
    if (!fs::exists(profiles_dir(), ec)) write_starters();
    std::vector<std::string> out;
    for (fs::directory_iterator it(profiles_dir(), ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".json") out.push_back(it->path().stem().string());
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
    return out;
}

bool load_profile(const std::string& name, OptionProfile& out) {
    if (!valid_profile_name(name)) return false;
    std::ifstream f(profiles_dir() / (name + ".json"));
    json j = json::parse(f, nullptr, false);
    if (!j.is_object()) return false;
    out = OptionProfile{};
    out.name = name;
    out.description = j.value("description", "");
    if (j.contains("options") && j["options"].is_object())
        for (auto& [k, v] : j["options"].items()) out.options[k] = v.is_string() ? v.get<std::string>() : v.dump();
    return true;
}

bool save_profile(const OptionProfile& p, std::string& err) {
    if (!valid_profile_name(p.name)) { err = "profile names may use letters, digits, spaces, - _ and ."; return false; }
    std::error_code ec;
    fs::create_directories(profiles_dir(), ec);
    std::ofstream f(profiles_dir() / (p.name + ".json"), std::ios::trunc);
    if (!f) { err = "cannot write the profile file"; return false; }
    f << json{{"description", p.description}, {"options", p.options}}.dump(2);
    return true;
}

bool delete_profile(const std::string& name, std::string& err) {
    if (!valid_profile_name(name)) { err = "bad profile name"; return false; }
    std::error_code ec;
    if (!fs::remove(profiles_dir() / (name + ".json"), ec)) { err = "no such profile"; return false; }
    return true;
}

int minecraft_version_known(const std::string& id) {
    bool checked = refresh_on_miss(id);
    auto& t = manifest_times();
    if (t.count(id)) return 1;
    return checked && !t.empty() ? 0 : -1;   // "unknown" only when the manifest was really consulted
}

VersionCtx version_ctx(const std::string& mcId, const std::string& fallback) {
    VersionCtx v;
    v.id = mcId;
    refresh_on_miss(mcId);
    auto& t = manifest_times();
    auto it = t.find(mcId);
    v.release_time = it != t.end() ? it->second : fallback;
    return v;
}

std::vector<OptionInfo> option_catalog(const VersionCtx& v) {
    std::vector<OptionInfo> out;
    for (auto& d : defs())
    {
        Fit f = fit_of(d, v);
        if (f == Fit::No) continue;
        if (f == Fit::Maybe && d.soft && d.since && at_or_after(v, d.since) == 0) continue;   // a newer key this version certainly lacks
        if (f == Fit::Maybe && d.softUntil && d.until && at_or_after(v, d.until) == 1) continue;   // replaced in this version
        out.push_back({d.key, d.label, d.kind, d.note, d.def});
    }
    return out;
}

std::map<std::string, std::string> translate_options(const std::map<std::string, std::string>& in, const VersionCtx& v,
                                                     const std::map<std::string, std::string>& existing,
                                                     std::vector<std::string>* notes) {
    std::map<std::string, std::string> w = in;
    auto has = [&](const char* k) { return w.count(k) > 0; };
    auto def_fit = [&](const char* k) { const Def* d = find_def(k); return d ? fit_of(*d, v) : Fit::No; };
    // The same setting under another name or format in other eras.
    if (has("graphicsMode") && def_fit("graphicsMode") == Fit::No && def_fit("fancyGraphics") != Fit::No) {
        if (!has("fancyGraphics")) w["fancyGraphics"] = w["graphicsMode"] != "0" ? "true" : "false";
        w.erase("graphicsMode");
    }
    if (has("fancyGraphics") && def_fit("fancyGraphics") == Fit::No && def_fit("graphicsMode") != Fit::No) {
        if (!has("graphicsMode")) w["graphicsMode"] = truthy(w["fancyGraphics"]) ? "1" : "0";
        w.erase("fancyGraphics");
    }
    if (has("renderClouds") && def_fit("renderClouds") == Fit::No && def_fit("clouds") != Fit::No) {
        if (!has("clouds")) w["clouds"] = w["renderClouds"] == "false" ? "false" : "true";
        w.erase("renderClouds");
    }
    if (has("clouds") && def_fit("clouds") == Fit::No && def_fit("renderClouds") != Fit::No) {
        if (!has("renderClouds")) w["renderClouds"] = w["clouds"];
        w.erase("clouds");
    }
    if (is_flat(v)) {   // before 1.7.2: four render steps, and just music + sound volumes
        if (has("renderDistance")) {
            int rd = std::atoi(w["renderDistance"].c_str());
            if (!has("viewDistance")) w["viewDistance"] = rd >= 16 ? "0" : rd >= 8 ? "1" : rd >= 4 ? "2" : "3";
            w.erase("renderDistance");
        }
        if (has("soundCategory_music") && !has("music")) w["music"] = w["soundCategory_music"];
        if (has("soundCategory_master") && !has("sound")) { w["sound"] = w["soundCategory_master"]; if (notes) notes->push_back("sound: taken from the master volume (approximate, the old schema has one effects slider)"); }
    } else {   // 1.7.2 and later have a chunk count and per-channel volumes
        if (has("viewDistance") && !has("renderDistance")) {
            const char* chunks[] = {"16", "8", "6", "4"};   // far, normal, short, tiny
            int vd = std::atoi(w["viewDistance"].c_str());
            w["renderDistance"] = chunks[vd >= 0 && vd <= 3 ? vd : 1];
        }
        w.erase("viewDistance");
        if (has("music") && !has("soundCategory_music")) w["soundCategory_music"] = w["music"];
        if (has("sound") && !has("soundCategory_master")) w["soundCategory_master"] = w["sound"];
        w.erase("music"); w.erase("sound");
    }
    std::map<std::string, std::string> out;
    for (auto& [k, val] : w) {
        const Def* d = find_def(k);
        Fit f = d ? fit_of(*d, v) : Fit::Maybe;
        if (f == Fit::No) { if (notes) notes->push_back("skipped " + k + ": not in " + v.id); continue; }
        if (f == Fit::Maybe && !existing.count(k)) { if (notes) notes->push_back("skipped " + k + ": not in this " + v.id + " options.txt"); continue; }
        std::string why, nv = val;
        if (!fix_value(k, nv, v, existing, why)) { if (notes) notes->push_back("skipped " + k + ": " + why); continue; }
        if (!why.empty() && notes) notes->push_back(k + ": " + why);
        out[k] = nv;
    }
    return out;
}

bool apply_profile(const OptionProfile& p, const fs::path& gameDir, int& changed, std::string& err,
                   std::vector<std::string>* report, int dataVersion, const VersionCtx* ver) {
    changed = 0;
    fs::path file = gameDir / "options.txt", tmp = gameDir / "options.txt.mcl-tmp";
    std::error_code ec;
    fs::create_directories(gameDir, ec);

    std::vector<std::string> lines = read_lines(file);
    std::map<std::string, std::string> remaining = p.options;
    if (ver) {   // spell the profile the way this Minecraft version does
        std::map<std::string, std::string> existing;
        for (auto& l : lines) { size_t c = l.find(':'); if (c != std::string::npos && c > 0) existing[l.substr(0, c)] = l.substr(c + 1); }
        std::vector<std::string> notes;
        remaining = translate_options(p.options, *ver, existing, &notes);
        if (report) for (auto& n : notes) report->push_back(n);
    }
    remaining.erase("version");
    bool hasVersion = false;
    for (auto& line : lines) {
        size_t c = line.find(':');
        if (c == std::string::npos) continue;
        std::string key = line.substr(0, c);
        if (key == "version") hasVersion = true;
        auto it = remaining.find(key);
        if (it == remaining.end()) continue;
        if (line.substr(c + 1) != it->second) {
            if (report) report->push_back(key + ": " + line.substr(c + 1) + " -> " + it->second);
            line = key + ":" + it->second;
            ++changed;
        }
        remaining.erase(it);
    }
    for (auto& [k, v] : remaining) {
        if (report) report->push_back(k + ": (not set) -> " + v);
        lines.push_back(k + ":" + v);
        ++changed;
    }
    if (!hasVersion && dataVersion > 0) {   // without it the game runs every old-format fixer over the file
        lines.insert(lines.begin(), "version:" + std::to_string(dataVersion));
        if (report) report->push_back("version: (missing) -> " + std::to_string(dataVersion));
        ++changed;
    }
    if (changed == 0) return true;

    fs::path backup = gameDir / "options.txt.mcl-backup";
    if (fs::exists(file, ec) && !fs::exists(backup, ec)) fs::copy_file(file, backup, ec);   // keep your original once

    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) { err = "cannot write " + tmp.string(); return false; }
        for (auto& l : lines) f << l << "\n";
    }
    fs::rename(tmp, file, ec);
    if (ec) { err = "cannot replace " + file.string() + ": " + ec.message(); return false; }
    return true;
}

std::map<std::string, std::string> capture_options(const fs::path& gameDir) {
    std::map<std::string, std::string> out;
    for (auto& line : read_lines(gameDir / "options.txt")) {
        size_t c = line.find(':');
        if (c == std::string::npos || c == 0) continue;
        std::string k = line.substr(0, c);
        if (k != "version" && !is_debug_option(k)) out[k] = line.substr(c + 1);
    }
    return out;
}

bool is_debug_option(const std::string& key) { return lower(key).find("debug") != std::string::npos; }

const std::vector<std::string>& option_categories() {
    static const std::vector<std::string> c = {"Video", "Music & Sounds", "Online", "Controls", "Chat",
                                               "Accessibility / interface", "Skin", "Game"};
    return c;
}

std::string option_category(const std::string& k) {
    static const std::set<std::string> sounds = {"soundDevice", "directionalAudio", "showSubtitles", "musicToast", "musicFrequency"};
    static const std::set<std::string> online = {"allowServerListing", "realmsNotifications", "sharePresence", "telemetryOptInExtra",
        "skipMultiplayerWarning", "joinedFirstServer", "lastServer", "hideServerAddress", "useNativeTransport", "inGameNotification"};
    static const std::set<std::string> controls = {"mouseSensitivity", "invertXMouse", "invertYMouse", "discrete_mouse_scroll",
        "mouseWheelSensitivity", "toggleCrouch", "toggleSprint", "toggleAttack", "toggleUse", "sprintWindow", "autoJump",
        "rotateWithMinecart", "allowCursorChanges", "quitShortcuts", "ctrlClickEmulatesRightClick", "attackIndicator",
        "rawMouseInput", "touchscreen"};
    static const std::set<std::string> chat = {"autoSuggestions", "hideMatchedNames", "onlyShowSecureChat", "saveChatDrafts",
        "textBackgroundOpacity", "backgroundForChatOnly", "notificationDisplayTime", "narrator", "narratorHotkey"};
    static const std::set<std::string> access = {"bobView", "damageTiltStrength", "screenEffectScale", "fovEffectScale",
        "darknessEffectScale", "highContrast", "highContrastBlockOutline", "hideLightningFlashes", "hideSplashTexts",
        "darkMojangStudiosBackground", "menuBackgroundBlurriness", "panoramaScrollSpeed", "glintSpeed", "glintStrength",
        "forceUnicodeFont", "japaneseGlyphVariants", "operatorItemsTab", "advancedItemTooltips", "pauseOnLostFocus",
        "inactivityFpsLimit"};
    static const std::set<std::string> game = {"resourcePacks", "incompatibleResourcePacks", "lang", "tutorialStep", "version",
        "startedCleanly", "syncChunkWrites", "showAutosaveIndicator", "onboardAccessibility"};
    if (k.rfind("key_", 0) == 0 || controls.count(k)) return "Controls";
    if (k.rfind("soundCategory_", 0) == 0 || sounds.count(k)) return "Music & Sounds";
    if (online.count(k)) return "Online";
    if (k.rfind("chat", 0) == 0 || chat.count(k)) return "Chat";
    if (k.rfind("modelPart_", 0) == 0 || k == "mainHand") return "Skin";
    if (access.count(k)) return "Accessibility / interface";
    if (game.count(k)) return "Game";
    return "Video";   // fov, renderDistance, maxFps, guiScale, ...
}
