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
#include "settings.hpp"
#include <filesystem>
#include <string>
#include <vector>

// An instance is its own game folder (mods, resource packs, saves, options) plus a version, an
// optional mod loader and optional JVM settings. Versions, libraries and assets stay shared in
// the Minecraft directory.
struct Instance {
    std::string name;
    std::string version;        // the id to launch: "26.3", or "fabric-loader-0.19.5-26.3"
    std::string minecraft;      // the game version it is based on
    std::string loader;         // "vanilla", "fabric", "quilt", "forge" or "neoforge"
    std::string loader_version;
    Settings jvm;               // overrides; empty fields fall back to the global settings
    std::filesystem::path dir;  // the instance's own folder (instance.json lives here)
    std::string game_dir;       // game folder override; empty = dir
    std::string group;          // optional label the instance list is grouped under
};

std::filesystem::path instances_dir();
std::vector<Instance> list_instances();
bool load_instance(const std::string& name, Instance& out);
bool save_instance(const Instance& inst, std::string& err);   // writes instance.json
bool valid_instance_name(const std::string& name);            // letters, digits, space, - _ .

// Creates the instance folder (mods/, resourcepacks/, saves/) and installs the loader for
// `minecraft` into the shared versions folder: Fabric/Quilt by fetching their profile, Forge/NeoForge
// by running the official installer. Picks the recommended/latest stable loader version.
// `game_dir` (optional, absolute) puts mods/resourcepacks/saves and the game's files there instead of in the instance folder.
// `loader_version` (optional) picks a specific loader build instead of the recommended/latest one.
bool create_instance(const std::string& name, const std::string& minecraft, const std::string& loader,
                     std::string& err, const std::string& game_dir = "", const std::string& loader_version = "");

// Removes an instance. Its folder under nyxstrel-launchpad/instances always goes. A game folder kept elsewhere is only
// deleted with `delete_game_folder` (and refused for paths like $HOME or ~/.minecraft). `delete_version_profile`
// also drops the loader's versions/<id> folder when no other instance uses it; shared vanilla versions are never touched.
bool delete_instance(const std::string& name, bool delete_game_folder, bool delete_version_profile, std::string& err,
                     std::vector<std::string>* done = nullptr);

// The loader builds available for a Minecraft version, newest first (needs the network).
std::vector<std::string> list_loader_versions(const std::string& loader, const std::string& minecraft, std::string& err);

Settings effective_settings(const Instance& inst);            // instance fields over the global ones
std::filesystem::path game_folder(const Instance& inst);       // where the game runs: game_dir, else dir
