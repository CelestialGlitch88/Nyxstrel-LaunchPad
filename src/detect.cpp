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

#include "detect.hpp"
#include "launch.hpp"
#include <nlohmann/json.hpp>
#include <unistd.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <tuple>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

std::string lower_str(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

// Works out which mod loader a profile that inherits a vanilla version belongs to.
void classify(const json& j, InstalledVersion& v) {
    v.base = j.value("inheritsFrom", v.id);
    if (!j.contains("inheritsFrom")) { v.kind = "vanilla"; return; }
    v.kind = "modded";
    struct Rule { const char* prefix; const char* kind; };
    static const Rule rules[] = {{"net.fabricmc:fabric-loader:", "Fabric"}, {"org.quiltmc:quilt-loader:", "Quilt"},
                                 {"net.neoforged:neoforge:", "NeoForge"}, {"net.neoforged.fancymodloader", "NeoForge"},
                                 {"net.minecraftforge:forge:", "Forge"}, {"net.minecraftforge:fmlloader:", "Forge"},
                                 {"optifine:OptiFine:", "OptiFine"}};
    for (auto& lib : j.value("libraries", json::array())) {
        if (!lib.is_object()) continue;
        std::string n = lib.value("name", "");
        for (auto& r : rules)
            if (n.rfind(r.prefix, 0) == 0) {
                v.kind = r.kind;
                size_t a = n.find(':'), b = a == std::string::npos ? a : n.find(':', a + 1);
                if (b != std::string::npos) v.loader_version = n.substr(b + 1, n.find(':', b + 1) - b - 1);
                return;
            }
    }
    std::string id = lower_str(v.id);
    if (id.find("neoforge") != std::string::npos) v.kind = "NeoForge";
    else if (id.find("forge") != std::string::npos) v.kind = "Forge";
    else if (id.find("optifine") != std::string::npos) v.kind = "OptiFine";
    else if (id.find("fabric") != std::string::npos) v.kind = "Fabric";
    else if (id.find("quilt") != std::string::npos) v.kind = "Quilt";
}

} // namespace

std::vector<InstalledVersion> installed_details() {
    std::vector<InstalledVersion> found;
    std::error_code ec;
    for (fs::directory_iterator it(minecraft_dir() / "versions", ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_directory(e2)) continue;
        std::string id = it->path().filename().string();
        std::ifstream f(it->path() / (id + ".json"));
        if (!f) continue;
        json j = json::parse(f, nullptr, false);
        if (!j.is_object() || !(j.contains("arguments") || j.contains("inheritsFrom"))) continue;
        InstalledVersion v;
        v.id = id;
        v.release_time = j.value("releaseTime", "");
        classify(j, v);
        found.push_back(v);
    }
    std::sort(found.begin(), found.end(), [](const InstalledVersion& a, const InstalledVersion& b) {
        return std::tie(a.release_time, a.id) > std::tie(b.release_time, b.id);
    });
    return found;
}

std::vector<std::string> installed_versions() {
    std::vector<std::string> out;
    for (auto& v : installed_details()) out.push_back(v.id);
    return out;
}

int count_mods() {
    int n = 0;
    std::error_code ec;
    for (fs::directory_iterator it(minecraft_dir() / "mods", ec), end; !ec && it != end; it.increment(ec))
        if (lower_str(it->path().extension().string()) == ".jar") ++n;
    return n;
}

std::vector<OtherLauncher> other_launchers() {
    const char* h = std::getenv("HOME");
    if (!h) return {};
    fs::path home = h;
    struct Where { const char* name; const char* rel; };
    static const Where places[] = {
        {"Prism Launcher", ".local/share/PrismLauncher"},
        {"Prism Launcher (Flatpak)", ".var/app/org.prismlauncher.PrismLauncher/data/PrismLauncher"},
        {"PolyMC", ".local/share/polymc"},
        {"PolyMC (Flatpak)", ".var/app/org.polymc.PolyMC/data/polymc"},
        {"MultiMC", ".local/share/multimc"}};
    std::vector<OtherLauncher> out;
    for (auto& w : places) {
        fs::path inst = home / w.rel / "instances";
        std::error_code ec;
        if (!fs::is_directory(inst, ec)) continue;
        OtherLauncher l{w.name, (home / w.rel).string(), {}};
        for (fs::directory_iterator it(inst, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (!it->is_directory(e2) || !fs::exists(it->path() / "mmc-pack.json", e2)) continue;
            OtherInstance o;
            o.name = it->path().filename().string();
            std::ifstream cfg(it->path() / "instance.cfg");
            for (std::string line; std::getline(cfg, line);)
                if (line.rfind("name=", 0) == 0 && line.size() > 5) o.name = line.substr(5);
            std::ifstream pack(it->path() / "mmc-pack.json");
            json j = json::parse(pack, nullptr, false);
            if (j.is_object())
                for (auto& c : j.value("components", json::array())) {
                    if (!c.is_object()) continue;
                    std::string uid = c.value("uid", ""), ver = c.value("version", "");
                    if (uid == "net.minecraft") o.minecraft = ver;
                    else if (uid == "net.fabricmc.fabric-loader") o.loader = "Fabric " + ver;
                    else if (uid == "org.quiltmc.quilt-loader") o.loader = "Quilt " + ver;
                    else if (uid == "net.minecraftforge") o.loader = "Forge " + ver;
                    else if (uid == "net.neoforged") o.loader = "NeoForge " + ver;
                }
            l.instances.push_back(o);
        }
        std::sort(l.instances.begin(), l.instances.end(), [](const OtherInstance& a, const OtherInstance& b) { return a.name < b.name; });
        out.push_back(l);
    }
    return out;
}

namespace {

// <home>/bin/java -> <home>/release has JAVA_VERSION="21.0.2"
std::string version_of(const fs::path& javaBin) {
    std::ifstream f(javaBin.parent_path().parent_path() / "release");
    for (std::string line; std::getline(f, line);) {
        if (line.rfind("JAVA_VERSION=", 0) == 0) {
            std::string v = line.substr(13);
            v.erase(std::remove(v.begin(), v.end(), '"'), v.end());
            return v;
        }
    }
    return "?";
}

void add(std::vector<JavaInstall>& out, std::set<std::string>& seen, const fs::path& bin, const char* source) {
    std::error_code ec;
    fs::path real = fs::canonical(bin, ec);
    if (ec || access(real.c_str(), X_OK) != 0 || !seen.insert(real.string()).second) return;
    out.push_back({real.string(), version_of(real), source});
}

std::vector<fs::path> children(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) out.push_back(it->path());
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

std::vector<JavaInstall> detect_javas() {
    std::vector<JavaInstall> out;
    std::set<std::string> seen;
    fs::path mc = minecraft_dir();

    for (auto& d : children(mc / APP_DIR / "runtime")) add(out, seen, d / "bin" / "java", APP_DIR);
    for (auto& comp : children(mc / "runtime"))                       // official launcher: runtime/<c>/linux/<c>/
        for (auto& d : children(comp / "linux")) add(out, seen, d / "bin" / "java", "minecraft launcher");
    for (auto& d : children("/usr/lib/jvm")) add(out, seen, d / "bin" / "java", "system");

    if (const char* path = std::getenv("PATH")) {
        std::stringstream ss(path);
        for (std::string dir; std::getline(ss, dir, ':');)
            if (!dir.empty()) add(out, seen, fs::path(dir) / "java", "PATH");
    }
    return out;
}
