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
#include "auth.hpp"
#include "settings.hpp"
#include <filesystem>
#include <string>

// Vanilla Java Edition, every version Mojang lists: current ("arguments") and legacy
// ("minecraftArguments") metadata, native libraries unpacked, legacy/virtual assets mapped.
// Versions older than 1.6 are launched directly and may need an applet wrapper to actually run.
// Java: $JAVA, else the java set in settings.json, else Mojang's runtime for the version. Returns the game's exit code, or -1 with err set.
// run=false: download everything (game files + Java runtime) but don't start the game;
// the session is unused in that mode.
// The Java to run a Minecraft version with: $JAVA, else Mojang's runtime for it (downloaded if needed).
// Empty with err set on failure.
std::string java_for_version(const std::string& version, std::string& err);

struct LaunchOptions {
    std::filesystem::path game_dir;   // empty = the shared Minecraft directory
    Settings jvm;                     // JVM settings to use (already merged); default = the global ones
};
int launch_game(const std::string& version, const Session& s, std::string& err, bool run = true,
                const LaunchOptions* opts = nullptr);

// The Minecraft game directory ($MC_DIR or ~/.minecraft).
std::filesystem::path minecraft_dir();

// Folder name for everything the launcher keeps (inside ~/.minecraft and in ~/.config).
constexpr const char* APP_DIR = "nyxstrel-launchpad";
// Runs once at startup: renames the folders used before the project was renamed ("mc_launcher") to APP_DIR, so
// instances, profiles, the saved login and caches carry over. Does nothing when there is nothing to move.
void migrate_app_data();
