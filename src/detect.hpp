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

struct JavaInstall {
    std::string path;     // java binary
    std::string version;  // e.g. 21.0.2, "?" if unknown
    std::string source;   // system, minecraft launcher, nyxstrel-launchpad, PATH
};

// Versions already in <mc dir>/versions that this launcher can run (modern metadata, including
// modded profiles that inherit one), newest first. Includes ones installed by the official launcher or Prism.
std::vector<std::string> installed_versions();

// Java installs found on this machine.
std::vector<JavaInstall> detect_javas();

// An installed version with what it is: kind is "vanilla", "Fabric", "Quilt", "Forge", "NeoForge",
// "OptiFine" or "modded" (a profile that inherits `base` but whose loader we don't recognise).
struct InstalledVersion {
    std::string id, base, kind, loader_version, release_time;
};
std::vector<InstalledVersion> installed_details();   // newest first

// Instances other launchers keep elsewhere (Prism, PolyMC, MultiMC). Detected and listed only.
struct OtherInstance { std::string name, minecraft, loader; };
struct OtherLauncher { std::string name, path; std::vector<OtherInstance> instances; };
std::vector<OtherLauncher> other_launchers();

int count_mods();   // .jar files in <mc dir>/mods
