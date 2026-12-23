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

#include "proc.hpp"
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdlib>
#include <sstream>

int spawn(const std::vector<std::string>& argv, std::string* out, const std::filesystem::path* cwd,
          const std::string* in, const char* stop_on) {
    if (argv.empty() || argv[0].empty()) return -1;
    int fds[2] = {-1, -1}, ins[2] = {-1, -1};
    if (out && pipe(fds) != 0) return -1;
    if (in && pipe(ins) != 0) { if (out) { close(fds[0]); close(fds[1]); } return -1; }
    pid_t pid = fork();
    if (pid < 0) {
        if (out) { close(fds[0]); close(fds[1]); }
        if (in) { close(ins[0]); close(ins[1]); }
        return -1;
    }
    if (pid == 0) {
        if (out) { dup2(fds[1], STDOUT_FILENO); close(fds[0]); close(fds[1]); }
        if (in) { dup2(ins[0], STDIN_FILENO); close(ins[0]); close(ins[1]); }
        if (cwd && chdir(cwd->c_str()) != 0) _exit(126);
        std::vector<char*> av;
        for (auto& a : argv) av.push_back(const_cast<char*>(a.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        perror("exec");
        _exit(127);
    }
    if (in) {
        close(ins[0]);
        for (size_t off = 0; off < in->size();) {
            ssize_t n = write(ins[1], in->data() + off, in->size() - off);
            if (n <= 0) break;
            off += static_cast<size_t>(n);
        }
        close(ins[1]);
    }
    if (out) {
        close(fds[1]);
        char buf[4096];
        for (ssize_t n; (n = read(fds[0], buf, sizeof buf)) > 0;) {
            out->append(buf, n);
            bool stop = out->size() > (1u << 20);
            if (stop_on) {
                size_t at = out->find(stop_on);
                stop = stop || (at != std::string::npos && out->find('\n', at) != std::string::npos);
            }
            if (stop) { kill(pid, SIGKILL); break; }
        }
        close(fds[0]);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

bool on_path(const std::string& name) {
    const char* path = std::getenv("PATH");
    if (!path) return false;
    std::stringstream ss(path);
    for (std::string dir; std::getline(ss, dir, ':');)
        if (!dir.empty() && access((dir + "/" + name).c_str(), X_OK) == 0) return true;
    return false;
}
