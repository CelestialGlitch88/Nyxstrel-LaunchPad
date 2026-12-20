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

// Runs argv (PATH lookup) and waits. With out != nullptr, captures stdout; otherwise inherits it.
// cwd, if given, becomes the child's working directory. Returns the exit code, or -1 if it
// could not run.
// in, if given, is written to the child's stdin, which is then closed.
// stop_on, if given (with out): the child is killed once the output contains that text and the
// line holding it is complete. Captured output is also capped at 1 MiB (the child is killed beyond
// that), so a program that loops forever on end-of-input cannot hang or flood us.
int spawn(const std::vector<std::string>& argv, std::string* out = nullptr,
          const std::filesystem::path* cwd = nullptr, const std::string* in = nullptr,
          const char* stop_on = nullptr);

// True if `name` is an executable on PATH.
bool on_path(const std::string& name);
