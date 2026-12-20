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

#pragma once
#include <string>
#include <vector>

// User JVM settings, stored in ~/.config/nyxstrel-launchpad/settings.json.
struct Settings {
    std::string java;    // path to a java binary; empty = Mojang's runtime for the version
    std::string memory;  // max heap as -Xmx value, e.g. "4G" or "2048M"; empty = JVM default
    std::string args;    // JVM arguments, space separated (a -Xmx here overrides the default heap)
    int width = 0, height = 0;   // game window size; 0 = automatic
    std::string options_profile; // options profile applied to options.txt before each launch; empty = none
};

Settings load_settings();
bool save_settings(const Settings& s, std::string& err);
std::vector<std::string> split_args(const std::string& s);
bool valid_memory(const std::string& m);  // digits followed by k, m or g

struct RamInfo { long long total_mb = 0, available_mb = 0; };   // 0 = could not be read
RamInfo detect_ram();                 // from /proc/meminfo

// Default max heap: 25% of installed RAM, in 128 MB steps ("2G", "1920M"); "2G" if RAM is unknown.
std::string default_memory();

// The official launcher's default JVM flags (G1 tuning), without -Xmx which is handled above.
std::string default_jvm_args();
