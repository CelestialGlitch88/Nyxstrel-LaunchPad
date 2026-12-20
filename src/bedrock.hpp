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
#include <string>
#include <vector>

// Native Minecraft Bedrock (Android build) on Linux, using minecraft-linux's open-source client
// (mcpelauncher). Everything lives in <minecraft dir>/nyxstrel-launchpad/bedrock/:
//   src/ build/  the client source and build tree (clone of `url`, default upstream)
//   install/     bin/mcpelauncher-client and its share/ data
//   game/        the extracted game (from an APK you own)
//   data/ cache/ worlds, settings, cache

// Clones (first time) and builds the client with clang. url empty = upstream, or point it at your fork.
int bedrock_build(const std::string& url, std::string& err);

// Signs in to Google Play. token = the oauth_token cookie value from accounts.google.com; empty =
// read $MCL_GOOGLE_TOKEN, else show instructions and read it from stdin.
int bedrock_login(std::string token, std::string& err);

// Downloads the game from Google Play (the account must own it) and imports it.
// versionCode empty = the latest version.
int bedrock_download(const std::string& versionCode, std::string& err);

// Extracts the x86_64 game files from one or more APK / XAPK / APKS files into game/.
int bedrock_import(const std::vector<std::string>& files, std::string& err);

// Native mods: x86_64 shared libraries (.so) that the client loads at startup from
// <bedrock>/mods/. This is the Linux client's equivalent of a DLL mod loader. A mod is enabled
// when it ends in .so and disabled when it ends in .so.disabled.
struct BedrockMod {
    std::string name;     // file name without the .disabled suffix
    bool enabled = true;
    long long size = 0;
    std::string arch;     // from the ELF header: x86_64, x86, aarch64, arm or "not an ELF file"
};
std::filesystem::path bedrock_mods_dir();
std::vector<BedrockMod> bedrock_mods();
// Copies x86_64 ELF libraries into the mods folder (refuses anything else).
int bedrock_mod_add(const std::vector<std::string>& files, std::string& err);
bool bedrock_mod_set_enabled(const std::string& name, bool enabled, std::string& err);
bool bedrock_mod_remove(const std::string& name, std::string& err);

// Starts the game. Returns its exit code, or -1 with err set.
int bedrock_play(std::string& err);
