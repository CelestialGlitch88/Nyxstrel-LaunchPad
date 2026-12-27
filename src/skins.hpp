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

// Skins and capes of the signed-in account, through the Minecraft services API (access token from get_session).
struct Cape { std::string id, name; bool active = false; std::string url; };
struct SkinProfile {
    std::string name, skinUrl, variant;   // variant: "classic" or "slim"; empty when the default skin is in use
    std::vector<Cape> capes;              // only capes the account owns
};

bool fetch_skin_profile(const std::string& token, SkinProfile& out, std::string& err);
bool check_skin_file(const std::filesystem::path& png, std::string& err);   // a 64x64 or 64x32 PNG
bool upload_skin(const std::string& token, const std::filesystem::path& png, const std::string& variant, std::string& err);
bool reset_skin(const std::string& token, std::string& err);                // back to the default skin
bool set_cape(const std::string& token, const std::string& capeId, std::string& err);   // empty id hides the cape
