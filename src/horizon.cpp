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

#include "horizon.hpp"
#include "auth.hpp"
#include "http.hpp"
#include "launch.hpp"
#include <cctype>
#include <algorithm>
#include <nlohmann/json.hpp>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

const std::string REPO_RELEASES_API = "https://api.github.com/repos/horizon-rust/horizon/releases?per_page=100";
const std::string REPO_DOWNLOAD_BASE = "https://github.com/horizon-rust/horizon/releases/download/";
const std::string ARCHIVE = "horizon-linux-x86_64.tar.gz";
const std::string TOP = "horizon-linux-x86_64";   // the archive's top-level folder

// Runs argv (PATH lookup). With out != nullptr, captures stdout; otherwise inherits it.
// Returns the exit code, or -1 if it could not run.
int spawn(const std::vector<std::string>& argv, std::string* out = nullptr) {
    int fds[2] = {-1, -1};
    if (out && pipe(fds) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { if (out) { close(fds[0]); close(fds[1]); } return -1; }
    if (pid == 0) {
        if (out) { dup2(fds[1], STDOUT_FILENO); close(fds[0]); close(fds[1]); }
        std::vector<char*> av;
        for (auto& a : argv) av.push_back(const_cast<char*>(a.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        perror("exec");
        _exit(127);
    }
    if (out) {
        close(fds[1]);
        char buf[4096];
        for (ssize_t n; (n = read(fds[0], buf, sizeof buf)) > 0;) out->append(buf, n);
        close(fds[0]);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

fs::path root_dir() { return minecraft_dir() / APP_DIR / "horizon"; }
fs::path builds_dir() { return root_dir() / "builds"; }

bool read_json(const fs::path& p, json& out) {
    std::ifstream f(p);
    out = json::parse(f, nullptr, false);
    return !out.is_discarded();
}

std::string lower_copy(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string read_first_token(const fs::path& p) {
    std::ifstream f(p);
    std::string s;
    f >> s;
    return s;
}

// Converts a GitHub release tag into a safe single directory component (no path traversal).
std::string safe_tag_dir(const std::string& tag) {
    if (tag.empty() || tag.size() > 128) return "";
    std::string out;
    out.reserve(tag.size());
    for (unsigned char ch : tag) {
        if (std::isalnum(ch) || ch == '.' || ch == '-' || ch == '_') out.push_back(static_cast<char>(ch));
        else if (ch == '/') out.push_back('_');
        else return "";
    }
    if (out.empty() || out[0] == '.' || out.find("..") != std::string::npos) return "";
    return out;
}

bool has_build_bins(const fs::path& dir) {
    return access((dir / "horizon-client").c_str(), X_OK) == 0 &&
           access((dir / "horizon-prepare").c_str(), X_OK) == 0;
}

// Moves the legacy single-build folder (horizon/build) into horizon/builds/nightly once.
void migrate_legacy_build() {
    std::error_code ec;
    fs::path oldDir = root_dir() / "build";
    fs::path newDir = builds_dir() / "nightly";
    if (fs::is_directory(oldDir, ec) && !fs::exists(newDir, ec)) {
        fs::create_directories(builds_dir(), ec);
        fs::rename(oldDir, newDir, ec);
        if (!ec) std::ofstream(newDir / ".tag") << "nightly";
    }
}

struct SemVer {
    int major = 0, minor = 0, patch = 0;
    bool valid = false;
};

// Extracts a leading or embedded X.Y[.Z] semver (skipping 4-digit calendar years like 2026-12-20).
SemVer parse_semver(const std::string& s) {
    for (size_t i = 0; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) continue;
        if (i > 0 && std::isalnum(static_cast<unsigned char>(s[i - 1])) &&
            s[i - 1] != 'v' && s[i - 1] != 'V') continue;
        size_t p = i;
        auto read_num = [&](int& out) -> bool {
            if (p >= s.size() || !std::isdigit(static_cast<unsigned char>(s[p]))) return false;
            long val = 0;
            size_t start = p;
            while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p]))) {
                val = val * 10 + (s[p] - '0');
                if (val > 99999) return false;
                ++p;
            }
            if (p - start >= 4) return false;   // skip calendar years such as 2026
            out = static_cast<int>(val);
            return true;
        };
        SemVer v;
        if (!read_num(v.major)) continue;
        if (p >= s.size() || s[p] != '.') continue;
        ++p;
        if (!read_num(v.minor)) continue;
        if (p < s.size() && s[p] == '.') {
            ++p;
            if (!read_num(v.patch)) v.patch = 0;
        }
        v.valid = true;
        return v;
    }
    return {};
}

std::string fetch_expected_sha256(const std::string& sumsUrl) {
    if (sumsUrl.empty()) return "";
    std::string sums, sumsErr;
    if (!http_get_string(sumsUrl, sums, sumsErr)) return "";
    std::istringstream ss(sums);
    for (std::string line; std::getline(ss, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.size() > 66 && line.compare(line.size() - ARCHIVE.size(), ARCHIVE.size(), ARCHIVE) == 0)
            return line.substr(0, 64);
    }
    return "";
}

bool release_notes_indicate_major(const HorizonRelease& rel, const fs::path& installedDir, std::string& why) {
    std::string text = lower_copy(rel.name + "\n" + rel.body);
    static const char* MARKERS[] = {
        "major update", "major release", "[major]", "breaking change", "breaking:",
        "mandatory update", "required update", "critical update", "security update"
    };
    for (const char* m : MARKERS) {
        if (text.find(m) != std::string::npos) {
            why = std::string("GitHub release notes report a ") + m;
            return true;
        }
    }
    // Check if the release announces a different Minecraft version than the installed research-lock.json
    json lock;
    if (read_json(installedDir / "research-lock.json", lock) && lock.contains("minecraft")) {
        std::string curMc = lock["minecraft"].value("version", "");
        if (!curMc.empty()) {
            size_t pos = text.find("minecraft ");
            while (pos != std::string::npos) {
                size_t s = pos + 10;
                size_t e = s;
                while (e < text.size() && (std::isdigit(static_cast<unsigned char>(text[e])) || text[e] == '.')) ++e;
                std::string mentioned = text.substr(s, e - s);
                if (mentioned.find('.') != std::string::npos && mentioned != curMc && mentioned.size() >= 3) {
                    why = "targets a newer Minecraft version (" + curMc + " -> " + mentioned + ")";
                    return true;
                }
                pos = text.find("minecraft ", e);
            }
        }
    }
    return false;
}

// Resolves a requested tag (or "latest") against the repo's GitHub releases, falling back to the
// direct release URL if the GitHub API is unreachable or rate-limited.
bool resolve_release(const std::string& requested, HorizonRelease& out, std::string& err) {
    std::string listErr;
    auto all = horizon_releases(listErr);
    std::string want = requested.empty() ? "nightly" : requested;
    std::string wantLower = lower_copy(want);

    if (!all.empty()) {
        if (wantLower == "latest") {
            out = all.front();
            return true;
        }
        for (const auto& r : all) {
            if (r.tag == want || lower_copy(r.tag) == wantLower || lower_copy(r.name) == wantLower) {
                out = r;
                return true;
            }
        }
    }

    if (wantLower == "latest") {
        err = listErr.empty() ? "no playable Horizon releases found on GitHub" : listErr;
        return false;
    }

    // Fallback to direct GitHub release asset URLs (handles older tags beyond per_page=100 or API rate limits).
    out.tag = want;
    out.name = want;
    out.archive_url = REPO_DOWNLOAD_BASE + want + "/" + ARCHIVE;
    out.sums_url = REPO_DOWNLOAD_BASE + want + "/SHA256SUMS";
    return true;
}

// Downloads the chosen Horizon release archive, checks it against SHA256SUMS when available, and unpacks
// only what playing needs (client + preparer + their data); the server, tools and ctl are skipped.
bool ensure_build(const std::string& requested, bool update, fs::path& outDir, std::string& err) {
    migrate_legacy_build();

    std::string want = requested.empty() ? "nightly" : requested;
    std::string dirName = safe_tag_dir(want);

    // Offline fast path: if a concrete tag is already installed and we aren't updating, skip the network.
    if (!update && lower_copy(want) != "latest" && !dirName.empty()) {
        fs::path local = builds_dir() / dirName;
        if (has_build_bins(local)) {
            outDir = local;
            return true;
        }
    }

    HorizonRelease rel;
    if (!resolve_release(want, rel, err)) return false;

    dirName = safe_tag_dir(rel.tag);
    if (dirName.empty()) {
        err = "unsafe Horizon release tag: " + rel.tag;
        return false;
    }

    fs::path b = builds_dir() / dirName;
    fs::path stamp = b / ".archive-sha256";
    bool have = has_build_bins(b);
    if (have && !update) {
        outDir = b;
        return true;
    }

    std::string expected = fetch_expected_sha256(rel.sums_url);
    if (have && !expected.empty()) {
        std::string cur = read_first_token(stamp);
        if (cur == expected) {
            std::cout << "Horizon (" << rel.tag << ") is up to date." << std::endl;
            outDir = b;
            return true;
        }
    }

    fs::path archive = root_dir() / (dirName + "-" + ARCHIVE);
    std::error_code ec;
    fs::create_directories(root_dir(), ec);
    fs::remove(archive, ec);
    std::cout << "Downloading Horizon " << rel.tag << " (about 55 MB)..." << std::endl;
    if (!download_all({{rel.archive_url, archive, 0}}, 1, err)) return false;

    if (!expected.empty()) {
        std::string sum;
        if (spawn({"sha256sum", archive.string()}, &sum) != 0 || sum.size() < 64) {
            err = "could not run sha256sum to verify the download";
            return false;
        }
        if (sum.substr(0, 64) != expected) {
            fs::remove(archive, ec);
            err = "Horizon download failed its SHA-256 check";
            return false;
        }
    }

    fs::remove_all(b, ec);
    fs::create_directories(b, ec);
    if (spawn({"tar", "-xzf", archive.string(), "-C", b.string(), "--strip-components=1",
               "--exclude=" + TOP + "/tools", "--exclude=" + TOP + "/horizon-server",
               "--exclude=" + TOP + "/horizon-ctl"}) != 0) {
        err = "could not unpack the Horizon archive (is `tar` installed?)";
        return false;
    }
    fs::remove(archive, ec);
    if (!expected.empty()) std::ofstream(stamp) << expected;
    std::ofstream(b / ".tag") << rel.tag;
    if (!rel.published.empty()) std::ofstream(b / ".published") << rel.published;

    if (!has_build_bins(b)) {
        err = "the Horizon archive did not contain the client and preparer";
        return false;
    }
    outDir = b;
    return true;
}

} // namespace

