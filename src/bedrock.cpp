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

#include "bedrock.hpp"
#include "launch.hpp"
#include "proc.hpp"
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <iostream>

namespace fs = std::filesystem;

namespace {

const char* UPSTREAM = "https://github.com/minecraft-linux/mcpelauncher-manifest.git";
const char* GPLAY_REPO = "https://github.com/minecraft-linux/Google-Play-API.git";   // Apache-2.0
const char* PLAY_APP = "com.mojang.minecraftpe";
const char* SIGNIN_URL =
    "https://accounts.google.com/embedded/setup/v2/android?source=com.android.settings&xoauth_display_name="
    "Android%20Phone&canFrp=1&canSk=1&lang=en&langCountry=en_us&hl=en-US&cc=us";

fs::path root_dir() { return minecraft_dir() / APP_DIR / "bedrock"; }
fs::path client_bin() { return root_dir() / "install" / "bin" / "mcpelauncher-client"; }
fs::path game_dir() { return root_dir() / "game"; }
fs::path gplay_dir() { return root_dir() / "gplay"; }   // gplaydl keeps its files in its working directory
fs::path gplay_bin(const char* name) { return root_dir() / "install" / "bin" / name; }

// Working folder for the Google Play tools: owner-only, with a device profile for a 64-bit PC.
fs::path prepare_gplay_dir() {
    fs::path d = gplay_dir();
    std::error_code ec;
    fs::create_directories(d, ec);
    fs::permissions(d, fs::perms::owner_all, fs::perm_options::replace, ec);
    if (!fs::exists(d / "device.conf")) std::ofstream(d / "device.conf") << "config.native_platforms = [\n    x86_64\n]\n";
    return d;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

bool ends_with(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

const char* BUILD_DEPS =
    "sudo apt install git cmake ninja-build clang libpng-dev zlib1g-dev libssl-dev libx11-dev libxi-dev "
    "libxrandr-dev libxcursor-dev libxinerama-dev libxss-dev libudev-dev libevdev-dev libegl1-mesa-dev "
    "libgl1-mesa-dev libcurl4-openssl-dev libasound2-dev libpulse-dev libwayland-dev libxkbcommon-dev "
    "libdecor-0-dev libprotobuf-dev protobuf-compiler libabsl-dev";

// Pulls the files the client needs out of one APK (unzip exits 11 when a pattern matches nothing,
// which is normal for split APKs, so that is not treated as a failure).
bool unpack_apk(const fs::path& apk, const fs::path& dest) {
    for (const char* pattern : {"AndroidManifest.xml", "assets/*", "lib/x86_64/*"}) {
        std::string sink;   // unzip prints a "filename not matched" caution for patterns a split APK lacks
        int rc = spawn({"unzip", "-o", "-q", fs::absolute(apk).string(), pattern, "-d", dest.string()}, &sink);
        if (rc != 0 && rc != 1 && rc != 11) return false;
    }
    return true;
}

} // namespace

int bedrock_build(const std::string& urlArg, std::string& err) {
    for (const char* tool : {"git", "cmake", "ninja", "clang++"})
        if (!on_path(tool)) { err = std::string("missing ") + tool + ". Install the build tools with:\n  " + BUILD_DEPS; return -1; }

    fs::path root = root_dir(), src = root / "src", bld = root / "build", inst = root / "install";
    std::error_code ec;
    fs::create_directories(root, ec);

    if (!fs::exists(src / ".git")) {
        std::string url = urlArg.empty() ? UPSTREAM : urlArg;
        if (url[0] == '-') { err = "that is not a repository URL: " + url; return -1; }   // would be read as a git option
        std::cout << "Cloning " << url << " (about 470 MB with submodules)..." << std::endl;
        if (spawn({"git", "clone", "--depth", "1", "--recurse-submodules", "--shallow-submodules", "-j", "4",
                   "--", url, src.string()}) != 0) {
            err = "git clone failed";
            return -1;
        }
    }

    setenv("CC", "clang", 1);   // the Android linker code needs clang
    setenv("CXX", "clang++", 1);
    std::cout << "Configuring..." << std::endl;
    if (spawn({"cmake", "-S", src.string(), "-B", bld.string(), "-G", "Ninja", "-DBUILD_UI=OFF",
               "-DUSE_OWN_CURL=OFF", "-DENABLE_DEV_PATHS=OFF", "-DUSE_GAMECONTROLLERDB=OFF",
               "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_INSTALL_PREFIX=" + inst.string(), "-Wno-dev"}) != 0) {
        err = std::string("cmake configure failed. Missing libraries? Try:\n  ") + BUILD_DEPS;
        return -1;
    }
    std::cout << "Building (this takes a while)..." << std::endl;
    if (spawn({"cmake", "--build", bld.string(), "--target", "install"}) != 0) { err = "build failed"; return -1; }
    if (access(client_bin().c_str(), X_OK) != 0) { err = "build finished but the client binary is missing"; return -1; }
    std::cout << "Client installed in " << inst.string() << std::endl;

    // Google Play downloader (gplaydl / gplayver), built with the default compiler
    unsetenv("CC");
    unsetenv("CXX");
    fs::path gsrc = root / "gplay-src", gbld = root / "gplay-build";
    if (!fs::exists(gsrc / ".git") && spawn({"git", "clone", "--depth", "1", GPLAY_REPO, gsrc.string()}) != 0) {
        err = "could not clone the Google Play tools";
        return -1;
    }
    std::cout << "Building the Google Play tools..." << std::endl;
    if (spawn({"cmake", "-S", gsrc.string(), "-B", gbld.string(), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-Wno-dev"}) != 0 ||
        spawn({"cmake", "--build", gbld.string()}) != 0) {
        err = std::string("the Google Play tools failed to build. Missing libraries? Try:\n  ") + BUILD_DEPS;
        return -1;
    }
    for (const char* tool : {"gplaydl", "gplayver"}) fs::copy_file(gbld / tool, inst / "bin" / tool, fs::copy_options::overwrite_existing, ec);
    return access(gplay_bin("gplaydl").c_str(), X_OK) == 0 ? 0 : (err = "gplaydl missing after build", -1);
}

int bedrock_login(std::string token, std::string& err) {
    if (access(gplay_bin("gplayver").c_str(), X_OK) != 0) { err = "the Google Play tools aren't built yet: run `nyxstrel-launchpad bedrock build`"; return -1; }
    if (token.empty())
        if (const char* e = std::getenv("MCL_GOOGLE_TOKEN")) token = e;
    if (token.empty()) {
        std::cout << "1. Sign in to the Google account that owns Minecraft here:\n   " << SIGNIN_URL << "\n"
                  << "2. Afterwards, open your browser's developer tools -> Storage (or Application) -> Cookies ->\n"
                  << "   accounts.google.com and copy the value of the cookie named oauth_token (starts with oauth2_4/).\n"
                  << "3. Paste it here: " << std::flush;
        if (on_path("xdg-open")) spawn({"xdg-open", SIGNIN_URL});
        std::getline(std::cin, token);
    }
    size_t a = token.find_first_not_of(" \t\r\n"), b = token.find_last_not_of(" \t\r\n");
    token = a == std::string::npos ? "" : token.substr(a, b - a + 1);
    if (token.empty()) { err = "no token given"; return -1; }
    if (token.find_first_of("\r\n") != std::string::npos) { err = "the token must be a single line"; return -1; }   // it is fed to an interactive prompt

    fs::path dir = prepare_gplay_dir();
    std::string in = "2\n" + token + "\n", out;   // menu choice 2 = "via access token"; EOF afterwards
    int rc = spawn({gplay_bin("gplayver").string(), "--interactive", "--device", "device.conf", "--save-auth",
                    "--accept-tos", "--app", PLAY_APP}, &out, &dir, &in, "Failed to login");
    size_t fail = out.find("Failed to login");
    if (fail != std::string::npos) {   // it re-prompts forever once stdin ends, so we stop it at the first failure
        err = out.substr(fail, out.find('\n', fail) - fail);
        return -1;
    }
    if (rc != 0) { err = "Google sign-in failed:\n" + out; return -1; }
    std::cout << out << "Signed in. Run `nyxstrel-launchpad bedrock download` next." << std::endl;
    return 0;
}

int bedrock_download(const std::string& versionCode, std::string& err) {
    if (access(gplay_bin("gplaydl").c_str(), X_OK) != 0) { err = "the Google Play tools aren't built yet: run `nyxstrel-launchpad bedrock build`"; return -1; }
    if (!fs::exists(gplay_dir() / "token_cache.conf")) { err = "not signed in to Google yet: run `nyxstrel-launchpad bedrock login`"; return -1; }
    fs::path dir = prepare_gplay_dir(), dl = root_dir() / "downloads";
    std::error_code ec;
    fs::remove_all(dl, ec);
    fs::create_directories(dl, ec);

    std::vector<std::string> args = {gplay_bin("gplaydl").string(), "--device", "device.conf", "--app", PLAY_APP,
                                     "--accept-tos", "-o", (dl / "minecraft.apk").string()};
    if (!versionCode.empty()) { args.push_back("--app-version"); args.push_back(versionCode); }
    std::cout << "Downloading Minecraft from Google Play (large: about 1 GB)..." << std::endl;
    if (spawn(args, nullptr, &dir) != 0) { err = "download failed (is this Google account the one that owns Minecraft?)"; return -1; }

    std::vector<std::string> files;   // the base APK plus any split APKs
    for (fs::directory_iterator it(dl, ec), end; !ec && it != end; it.increment(ec))
        if (lower(it->path().extension().string()) == ".apk" && fs::file_size(it->path(), ec) > 0) files.push_back(it->path().string());
    if (files.empty()) { err = "nothing was downloaded"; return -1; }
    std::sort(files.begin(), files.end());
    if (bedrock_import(files, err) < 0) return -1;
    fs::remove_all(dl, ec);
    return 0;
}

int bedrock_import(const std::vector<std::string>& files, std::string& err) {
    if (files.empty()) { err = "give one or more APK / XAPK / APKS files"; return -1; }
    if (!on_path("unzip")) { err = "missing unzip (sudo apt install unzip)"; return -1; }

    fs::path game = game_dir(), tmp = root_dir() / "tmp";
    std::error_code ec;
    fs::create_directories(game, ec);

    for (auto& f : files) {
        if (!fs::exists(f)) { err = "not found: " + f; return -1; }
        std::string ext = lower(fs::path(f).extension().string());
        if (ext == ".apk") {
            if (!unpack_apk(f, game)) { err = "could not unpack " + f; return -1; }
        } else if (ext == ".xapk" || ext == ".apks" || ext == ".zip") {   // a bundle of APKs
            fs::remove_all(tmp, ec);
            fs::create_directories(tmp, ec);
            int rc = spawn({"unzip", "-o", "-q", fs::absolute(f).string(), "*.apk", "-d", tmp.string()});   // absolute: never starts with '-'
            if (rc != 0 && rc != 1) { err = "could not unpack " + f; return -1; }
            for (fs::recursive_directory_iterator it(tmp, ec), end; !ec && it != end; it.increment(ec))
                if (lower(it->path().extension().string()) == ".apk" && !unpack_apk(it->path(), game)) {
                    err = "could not unpack " + it->path().filename().string();
                    return -1;
                }
            fs::remove_all(tmp, ec);
        } else { err = "unsupported file type: " + f; return -1; }
    }

    if (!fs::exists(game / "AndroidManifest.xml") || !fs::exists(game / "lib" / "x86_64" / "libminecraftpe.so")) {
        err = "no x86_64 build of the game found in those files (need AndroidManifest.xml and lib/x86_64/libminecraftpe.so)";
        return -1;
    }
    std::cout << "Game files ready in " << game.string() << std::endl;
    return 0;
}


// ---- native mods (shared libraries the client loads from the mods folder)

namespace {

// e_machine from the ELF header: 62 x86_64, 3 x86, 183 aarch64, 40 arm
std::string elf_arch(const fs::path& file) {
    std::ifstream f(file, std::ios::binary);
    unsigned char h[20] = {0};
    if (!f.read(reinterpret_cast<char*>(h), sizeof h) || h[0] != 0x7f || h[1] != 'E' || h[2] != 'L' || h[3] != 'F')
        return "not an ELF file";
    switch (h[18] | (h[19] << 8)) {
        case 62: return "x86_64";
        case 3: return "x86";
        case 183: return "aarch64";
        case 40: return "arm";
    }
    return "unknown";
}

bool safe_mod_name(const std::string& n) {
    return !n.empty() && n.find('/') == std::string::npos && n.find('\\') == std::string::npos && n != "." && n != ".." && n.front() != '.';
}

} // namespace

fs::path bedrock_mods_dir() { return root_dir() / "mods"; }

std::vector<BedrockMod> bedrock_mods() {
    std::vector<BedrockMod> out;
    std::error_code ec;
    for (fs::directory_iterator it(bedrock_mods_dir(), ec), end; !ec && it != end; it.increment(ec)) {
        std::string n = it->path().filename().string();
        BedrockMod m;
        if (ends_with(n, ".so.disabled")) { m.name = n.substr(0, n.size() - 9); m.enabled = false; }
        else if (ends_with(n, ".so")) m.name = n;
        else continue;
        m.size = static_cast<long long>(fs::file_size(it->path(), ec));
        m.arch = elf_arch(it->path());
        out.push_back(m);
    }
    std::sort(out.begin(), out.end(), [](const BedrockMod& a, const BedrockMod& b) { return lower(a.name) < lower(b.name); });
    return out;
}

int bedrock_mod_add(const std::vector<std::string>& files, std::string& err) {
    if (files.empty()) { err = "give one or more .so files"; return -1; }
    std::error_code ec;
    fs::create_directories(bedrock_mods_dir(), ec);
    int added = 0;
    for (auto& f : files) {
        fs::path src = f;
        std::string name = src.filename().string();
        if (!fs::exists(src, ec)) { err = "not found: " + f; return -1; }
        if (!ends_with(name, ".so") || !safe_mod_name(name)) { err = name + ": mods are .so libraries"; return -1; }
        std::string arch = elf_arch(src);
        if (arch != "x86_64") { err = name + ": this client runs x86_64 mods, but the file is " + arch; return -1; }
        fs::copy_file(src, bedrock_mods_dir() / name, fs::copy_options::overwrite_existing, ec);
        if (ec) { err = "could not copy " + name + ": " + ec.message(); return -1; }
        fs::remove(bedrock_mods_dir() / (name + ".disabled"), ec);   // re-adding replaces a disabled copy
        std::cout << "Added " << name << std::endl;
        ++added;
    }
    return added;
}

bool bedrock_mod_set_enabled(const std::string& name, bool enabled, std::string& err) {
    if (!safe_mod_name(name) || !ends_with(name, ".so")) { err = "bad mod name"; return false; }
    fs::path on = bedrock_mods_dir() / name, off = bedrock_mods_dir() / (name + ".disabled");
    std::error_code ec;
    fs::path from = enabled ? off : on, to = enabled ? on : off;
    if (!fs::exists(from, ec)) {
        if (fs::exists(to, ec)) return true;   // already in that state
        err = "no such mod: " + name;
        return false;
    }
    fs::rename(from, to, ec);
    if (ec) { err = ec.message(); return false; }
    return true;
}

bool bedrock_mod_remove(const std::string& name, std::string& err) {
    if (!safe_mod_name(name) || !ends_with(name, ".so")) { err = "bad mod name"; return false; }
    std::error_code ec;
    bool a = fs::remove(bedrock_mods_dir() / name, ec), b = fs::remove(bedrock_mods_dir() / (name + ".disabled"), ec);
    if (!a && !b) { err = "no such mod: " + name; return false; }
    return true;
}

int bedrock_play(std::string& err) {
    if (access(client_bin().c_str(), X_OK) != 0) { err = "the native client isn't built yet: run `nyxstrel-launchpad bedrock build`"; return -1; }
    if (!fs::exists(game_dir() / "lib" / "x86_64" / "libminecraftpe.so")) {
        err = "no game files yet: run `nyxstrel-launchpad bedrock import <your APK file>`";
        return -1;
    }
    fs::path data = root_dir() / "data", cache = root_dir() / "cache";
    std::error_code ec;
    fs::create_directories(data, ec);
    fs::create_directories(cache, ec);
    std::filesystem::create_directories(bedrock_mods_dir(), ec);
    // -m: the client loads every enabled .so in this folder as a mod before the game starts
    return spawn({client_bin().string(), "-dg", game_dir().string(), "-dd", data.string(), "-dc", cache.string(),
                  "-m", bedrock_mods_dir().string()});
}
