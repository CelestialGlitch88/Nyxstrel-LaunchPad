# A custom minecraft launcher built to run Minecraft Java, Bedrock and Rust edition.
# Copyright (C) 2026  GalacticLagg19
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
# Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
# option) any later version.
#
# This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
# implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License
# for more details.
#
# You should have received a copy of the GNU General Public License along with this program. If not, see
# <https://www.gnu.org/licenses/>.

cmake_minimum_required(VERSION 3.16)
project(nyxstrel-launchpad CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(nlohmann_json 3.2.0 REQUIRED)
find_package(CURL REQUIRED)
find_package(Threads REQUIRED)
add_executable(nyxstrel-launchpad src/main.cpp src/auth.cpp src/http.cpp src/launch.cpp src/horizon.cpp src/proc.cpp src/bedrock.cpp src/settings.cpp src/detect.cpp src/instances.cpp src/optionprofiles.cpp src/mods.cpp)
target_link_libraries(nyxstrel-launchpad PRIVATE nlohmann_json::nlohmann_json CURL::libcurl Threads::Threads)

# Optional GTK3 front end (skipped if GTK3 dev files are missing)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(GTK3 QUIET gtk+-3.0)
endif()
if(GTK3_FOUND)
  add_executable(nyxstrel-launchpad-gui src/gui.cpp src/auth.cpp src/http.cpp src/launch.cpp src/horizon.cpp src/proc.cpp src/bedrock.cpp src/settings.cpp src/detect.cpp src/instances.cpp src/optionprofiles.cpp src/mods.cpp)
  target_include_directories(nyxstrel-launchpad-gui PRIVATE ${GTK3_INCLUDE_DIRS})
  target_link_directories(nyxstrel-launchpad-gui PRIVATE ${GTK3_LIBRARY_DIRS})
  target_link_libraries(nyxstrel-launchpad-gui PRIVATE ${GTK3_LIBRARIES} nlohmann_json::nlohmann_json CURL::libcurl Threads::Threads)
else()
  message(WARNING "GTK3 not found - building CLI only (sudo apt install libgtk-3-dev)")
endif()
