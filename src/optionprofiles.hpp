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
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// An options profile is a named set of options.txt values (render distance, particles, FPS...).
// Before the game starts, the selected profile's values are written into the install's options.txt;
// every other line of that file is left alone. Profiles live in <mc>/nyxstrel-launchpad/option_profiles/.
struct OptionProfile {
    std::string name, description;
    std::map<std::string, std::string> options;   // options.txt key -> value
};

std::filesystem::path profiles_dir();
bool valid_profile_name(const std::string& name);              // letters, digits, space, - _ .
std::vector<std::string> list_profiles();                      // writes a starter set the first time
bool load_profile(const std::string& name, OptionProfile& out);
bool save_profile(const OptionProfile& p, std::string& err);
bool delete_profile(const std::string& name, std::string& err);

// Which Minecraft version an options.txt belongs to. Profiles are written with modern (26.x) keys; given a
// VersionCtx, apply_profile translates them to what that version really uses (fancyGraphics vs graphicsMode,
// clouds vs renderClouds, viewDistance in Alpha/Beta ...) and drops options the version doesn't have.
// `id` is the vanilla version id (for Fabric/Forge the base game, e.g. "1.20.1"). Version gates are resolved
// from Mojang's version manifest (cached a week); with no manifest, gated options are only written when the
// file already has them. A null VersionCtx keeps the old behaviour: write every profile key as is.
struct VersionCtx { std::string id, release_time; };
// Is `id` a Minecraft version Mojang lists? 1 yes, 0 no, -1 can't tell (no manifest available). Refreshes a stale manifest once.
int minecraft_version_known(const std::string& id);
VersionCtx version_ctx(const std::string& mcId, const std::string& fallbackReleaseTime = "");

// One option a Minecraft version has: key, label, kind (bool/int/float/enum/text), a range or note, a vanilla default.
struct OptionInfo { std::string key, label, kind, note, def; };
std::vector<OptionInfo> option_catalog(const VersionCtx& v);   // what this version's options.txt can hold

// The profile's options as this version spells them. A key the version lacks is dropped (noted in `notes`);
// keys the catalog doesn't know are kept only if `existing` (the file's current keys) has them.
std::map<std::string, std::string> translate_options(const std::map<std::string, std::string>& in, const VersionCtx& v,
                                                     const std::map<std::string, std::string>& existing,
                                                     std::vector<std::string>* notes = nullptr);

// Writes the profile's values into <game dir>/options.txt (created if missing). The original file is
// copied to options.txt.mcl-backup the first time. `changed` counts lines changed or added.
// The "version" key (the game's data version) is never written.
// `report`, if given, gets one "key: old -> new" line per change. `dataVersion` (the game's world_version)
// is written as the "version" line when the file has none, so Minecraft does not treat a fresh or partial
// options.txt as ancient and run its old-format fixers over it; 0 = unknown.
bool apply_profile(const OptionProfile& p, const std::filesystem::path& gameDir, int& changed, std::string& err,
                   std::vector<std::string>* report = nullptr, int dataVersion = 0, const VersionCtx* ver = nullptr);

// All options in <game dir>/options.txt except "version" and the debug ones, for building a profile from
// your current setup.
std::map<std::string, std::string> capture_options(const std::filesystem::path& gameDir);

// Groups for the ~200 options.txt keys, as in the game's own menus: Video, Music & Sounds, Online, Controls,
// Chat, Accessibility / interface, Skin, Game. Used to filter the editor.
const std::vector<std::string>& option_categories();
std::string option_category(const std::string& key);
bool is_debug_option(const std::string& key);   // anything with "debug" in its name: left out of profiles by default
