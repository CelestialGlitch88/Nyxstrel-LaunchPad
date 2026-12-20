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
#include "instances.hpp"
#include <string>
#include <vector>

// A mod manager for one instance, backed by Modrinth's public API. It only offers mods built for the
// instance's Minecraft version and loader, installs required dependencies, checks every download against
// the SHA-1 Modrinth publishes, and remembers what it installed in <game folder>/mods/.nyxstrel-launchpad-mods.json.
// CurseForge needs a per-developer API key and is not supported.

enum class ModSource { Modrinth, CurseForge };
ModSource mod_source_from(const std::string& name);   // "modrinth" (default) or "curseforge"

// CurseForge needs a personal API key (https://console.curseforge.com). It is read from $CURSEFORGE_API_KEY or from
// <.minecraft>/nyxstrel-launchpad/curseforge.key, which is written readable by you only.
std::string curseforge_key();
bool set_curseforge_key(const std::string& key, std::string& err);

// What to look for. Modrinth lists datapacks and plugins as mods with their own loader, and has resource packs, shaders and
// modpacks as separate project types. Only Modrinth is searched for everything except Mod (CurseForge covers mods only here).
enum class PackKind { Mod, DataPack, ResourcePack, ShaderPack, Plugin, ModPack };
PackKind pack_kind_from(const std::string& name);   // "mod", "datapack", "resourcepack", "shader", "plugin", "modpack"
const char* pack_kind_label(PackKind k);

struct ModHit { std::string id, slug, title, author, description; long long downloads = 0; ModSource source = ModSource::Modrinth; };
struct ModEntry {
    std::string file;            // "sodium-fabric-0.6.0.jar" (the .disabled suffix is not part of it)
    std::string title, slug, project_id, version_id, version_number;
    ModSource source = ModSource::Modrinth;
    bool enabled = true, managed = false, dependency = false;   // managed: installed through here (or identified by update)
};

bool mods_supported(const Instance& inst, std::string& why);   // false for instances without a mod loader
// Searches Modrinth, then CurseForge when a key is set. Modrinth hits come first, and a CurseForge hit with the same
// title as a Modrinth one is dropped: for mods like Sodium the Modrinth page is the official one. `notes` says what was skipped.
bool mods_search_all(const Instance& inst, const std::string& query, int limit, std::vector<ModHit>& out, std::vector<std::string>& notes, std::string& err);
bool mods_search(const Instance& inst, ModSource src, const std::string& query, int limit, std::vector<ModHit>& out, std::string& err,
                 PackKind kind = PackKind::Mod);

// Datapacks (into saves/<world>/datapacks), resource packs, shader packs and plugins: the newest file for the instance's
// Minecraft version, SHA-1 checked, dropped into the matching folder of the instance's game folder.
std::vector<std::string> list_worlds(const Instance& inst);   // saves that have a level.dat
bool pack_install(const Instance& inst, const std::string& project, PackKind kind, const std::string& world,
                  std::vector<std::string>& log, std::string& err);
// A modpack becomes a NEW instance: the right Minecraft and loader version, every file downloaded and checked, overrides copied in.
bool modpack_install(const std::string& project, const std::string& wantedName, std::string& createdName,
                     std::vector<std::string>& log, std::string& err);
// Installs the newest compatible release of a project (slug or id) plus its required dependencies.
bool mods_install(const Instance& inst, ModSource src, const std::string& project, std::vector<std::string>& log, std::string& err);
std::vector<ModEntry> mods_list(const Instance& inst);
bool mods_set_enabled(const Instance& inst, const std::string& file, bool enabled, std::string& err);
bool mods_remove(const Instance& inst, const std::string& file, std::string& err);
// Replaces every mod Modrinth (and, for mods installed from CurseForge, CurseForge) knows a newer compatible version of; mods it has never heard of are left alone.
bool mods_update(const Instance& inst, std::vector<std::string>& log, std::string& err);

std::string sha1_file(const std::filesystem::path& p);   // hex digest, empty if unreadable
