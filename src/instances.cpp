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

#include "instances.hpp"
#include "optionprofiles.hpp"
#include "http.hpp"
#include "launch.hpp"
#include "proc.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <regex>
#include <set>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

#ifndef FABRIC_META
#define FABRIC_META "https://meta.fabricmc.net/v2/versions/loader/"
#endif
#ifndef QUILT_META
#define QUILT_META "https://meta.quiltmc.org/v3/versions/loader/"
#endif
#ifndef FORGE_PROMOS
#define FORGE_PROMOS "https://files.minecraftforge.net/net/minecraftforge/forge/promotions_slim.json"
#endif
#ifndef FORGE_MAVEN
#define FORGE_MAVEN "https://maven.minecraftforge.net/net/minecraftforge/forge/"
#endif
#ifndef NEOFORGE_META
#define NEOFORGE_META "https://maven.neoforged.net/releases/net/neoforged/neoforge/maven-metadata.xml"
#endif
#ifndef NEOFORGE_MAVEN
#define NEOFORGE_MAVEN "https://maven.neoforged.net/releases/net/neoforged/neoforge/"
#endif

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

// Fetches the loader profile for `mc` from the loader's public meta service and writes it to
// versions/<id>/<id>.json, where it is just another (inheriting) version.
bool install_loader(const std::string& loader, const std::string& mc, std::string& id,
                    std::string& loaderVersion, std::string& err) {
    std::string base = loader == "fabric" ? FABRIC_META : QUILT_META;
    std::string body;
    if (!http_get_string(base + mc, body, err)) return false;
    json list = json::parse(body, nullptr, false);
    if (!list.is_array() || list.empty()) { err = "no " + loader + " loader is available for " + mc; return false; }

    std::string wanted = loaderVersion;                    // a build the caller asked for, if any
    loaderVersion.clear();
    if (!wanted.empty()) {
        for (auto& e : list)
            if (e.contains("loader") && e["loader"].value("version", "") == wanted) { loaderVersion = wanted; break; }
        if (loaderVersion.empty()) { err = loader + " " + wanted + " is not available for " + mc; return false; }
    } else {
        for (auto& e : list)                               // newest first; prefer a stable one
            if (e.contains("loader") && e["loader"].value("stable", true)) { loaderVersion = e["loader"].value("version", ""); break; }
        if (loaderVersion.empty()) loaderVersion = list[0]["loader"].value("version", "");
    }

    body.clear();
    if (!http_get_string(base + mc + "/" + loaderVersion + "/profile/json", body, err)) return false;
    json profile = json::parse(body, nullptr, false);
    id = profile.is_object() ? profile.value("id", "") : "";
    if (id.empty()) { err = "unexpected " + loader + " profile for " + mc; return false; }

    fs::path dir = minecraft_dir() / "versions" / id;
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::ofstream(dir / (id + ".json")) << body;
    return true;
}

// "21.4.157" -> {21,4,157}; a "-beta" style suffix sorts below the plain release
std::vector<long> version_key(const std::string& v) {
    std::vector<long> k;
    std::string cur;
    for (char c : v + ".") {
        if (std::isdigit(static_cast<unsigned char>(c))) cur += c;
        else { if (!cur.empty()) k.push_back(std::stol(cur)); cur.clear(); if (c == '-') break; }
    }
    k.push_back(v.find('-') == std::string::npos ? 1 : 0);
    return k;
}

// NeoForge numbers its builds after the game: 1.21.4 -> 21.4.x, 1.21 -> 21.0.x, 26.3 -> 26.3.x
std::string neoforge_prefix(const std::string& mc) {
    std::string rest = mc.rfind("1.", 0) == 0 ? mc.substr(2) : mc;
    std::vector<std::string> p;
    size_t a = 0;
    for (size_t b; (b = rest.find('.', a)) != std::string::npos; a = b + 1) p.push_back(rest.substr(a, b - a));
    p.push_back(rest.substr(a));
    return p[0] + "." + (p.size() > 1 ? p[1] : "0") + ".";
}

std::set<std::string> version_dirs() {
    std::set<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(minecraft_dir() / "versions", ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory(ec)) out.insert(it->path().filename().string());
    return out;
}

