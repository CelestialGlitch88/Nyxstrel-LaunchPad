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

struct DlJob {
    std::string url;
    std::filesystem::path path;
    long long size = 0;  // expected size in bytes; 0 = unknown (existing file is trusted)
};

bool http_get_string(const std::string& url, std::string& out, std::string& err, const std::vector<std::string>& headers = {});
bool http_post_json(const std::string& url, const std::string& body, std::string& out, std::string& err);
std::string url_encode(const std::string& s);
// Skips files that already exist with the expected size. Downloads to .part, then renames.
bool download_all(const std::vector<DlJob>& jobs, int threads, std::string& err);
