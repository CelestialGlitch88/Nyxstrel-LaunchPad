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

#include "settings.hpp"
#include "launch.hpp"
#include <nlohmann/json.hpp>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {
fs::path settings_file() {
    const char* x = std::getenv("XDG_CONFIG_HOME");
    const char* h = std::getenv("HOME");
    fs::path base = x && *x ? fs::path(x) : fs::path(h ? h : ".") / ".config";
    return base / APP_DIR / "settings.json";
}
}

bool valid_memory(const std::string& m) {
    if (m.size() < 2) return false;
    for (size_t i = 0; i + 1 < m.size(); ++i) if (!std::isdigit(static_cast<unsigned char>(m[i]))) return false;
    char u = std::tolower(static_cast<unsigned char>(m.back()));
    return u == 'k' || u == 'm' || u == 'g';
}

std::vector<std::string> split_args(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream ss(s);
    for (std::string a; ss >> a;) out.push_back(a);
    return out;
}

Settings load_settings() {
    Settings s;
    std::ifstream f(settings_file());
    if (!f) return s;
    json j = json::parse(f, nullptr, false);
    if (!j.is_object()) return s;
    s.java = j.value("java", "");
    s.memory = j.value("memory", "");
    s.args = j.value("args", "");
    s.width = j.value("width", 0);
    s.height = j.value("height", 0);
    s.options_profile = j.value("options_profile", "");
    if (!valid_memory(s.memory)) s.memory.clear();
    return s;
}

bool save_settings(const Settings& s, std::string& err) {
    if (!s.memory.empty() && !valid_memory(s.memory)) { err = "memory must look like 4G or 2048M"; return false; }
    auto p = settings_file();
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::trunc);
    if (!f) { err = "cannot write " + p.string(); return false; }
    f << json{{"java", s.java}, {"memory", s.memory}, {"args", s.args}, {"width", s.width}, {"height", s.height},
         {"options_profile", s.options_profile}}.dump(2);
    return true;
}

RamInfo detect_ram() {
    RamInfo r;
    std::ifstream f("/proc/meminfo");
    for (std::string line; std::getline(f, line);) {
        long long kb = 0;
        if (std::sscanf(line.c_str(), "MemTotal: %lld kB", &kb) == 1) r.total_mb = kb / 1024;
        else if (std::sscanf(line.c_str(), "MemAvailable: %lld kB", &kb) == 1) r.available_mb = kb / 1024;
    }
    return r;
}

std::string default_memory() {
    long long total = detect_ram().total_mb;
    if (total <= 0) return "2G";
    long long mb = total / 4 / 128 * 128;   // 25%, rounded down to 128 MB
    if (mb < 128) mb = 128;
    return mb % 1024 == 0 ? std::to_string(mb / 1024) + "G" : std::to_string(mb) + "M";
}

std::string default_jvm_args() {
    return "-XX:+UnlockExperimentalVMOptions -XX:+UseG1GC -XX:G1NewSizePercent=20 -XX:G1ReservePercent=20 "
           "-XX:MaxGCPauseMillis=50 -XX:G1HeapRegionSize=32M";
}