// Forge and NeoForge are installed by their own installer, which patches the game and fetches
// libraries into the shared Minecraft directory and writes a version profile there.
bool install_with_installer(const std::string& loader, const std::string& mc, std::string& id,
                            std::string& loaderVersion, std::string& err) {
    std::string url, body;
    if (loader == "forge") {
        if (loaderVersion.empty()) {                       // no build requested: the recommended one, else the latest
            if (!http_get_string(FORGE_PROMOS, body, err)) return false;
            json promos = json::parse(body, nullptr, false);
            json p = promos.is_object() ? promos.value("promos", json::object()) : json::object();
            for (const char* kind : {"-recommended", "-latest"})
                if (p.contains(mc + kind)) { loaderVersion = p[mc + kind].get<std::string>(); break; }
        }
        if (loaderVersion.empty()) { err = "no Forge build is available for " + mc; return false; }
        std::string full = mc + "-" + loaderVersion;
        url = std::string(FORGE_MAVEN) + full + "/forge-" + full + "-installer.jar";
    } else {   // neoforge
        if (loaderVersion.empty()) {
            if (!http_get_string(NEOFORGE_META, body, err)) return false;
            std::string prefix = neoforge_prefix(mc);
            std::vector<std::string> candidates;
            std::regex tag("<version>([^<]+)</version>");
            for (std::sregex_iterator it(body.begin(), body.end(), tag), end; it != end; ++it)
                if ((*it)[1].str().rfind(prefix, 0) == 0) candidates.push_back((*it)[1].str());
            if (candidates.empty()) { err = "no NeoForge build is available for " + mc + " (it supports 1.20.2 and newer)"; return false; }
            loaderVersion = *std::max_element(candidates.begin(), candidates.end(),
                                              [](const std::string& a, const std::string& b) { return version_key(a) < version_key(b); });
        }
        if (loaderVersion.find_first_of("/\\ ") != std::string::npos) { err = "invalid NeoForge version: " + loaderVersion; return false; }
        url = std::string(NEOFORGE_MAVEN) + loaderVersion + "/neoforge-" + loaderVersion + "-installer.jar";
    }

    Session none;
    if (launch_game(mc, none, err, false) < 0) return false;   // the installer needs the vanilla game and its Java in place
    std::string java = java_for_version(mc, err);
    if (java.empty()) return false;

    fs::path mcDir = minecraft_dir(), jar = mcDir / APP_DIR / "cache" / fs::path(url).filename();
    std::cout << "Downloading the " << loader << " installer..." << std::endl;
    if (!download_all({{url, jar, 0}}, 1, err)) return false;

    std::error_code ec;
    if (!fs::exists(mcDir / "launcher_profiles.json", ec))   // the installers insist on a launcher profile file
        std::ofstream(mcDir / "launcher_profiles.json") << "{\"profiles\":{},\"version\":3}";

    std::set<std::string> before = version_dirs();
    std::cout << "Running the installer (this downloads libraries and takes a few minutes)..." << std::endl;
    int rc = spawn({java, "-jar", jar.string(), loader == "forge" ? "--installClient" : "--install-client", mcDir.string()});
    if (rc != 0 && loader == "neoforge") rc = spawn({java, "-jar", jar.string(), "--installClient", mcDir.string()});   // older installers
    if (rc != 0) { err = loader + " installer failed (exit code " + std::to_string(rc) + ")"; return false; }

    for (auto& d : version_dirs()) {   // the new profile that inherits this game version
        if (before.count(d)) continue;
        std::ifstream f(mcDir / "versions" / d / (d + ".json"));
        json j = json::parse(f, nullptr, false);
        if (j.is_object() && j.value("inheritsFrom", "") == mc) { id = d; return true; }
    }
    err = "the installer finished but no new version profile appeared";
    return false;
}

} // namespace

fs::path instances_dir() { return minecraft_dir() / APP_DIR / "instances"; }

bool valid_instance_name(const std::string& n) {
    if (n.empty() || n.size() > 60 || n.front() == '.' || n.front() == ' ') return false;
    return std::all_of(n.begin(), n.end(), [](unsigned char c) { return std::isalnum(c) || c == ' ' || c == '-' || c == '_' || c == '.'; });
}

bool load_instance(const std::string& name, Instance& out) {
    if (!valid_instance_name(name)) return false;
    fs::path dir = instances_dir() / name;
    std::ifstream f(dir / "instance.json");
    json j = json::parse(f, nullptr, false);
    if (!j.is_object()) return false;
    out = Instance{};
    out.name = name;
    out.dir = dir;
    out.version = j.value("version", "");
    out.game_dir = j.value("game_dir", "");
    out.minecraft = j.value("minecraft", out.version);
    out.loader = j.value("loader", "vanilla");
    out.loader_version = j.value("loader_version", "");
    out.group = j.value("group", "");
    if (j.contains("jvm") && j["jvm"].is_object()) {
        out.jvm.java = j["jvm"].value("java", "");
        out.jvm.memory = j["jvm"].value("memory", "");
        out.jvm.args = j["jvm"].value("args", "");
        out.jvm.width = j["jvm"].value("width", 0);
        out.jvm.height = j["jvm"].value("height", 0);
        out.jvm.options_profile = j["jvm"].value("options_profile", "");
    }
    return !out.version.empty();
}