std::vector<HorizonRelease> horizon_releases(std::string& err) {
    std::string body;
    if (!http_get_string(REPO_RELEASES_API, body, err,
                         {"Accept: application/vnd.github+json", "X-GitHub-Api-Version: 2022-11-28"})) {
        return {};
    }
    json arr = json::parse(body, nullptr, false);
    if (!arr.is_array()) {
        err = "unexpected reply from GitHub releases API";
        return {};
    }

    std::vector<HorizonRelease> out;
    for (const auto& item : arr) {
        if (!item.is_object() || item.value("draft", false)) continue;
        std::string tag = item.value("tag_name", "");
        if (tag.empty() || !item.contains("assets") || !item["assets"].is_array()) continue;

        std::string archiveUrl, sumsUrl;
        for (const auto& a : item["assets"]) {
            if (!a.is_object()) continue;
            std::string aname = a.value("name", "");
            if (aname == ARCHIVE) archiveUrl = a.value("browser_download_url", "");
            else if (aname == "SHA256SUMS") sumsUrl = a.value("browser_download_url", "");
        }
        if (archiveUrl.empty()) continue;   // skips launcher@... and sdk-... releases

        HorizonRelease r;
        r.tag = tag;
        r.name = item.value("name", tag);
        if (r.name.empty()) r.name = tag;
        std::string pub = item.value("published_at", "");
        r.published = pub.size() >= 10 ? pub.substr(0, 10) : pub;
        r.body = item.value("body", "");
        r.archive_url = archiveUrl;
        r.sums_url = sumsUrl;
        r.prerelease = item.value("prerelease", false);
        out.push_back(std::move(r));
    }
    return out;
}

