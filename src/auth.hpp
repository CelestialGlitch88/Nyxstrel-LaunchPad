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
#include <ctime>
#include <optional>
#include <string>

// Standalone Microsoft -> Xbox Live -> XSTS -> Minecraft Services login,
// using the same gateway and client ID as the official launcher.
// Only the Microsoft refresh token is stored (~/.config/nyxstrel-launchpad/account.json, 0600).
struct Session {
    std::string username;
    std::string uuid;         // profile id, undashed
    std::string accessToken;  // Minecraft access token
    std::time_t expiresAt = 0;
};

bool login_device_code(std::string& err);               // interactive, one time
std::optional<Session> get_session(std::string& err);   // refreshes from stored token