bool save_instance(const Instance& i, std::string& err) {
    if (!i.jvm.memory.empty() && !valid_memory(i.jvm.memory)) { err = "memory must look like 4G or 2048M"; return false; }
    std::error_code ec;
    fs::create_directories(i.dir, ec);
    std::ofstream f(i.dir / "instance.json", std::ios::trunc);
    if (!f) { err = "cannot write " + (i.dir / "instance.json").string(); return false; }
    f << json{{"version", i.version}, {"minecraft", i.minecraft}, {"loader", i.loader}, {"loader_version", i.loader_version},
              {"game_dir", i.game_dir}, {"group", i.group},
              {"jvm", {{"java", i.jvm.java}, {"memory", i.jvm.memory}, {"args", i.jvm.args}, {"width", i.jvm.width}, {"height", i.jvm.height},
                       {"options_profile", i.jvm.options_profile}}}}.dump(2);
    return true;
}

std::vector<Instance> list_instances() {
    std::vector<Instance> out;
    std::error_code ec;
    for (fs::directory_iterator it(instances_dir(), ec), end; !ec && it != end; it.increment(ec)) {
        Instance i;
        if (load_instance(it->path().filename().string(), i)) out.push_back(i);
    }
    std::sort(out.begin(), out.end(), [](const Instance& a, const Instance& b) { return lower(a.name) < lower(b.name); });
    return out;
}

bool create_instance(const std::string& name, const std::string& minecraft, const std::string& loaderArg, std::string& err,
                     const std::string& game_dir, const std::string& loader_version) {
    if (!valid_instance_name(name)) { err = "instance names may use letters, digits, spaces, - _ and ."; return false; }
    if (minecraft.empty()) { err = "choose a Minecraft version"; return false; }
    std::string loader = lower(loaderArg.empty() ? "vanilla" : loaderArg);
    if (loader != "vanilla" && loader != "fabric" && loader != "quilt" && loader != "forge" && loader != "neoforge") {
        err = "unknown loader: " + loaderArg + " (vanilla, fabric, quilt, forge or neoforge)";
        return false;
    }

    Instance i;
    i.name = name;
    i.dir = instances_dir() / name;
    if (fs::exists(i.dir / "instance.json")) { err = "an instance named \"" + name + "\" already exists"; return false; }
    if (loader_version.find_first_of("/\\ ") != std::string::npos) { err = "invalid loader version: " + loader_version; return false; }
    if (!game_dir.empty()) {
        if (!fs::path(game_dir).is_absolute()) { err = "the game folder must be an absolute path"; return false; }
        if (fs::path(game_dir) != i.dir) i.game_dir = game_dir;
    }
    if (!fs::exists(minecraft_dir() / "versions" / minecraft / (minecraft + ".json")) && minecraft_version_known(minecraft) == 0) {
        err = "unknown Minecraft version: " + minecraft + " (see the list with: nyxstrel-launchpad install)";
        return false;
    }
    i.minecraft = minecraft;
    i.loader = loader;
    i.version = minecraft;
    i.loader_version = loader == "vanilla" ? "" : loader_version;   // empty: the installers pick the recommended build
    if ((loader == "fabric" || loader == "quilt") && !install_loader(loader, minecraft, i.version, i.loader_version, err)) return false;
    if ((loader == "forge" || loader == "neoforge") && !install_with_installer(loader, minecraft, i.version, i.loader_version, err)) return false;

    std::error_code ec;
    for (const char* sub : {"mods", "resourcepacks", "saves"}) fs::create_directories(game_folder(i) / sub, ec);
    return save_instance(i, err);
}