std::vector<std::string> horizon_installed_versions() {
    migrate_legacy_build();
    std::vector<std::string> out;
    std::error_code ec;
    fs::path dir = builds_dir();
    if (!fs::is_directory(dir, ec)) return out;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_directory(ec) || !has_build_bins(e.path())) continue;
        std::string tag;
        std::ifstream f(e.path() / ".tag");
        if (f && std::getline(f, tag) && !tag.empty()) out.push_back(tag);
        else out.push_back(e.path().filename().string());
    }
    std::sort(out.begin(), out.end());
    return out;
}

HorizonUpdateInfo horizon_check_update(const std::string& version, std::string& err) {
    migrate_legacy_build();
    HorizonUpdateInfo info;
    std::string want = version.empty() ? "nightly" : version;
    info.current_tag = want;

    std::string dirName = safe_tag_dir(want);
    fs::path localDir = dirName.empty() ? fs::path() : builds_dir() / dirName;
    info.installed = !localDir.empty() && has_build_bins(localDir);
    if (info.installed) info.current_sha256 = read_first_token(localDir / ".archive-sha256");

    auto all = horizon_releases(err);
    if (all.empty()) {
        if (err.empty()) err = "no playable Horizon releases found on GitHub";
        return info;
    }

    // Find the matching release for `want` (same tag), plus the newest playable release on the repo.
    std::string wantLower = lower_copy(want);
    const HorizonRelease* matched = nullptr;
    for (const auto& r : all) {
        if (r.tag == want || lower_copy(r.tag) == wantLower) { matched = &r; break; }
    }
    const HorizonRelease& newest = all.front();
    // If the requested tag exists (e.g. "nightly" or a pinned tag), check whether that tag itself was
    // updated (republished SHA256SUMS) OR whether a newer release is available on the repo.
    const HorizonRelease* target = matched ? matched : &newest;
    if (matched && matched != &newest && wantLower != "nightly") {
        // For a pinned/dated release, also check if a newer release exists on the repo.
        target = &newest;
    }

    info.latest_tag = target->tag;
    info.latest_name = target->name;
    info.published = target->published;
    info.latest_sha256 = fetch_expected_sha256(target->sums_url);

    if (!info.installed) {
        info.kind = HorizonUpdateKind::None;
        info.reason = "not installed locally yet";
        return info;
    }

    bool sameTag = (lower_copy(target->tag) == wantLower);
    bool changed = false;
    if (!sameTag) {
        changed = true;
    } else if (!info.latest_sha256.empty() && !info.current_sha256.empty()) {
        changed = (info.latest_sha256 != info.current_sha256);
    } else if (!target->published.empty()) {
        std::string curPub = read_first_token(localDir / ".published");
        if (!curPub.empty() && curPub != target->published) changed = true;
    }

    if (!changed) {
        info.kind = HorizonUpdateKind::None;
        info.reason = "up to date";
        return info;
    }

    // Classify Major vs Minor based on SemVer (when tags/names have versions) and GitHub release notes.
    SemVer curV = parse_semver(want);
    SemVer newV = parse_semver(target->tag);
    if (!newV.valid) newV = parse_semver(target->name);

    if (curV.valid && newV.valid && newV.major > curV.major) {
        info.kind = HorizonUpdateKind::Major;
        info.reason = "major version bump (" + std::to_string(curV.major) + "." + std::to_string(curV.minor) +
                      " -> " + std::to_string(newV.major) + "." + std::to_string(newV.minor) + ")";
        return info;
    }

    std::string noteWhy;
    if (release_notes_indicate_major(*target, localDir, noteWhy)) {
        info.kind = HorizonUpdateKind::Major;
        info.reason = noteWhy;
        return info;
    }

    info.kind = HorizonUpdateKind::Minor;
    if (curV.valid && newV.valid) {
        info.reason = "minor/patch version update (" + std::to_string(curV.major) + "." + std::to_string(curV.minor) +
                      "." + std::to_string(curV.patch) + " -> " + std::to_string(newV.major) + "." +
                      std::to_string(newV.minor) + "." + std::to_string(newV.patch) + ")";
    } else if (!sameTag) {
        info.reason = "newer release available on GitHub (" + target->tag + ")";
    } else {
        info.reason = "new build published for " + target->tag;
    }
    return info;
}

