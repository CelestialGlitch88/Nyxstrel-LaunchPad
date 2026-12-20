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

// Horizon (Rust rewrite of Java Edition) straight from horizon-rust/horizon GitHub releases, no Horizon
// launcher involved. Everything lives in <minecraft dir>/nyxstrel-launchpad/horizon/:
//   builds/<tag>/  horizon-client, horizon-prepare and what they need (no server, tools or ctl)
//   home/          Horizon's game folder: worlds, options, logs
//   server-jars/   the vanilla server jar the preparer asks for
// Steps: game files + Java runtime via launch_game, download and SHA-256 check the chosen release,
// prepare resources from your own game files, start the client.

struct HorizonRelease {
    std::string tag;          // GitHub release tag_name, e.g. "nightly"
    std::string name;         // Display name from GitHub, e.g. "Nightly 2026-12-20 · c666da0"
    std::string published;    // YYYY-MM-DD from published_at (may be empty)
    std::string body;         // GitHub release notes (used to detect major/breaking updates)
    std::string archive_url;  // Direct download URL for horizon-linux-x86_64.tar.gz
    std::string sums_url;     // Direct download URL for SHA256SUMS (may be empty)
    bool prerelease = false;
};

enum class HorizonUpdateKind {
    None,    // Already up to date (or not installed yet)
    Minor,   // Optional update: user can choose whether to update now or stay on current build
    Major,   // Major/breaking update: launcher updates automatically
};

struct HorizonUpdateInfo {
    HorizonUpdateKind kind = HorizonUpdateKind::None;
    bool installed = false;
    std::string current_tag;
    std::string latest_tag;
    std::string latest_name;
    std::string published;
    std::string current_sha256;
    std::string latest_sha256;
    std::string reason;
};

enum class HorizonUpdatePolicy {
    Auto,         // Check GitHub: auto-update on Major, prompt (if interactive) on Minor
    ForceUpdate,  // Always update to latest for the selected version
    SkipCheck,    // Launch installed build without checking GitHub
};

// Lists playable Horizon releases from github.com/horizon-rust/horizon (those carrying horizon-linux-x86_64.tar.gz).
std::vector<HorizonRelease> horizon_releases(std::string& err);

// Lists Horizon release tags already downloaded on disk.
std::vector<std::string> horizon_installed_versions();

// Checks github.com/horizon-rust/horizon for updates to `version` and classifies any update as Major or Minor.
HorizonUpdateInfo horizon_check_update(const std::string& version, std::string& err);

// Runs the selected Horizon release (default "nightly"; "latest" picks the newest playable release).
// Returns the client's exit code, or -1 with err set.
int run_horizon(std::string& err, HorizonUpdatePolicy policy = HorizonUpdatePolicy::Auto,
                const std::string& version = "nightly");