std::vector<std::string> list_loader_versions(const std::string& loaderArg, const std::string& mc, std::string& err) {
    std::string loader = lower(loaderArg), body;
    std::vector<std::string> out;
    if (loader == "fabric" || loader == "quilt") {
        if (!http_get_string((loader == "fabric" ? FABRIC_META : QUILT_META) + mc, body, err)) return out;
        json list = json::parse(body, nullptr, false);
        if (!list.is_array()) { err = "unexpected reply from the " + loader + " meta service"; return out; }
        for (auto& e : list)                                // the service lists newest first
            if (e.is_object() && e.contains("loader") && e["loader"].is_object()) {
                std::string v = e["loader"].value("version", "");
                if (!v.empty()) out.push_back(v);
            }
    } else if (loader == "forge" || loader == "neoforge") {
        std::string url = loader == "forge" ? std::string(FORGE_MAVEN) + "maven-metadata.xml" : NEOFORGE_META;
        if (!http_get_string(url, body, err)) return out;
        std::string prefix = loader == "forge" ? mc + "-" : neoforge_prefix(mc);   // Forge builds read "<mc>-<build>"
        std::regex tag("<version>([^<]+)</version>");
        for (std::sregex_iterator it(body.begin(), body.end(), tag), end; it != end; ++it) {
            std::string v = (*it)[1].str();
            if (v.rfind(prefix, 0) == 0) out.push_back(loader == "forge" ? v.substr(prefix.size()) : v);
        }
        std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return version_key(a) > version_key(b); });
    } else { err = "unknown loader: " + loaderArg; return out; }
    if (out.empty()) err = "no " + loader + " build is listed for " + mc;
    return out;
}

Settings effective_settings(const Instance& i) {
    Settings s = load_settings();
    if (!i.jvm.java.empty()) s.java = i.jvm.java;
    if (!i.jvm.memory.empty()) s.memory = i.jvm.memory;
    if (!i.jvm.args.empty()) s.args = i.jvm.args;
    if (i.jvm.width > 0 && i.jvm.height > 0) { s.width = i.jvm.width; s.height = i.jvm.height; }
    if (!i.jvm.options_profile.empty()) s.options_profile = i.jvm.options_profile;
    return s;
}

bool delete_instance(const std::string& name, bool delete_game_folder, bool delete_version_profile, std::string& err,
                     std::vector<std::string>* done) {
    Instance inst;
    if (!valid_instance_name(name) || !load_instance(name, inst)) { err = "no such instance: " + name; return false; }
    std::error_code ec;
    fs::path root = fs::weakly_canonical(instances_dir(), ec), dir = fs::weakly_canonical(inst.dir, ec);
    if (dir.parent_path() != root) { err = "refusing to delete " + dir.string() + ": it is not directly inside the instances folder"; return false; }

    fs::path game = inst.game_dir.empty() ? fs::path() : fs::weakly_canonical(fs::path(inst.game_dir), ec);
    if (delete_game_folder && !game.empty()) {
        fs::path mc = fs::weakly_canonical(minecraft_dir(), ec), home = getenv("HOME") ? fs::weakly_canonical(getenv("HOME"), ec) : fs::path();
        auto inside = [](const fs::path& outer, const fs::path& p) {   // is p equal to or below outer
            auto o = outer.begin(), q = p.begin();
            for (; o != outer.end() && q != p.end(); ++o, ++q) if (*o != *q) return false;
            return o == outer.end();
        };
        long depth = std::distance(game.begin(), game.end());
        bool looksLikeGame = fs::is_directory(game / "mods", ec) || fs::is_directory(game / "saves", ec);
        if (!game.is_absolute() || depth < 4 || inside(game, mc) || inside(game, root) || (!home.empty() && inside(game, home)) || !looksLikeGame) {
            err = "refusing to delete the game folder " + game.string() + " (not clearly a Minecraft game folder); delete it by hand if you are sure";
            return false;
        }
        fs::remove_all(game, ec);
        if (ec) { err = "could not delete " + game.string() + ": " + ec.message(); return false; }
        if (done) done->push_back("deleted game folder " + game.string());
    }

    std::string profile = inst.version;   // e.g. fabric-loader-0.16.5-1.20.1
    fs::remove_all(dir, ec);
    if (ec) { err = "could not delete " + dir.string() + ": " + ec.message(); return false; }
    if (done) done->push_back("deleted instance " + name);

    if (delete_version_profile && inst.loader != "vanilla" && profile != inst.minecraft && valid_instance_name(profile)) {
        bool shared = false;
        for (auto& other : list_instances()) if (other.version == profile) shared = true;
        fs::path vdir = minecraft_dir() / "versions" / profile;
        if (shared) { if (done) done->push_back("kept " + profile + ": another instance uses it"); }
        else if (fs::is_directory(vdir, ec)) { fs::remove_all(vdir, ec); if (done) done->push_back("removed loader profile " + profile); }
    }
    return true;
}

fs::path game_folder(const Instance& i) { return i.game_dir.empty() ? i.dir : fs::path(i.game_dir); }