int run_horizon(std::string& err, HorizonUpdatePolicy policy, const std::string& version) {
    auto session = get_session(err);
    if (!session) return -1;

    std::string targetVersion = version.empty() ? "nightly" : version;
    bool forceUpdate = (policy == HorizonUpdatePolicy::ForceUpdate);

    if (policy == HorizonUpdatePolicy::Auto) {
        std::string checkErr;
        HorizonUpdateInfo info = horizon_check_update(targetVersion, checkErr);
        if (!checkErr.empty()) {
            // Don't block playing offline if the build is already installed locally.
            std::cerr << "Note: could not check GitHub for Horizon updates (" << checkErr << ")." << std::endl;
        } else if (info.installed && info.kind == HorizonUpdateKind::Major) {
            std::cout << "Major Horizon update available (" << info.current_tag << " -> " << info.latest_tag
                      << ": " << info.reason << "). Updating automatically..." << std::endl;
            targetVersion = info.latest_tag;
            forceUpdate = true;
        } else if (info.installed && info.kind == HorizonUpdateKind::Minor) {
            std::cout << "Minor Horizon update available (" << info.current_tag << " -> " << info.latest_tag
                      << ": " << info.reason << ")." << std::endl;
            if (isatty(STDIN_FILENO)) {
                std::cout << "Update now? [y/N]: " << std::flush;
                std::string ans;
                if (std::getline(std::cin, ans) && !ans.empty() && (ans[0] == 'y' || ans[0] == 'Y')) {
                    targetVersion = info.latest_tag;
                    forceUpdate = true;
                } else {
                    std::cout << "Keeping current build (" << info.current_tag << ")." << std::endl;
                }
            } else {
                std::cout << "Keeping current build (" << info.current_tag
                          << "). Run `nyxstrel-launchpad horizon update " << info.latest_tag
                          << "` whenever you're ready to move ahead." << std::endl;
            }
        }
    }

    fs::path build;
    if (!ensure_build(targetVersion, forceUpdate, build, err)) return -1;

    // The game version this build is pinned to (research-lock.json), normally 26.3 or 26.4.
    json lock;
    std::string ver = "26.3";
    if (read_json(build / "research-lock.json", lock) && lock.contains("minecraft"))
        ver = lock["minecraft"].value("version", ver);
    // The version becomes part of file paths, so a tampered lock file must not be able to climb out of them.
    if (ver.empty() || ver.size() > 64 || ver[0] == '.' ||
        !std::all_of(ver.begin(), ver.end(), [](unsigned char ch) { return std::isalnum(ch) || ch == '.' || ch == '-' || ch == '_'; })) {
        err = "research-lock.json has an unsafe game version: " + ver;
        return -1;
    }

    if (launch_game(ver, *session, err, false) < 0) return -1;   // game files + Mojang's Java runtime

    json meta;
    if (!read_json(minecraft_dir() / "versions" / ver / (ver + ".json"), meta) ||
        !meta.contains("downloads") || !meta["downloads"].contains("server")) {
        err = "no server jar listed in the " + ver + " version file";
        return -1;
    }
    fs::path jar = root_dir() / "server-jars" / (ver + ".jar");
    auto& srv = meta["downloads"]["server"];
    if (!download_all({{srv["url"], jar, srv.value("size", 0LL)}}, 1, err)) return -1;

    fs::path home = root_dir() / "home";
    std::error_code ec;
    fs::create_directories(home, ec);
    setenv("HORIZON_HOME", home.c_str(), 0);

    std::string gaps;
    if (spawn({(build / "horizon-prepare").string(), "--check"}, &gaps) != 0) {
        std::cout << "Preparing Horizon's resources from your game files (first run takes a while)..." << std::endl;
        std::vector<std::string> args = {(build / "horizon-prepare").string(), "--prepare", "--complete",
                                         "--minecraft-dir", minecraft_dir().string(), "--server-jar", jar.string()};
        fs::path java = minecraft_dir() / APP_DIR / "runtime" / meta.value("javaVersion", json::object()).value("component", "");
        if (fs::exists(java / "bin" / "java")) { args.push_back("--java-home"); args.push_back(java.string()); }
        if (spawn(args) != 0) { err = "Horizon could not prepare its resources"; return -1; }
    }

    return spawn({(build / "horizon-client").string(), "--resources",
                  (build / ".local" / "horizon-client" / ver).string(),
                  "--game-dir", home.string(), "--home", home.string()});
}
