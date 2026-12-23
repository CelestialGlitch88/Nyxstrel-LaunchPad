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

#include "launch.hpp"
#include "http.hpp"
#include "optionprofiles.hpp"
#include "proc.hpp"
#include "settings.hpp"
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

#if defined(__aarch64__)
const char* ARCH = "arm64";
#else
const char* ARCH = "x86_64";
#endif

const char* RUNTIME_INDEX_URL =
    "https://piston-meta.mojang.com/v1/products/java-runtime/2ec0cc96c44e5a76b9c8b7c39df7210883d12871/all.json";

// Game files (versions/, libraries/, assets/, saves, options) live in the standard
// ~/.minecraft, shared with the official launcher, Prism and Horizon. Override: $MC_DIR.
// Launcher-only files (Java runtimes) go in the nyxstrel-launchpad/ subfolder.
fs::path data_dir() {
    const char* o = std::getenv("MC_DIR");
    if (o && *o) return o;
    const char* h = std::getenv("HOME");
    return fs::path(h ? h : ".") / ".minecraft";
}

std::set<std::string> g_features;   // features switched on for this launch

// Mojang rule semantics: no rules = allowed; otherwise the last matching rule wins.
// We enable no optional features, so any rule gated on "features" never matches.
bool rules_allow(const json& rules) {
    bool allowed = false;
    for (auto& r : rules) {
        bool match = true;
        if (r.contains("features"))   // optional launcher features, e.g. has_custom_resolution
            for (auto& [k, v] : r["features"].items())
                if ((g_features.count(k) > 0) != v.get<bool>()) match = false;
        if (r.contains("os")) {
            auto& os = r["os"];
            if (os.contains("name") && os["name"] != "linux") match = false;
            if (os.contains("arch") && os["arch"] != ARCH) match = false;
        }
        if (match) allowed = r["action"] == "allow";
    }
    return allowed;
}
bool entry_allowed(const json& e) { return !e.contains("rules") || rules_allow(e["rules"]); }

std::string expand(std::string s, const std::map<std::string, std::string>& vars) {
    for (auto& [k, v] : vars) {
        std::string key = "${" + k + "}";
        for (size_t p; (p = s.find(key)) != std::string::npos;) s.replace(p, key.size(), v);
    }
    return s;
}

void collect_args(const json& arr, const std::map<std::string, std::string>& vars,
                  std::vector<std::string>& out) {
    for (auto& el : arr) {
        if (el.is_string()) { out.push_back(expand(el, vars)); continue; }
        if (!entry_allowed(el)) continue;
        const json& v = el["value"];
        if (v.is_string()) out.push_back(expand(v, vars));
        else for (auto& x : v) out.push_back(expand(x, vars));
    }
}

bool read_json(const fs::path& p, json& out) {
    std::ifstream f(p);
    out = json::parse(f, nullptr, false);
    return !out.is_discarded();
}

// Reads <versions>/<id>/<id>.json if present, else resolves the id (or "latest") via Mojang's manifest.
bool load_own_meta(const std::string& requested, const fs::path& root,
                   std::string& id, json& meta, std::string& err) {
    id = requested;
    if (id.empty() || id[0] == '.' ||
        id.find('/') != std::string::npos ||
        id.find('\\') != std::string::npos ||
        id.find("..") != std::string::npos) {
        err = "unsafe version id: " + id;
        return false;
    }
    if (id != "latest") {
        fs::path cached = root / "versions" / id / (id + ".json");
        if (fs::exists(cached) && read_json(cached, meta)) return true;  // works offline
    }
    std::string body;
    if (!http_get_string("https://piston-meta.mojang.com/mc/game/version_manifest_v2.json", body, err))
        return false;
    json manifest = json::parse(body, nullptr, false);
    if (manifest.is_discarded()) { err = "bad version manifest"; return false; }
    if (id == "latest") id = manifest["latest"]["release"];
    for (auto& v : manifest["versions"]) {
        if (v["id"] != id) continue;
        fs::path p = root / "versions" / id / (id + ".json");
        if (!download_all({{v["url"], p, 0}}, 1, err)) return false;
        return read_json(p, meta);
    }
    err = "unknown version: " + id;
    return false;
}

// "group:artifact:version[:classifier][@ext]" -> group/artifact/version/artifact-version[-classifier].ext
std::string maven_path(const std::string& name) {
    std::string ext = "jar", n = name;
    if (size_t at = n.find('@'); at != std::string::npos) { ext = n.substr(at + 1); n.resize(at); }
    std::vector<std::string> p;
    std::stringstream ss(n);
    for (std::string x; std::getline(ss, x, ':');) p.push_back(x);
    if (p.size() < 3) return "";
    std::string group = p[0];
    std::replace(group.begin(), group.end(), '.', '/');
    std::string file = p[1] + "-" + p[2] + (p.size() > 3 ? "-" + p[3] : "") + "." + ext;
    return group + "/" + p[1] + "/" + p[2] + "/" + file;
}

// group:artifact[:classifier], i.e. a library's identity without its version
std::string lib_key(const json& lib) {
    if (!lib.contains("name")) return lib.value("downloads", json::object()).value("artifact", json::object()).value("path", "");
    std::vector<std::string> p;
    std::stringstream ss(lib["name"].get<std::string>());
    for (std::string x; std::getline(ss, x, ':');) p.push_back(x);
    return p.size() < 2 ? lib["name"].get<std::string>() : p[0] + ":" + p[1] + (p.size() > 3 ? ":" + p[3] : "");
}

// Modded profiles (Fabric, Quilt, Forge, NeoForge...) inherit a vanilla version: the child
// adds libraries (which win over the parent's) and arguments, and replaces mainClass etc.
json merge_inherited(json merged, const json& child) {
    for (auto& [k, v] : child.items())
        if (k != "libraries" && k != "arguments" && k != "inheritsFrom") merged[k] = v;

    json libs = json::array();
    std::set<std::string> seen;
    for (auto& l : child.value("libraries", json::array())) { libs.push_back(l); seen.insert(lib_key(l)); }
    for (auto& l : merged.value("libraries", json::array())) if (!seen.count(lib_key(l))) libs.push_back(l);
    merged["libraries"] = libs;

    if (child.contains("arguments") && merged.contains("arguments"))
        for (const char* kind : {"jvm", "game"}) {
            json a = merged["arguments"].value(kind, json::array());
            for (auto& x : child["arguments"].value(kind, json::array())) a.push_back(x);
            merged["arguments"][kind] = a;
        }
    return merged;
}

// jarId: the version whose client jar goes on the classpath (the root vanilla version).
bool load_version_meta(const std::string& requested, const fs::path& root, std::string& id,
                       json& meta, std::string& jarId, std::string& err) {
    if (!load_own_meta(requested, root, id, meta, err)) return false;
    jarId = id;
    if (!meta.contains("inheritsFrom")) return true;

    std::string parentId, parentJar;
    json parent;
    if (!load_version_meta(meta["inheritsFrom"], root, parentId, parent, parentJar, err)) return false;
    jarId = meta.value("jar", parentJar);
    meta = merge_inherited(parent, meta);
    return true;
}

// Mojang's own Java runtimes: the version JSON names the component it needs
// (e.g. java-runtime-delta); we download that one into <data>/runtime/<component>.
// Leaves javaBin empty (=> system java) when not applicable. x86_64 only: Mojang
// publishes no Linux ARM runtimes.
bool ensure_runtime(const json& meta, const fs::path& root, fs::path& javaBin, std::string& err) {
    javaBin.clear();
#if defined(__x86_64__)
    // old metadata has no javaVersion: those versions run on Mojang's Java 8 ("jre-legacy")
    std::string comp = meta.contains("javaVersion") ? meta["javaVersion"].value("component", "") : "jre-legacy";
    if (comp.empty()) return true;

    fs::path dir = root / APP_DIR / "runtime" / comp;
    fs::path bin = dir / "bin" / "java";
    if (fs::exists(dir / ".complete") && fs::exists(bin)) { javaBin = bin; return true; }

    std::string body;
    if (!http_get_string(RUNTIME_INDEX_URL, body, err)) return false;
    json all = json::parse(body, nullptr, false);
    if (all.is_discarded() || !all.contains("linux") || !all["linux"].contains(comp) ||
        all["linux"][comp].empty()) {
        err = "no Mojang Java runtime '" + comp + "' for this platform";
        return false;
    }
    std::string manifestUrl = all["linux"][comp][0]["manifest"]["url"];
    body.clear();
    if (!http_get_string(manifestUrl, body, err)) return false;
    json m = json::parse(body, nullptr, false);
    if (m.is_discarded() || !m.contains("files")) { err = "bad Java runtime manifest"; return false; }

    std::vector<DlJob> jobs;
    std::vector<fs::path> executables;
    std::vector<std::pair<fs::path, std::string>> links;
    for (auto& [rel, f] : m["files"].items()) {
        if (rel.find("..") != std::string::npos) continue;
        fs::path p = dir / rel;
        std::string type = f.value("type", "");
        if (type == "directory") fs::create_directories(p);
        else if (type == "file") {
            auto& raw = f["downloads"]["raw"];
            jobs.push_back({raw["url"], p, raw["size"]});
            if (f.value("executable", false)) executables.push_back(p);
        } else if (type == "link") links.push_back({p, f.value("target", "")});
    }

    std::cout << "Downloading Java runtime " << comp << " (" << jobs.size() << " files)..." << std::endl;
    if (!download_all(jobs, 8, err)) return false;

    for (auto& p : executables)
        fs::permissions(p, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                        fs::perm_options::add);
    for (auto& [p, target] : links) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        fs::remove(p, ec);
        fs::create_symlink(target, p, ec);
    }
    if (!fs::exists(bin)) { err = "runtime downloaded but bin/java is missing"; return false; }
    std::ofstream(dir / ".complete") << "ok";
    javaBin = bin;
    return true;
#else
    (void)meta; (void)root; (void)err;
    return true;
#endif
}

} // namespace

fs::path minecraft_dir() { return data_dir(); }

std::string java_for_version(const std::string& version, std::string& err) {
    if (const char* e = std::getenv("JAVA"); e && *e) return e;
    fs::path root = data_dir(), javaBin;
    std::string id, jarId;
    json meta;
    if (!load_version_meta(version, root, id, meta, jarId, err) || !ensure_runtime(meta, root, javaBin, err)) return "";
    return javaBin.empty() ? "java" : javaBin.string();
}

int launch_game(const std::string& requested, const Session& s, std::string& err, bool run, const LaunchOptions* opts) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    fs::path root = data_dir();
    std::string id;
    json meta;
    std::string jarId;
    if (!load_version_meta(requested, root, id, meta, jarId, err)) return -1;
    if (!meta.contains("arguments") && !meta.contains("minecraftArguments")) { err = id + ": no launch arguments in its metadata"; return -1; }

    std::vector<DlJob> jobs;
    std::string classpath;
    std::vector<fs::path> nativeJars;   // pre-1.19 LWJGL natives: jars of .so files to unpack

    for (auto& lib : meta["libraries"]) {
        if (!entry_allowed(lib)) continue;
        if (lib.contains("natives")) {   // classifier-based natives: unpacked into the natives folder, not on the classpath
            std::string cls = lib["natives"].value("linux", "");
            if (size_t at = cls.find("${arch}"); at != std::string::npos) cls.replace(at, 7, "64");
            json cl = lib.value("downloads", json::object()).value("classifiers", json::object());
            if (cls.empty() || !cl.contains(cls)) continue;   // no Linux natives for this library
            auto& a = cl[cls];
            fs::path p = root / "libraries" / a["path"].get<std::string>();
            jobs.push_back({a.value("url", ""), p, a.value("size", 0LL)});
            nativeJars.push_back(p);
            continue;
        }
        fs::path p;
        std::string url;
        long long size = 0;
        if (lib.contains("downloads") && lib["downloads"].contains("artifact")) {
            auto& a = lib["downloads"]["artifact"];
            p = root / "libraries" / a["path"].get<std::string>();
            url = a.value("url", "");
            size = a.value("size", 0LL);
        } else if (lib.contains("name") && !maven_path(lib["name"]).empty()) {   // Fabric/Quilt style
            std::string rel = maven_path(lib["name"]);
            std::string base = lib.value("url", "https://libraries.minecraft.net/");
            if (base.back() != '/') base += '/';
            p = root / "libraries" / rel;
            url = base + rel;
        } else continue;
        if (!url.empty()) jobs.push_back({url, p, size});   // no url = installed locally (e.g. by Forge)
        classpath += p.string() + ":";
    }
    fs::path jar = root / "versions" / jarId / (jarId + ".jar");
    jobs.push_back({meta["downloads"]["client"]["url"], jar, meta["downloads"]["client"]["size"]});
    classpath += jar.string();

    std::string assetId = meta["assetIndex"]["id"];
    fs::path indexPath = root / "assets" / "indexes" / (assetId + ".json");
    std::cout << "Fetching libraries, client and asset index..." << std::endl;
    jobs.push_back({meta["assetIndex"]["url"], indexPath, meta["assetIndex"]["size"]});
    // asset index must exist before we can list assets, so fetch it first
    if (!download_all({jobs.back()}, 1, err)) return -1;
    jobs.pop_back();

    json index;
    if (!read_json(indexPath, index)) { err = "bad asset index"; return -1; }
    for (auto& [name, o] : index["objects"].items()) {
        std::string h = o["hash"];
        jobs.push_back({"https://resources.download.minecraft.net/" + h.substr(0, 2) + "/" + h,
                        root / "assets" / "objects" / h.substr(0, 2) / h, o["size"]});
    }
    if (!download_all(jobs, 8, err)) return -1;

    fs::path gameDir = (opts && !opts->game_dir.empty()) ? opts->game_dir : root;
    fs::path natives = root / "versions" / id / "natives";
    fs::create_directories(gameDir);
    fs::create_directories(natives);

    if (!nativeJars.empty() && !fs::exists(natives / ".done")) {
        if (!on_path("unzip")) { err = id + " needs unzip to unpack its native libraries (sudo apt install unzip)"; return -1; }
        for (auto& j : nativeJars)
            if (spawn({"unzip", "-o", "-q", j.string(), "-x", "META-INF/*", "-d", natives.string()}) > 1) {
                err = "could not unpack " + j.filename().string();
                return -1;
            }
        std::ofstream(natives / ".done") << "ok";
    }

    // Old asset indexes: "virtual" ones are laid out under assets/virtual/legacy, and "map_to_resources"
    // ones (before 1.6) live in <game dir>/resources, by their original file names.
    fs::path gameAssets = root / "assets";
    bool virtualAssets = index.value("virtual", false), toResources = index.value("map_to_resources", false);
    if (virtualAssets || toResources) {
        gameAssets = virtualAssets ? root / "assets" / "virtual" / "legacy" : gameDir / "resources";
        for (auto& [name, o] : index["objects"].items()) {
            std::string h = o["hash"];
            fs::path src = root / "assets" / "objects" / h.substr(0, 2) / h, dst = gameAssets / name;
            std::error_code ec;
            if (fs::exists(dst, ec)) continue;
            fs::create_directories(dst.parent_path(), ec);
            fs::copy_file(src, dst, ec);
        }
    }

    Settings st0 = opts ? opts->jvm : load_settings();
    g_features.clear();
    if (st0.width > 0 && st0.height > 0) g_features.insert("has_custom_resolution");
    std::map<std::string, std::string> vars = {
        {"auth_player_name", s.username}, {"auth_uuid", s.uuid}, {"auth_access_token", s.accessToken},
        {"version_name", id}, {"version_type", meta.value("type", "release")},
        {"game_directory", gameDir.string()}, {"assets_root", (root / "assets").string()},
        {"assets_index_name", assetId}, {"natives_directory", natives.string()},
        {"library_directory", (root / "libraries").string()}, {"classpath", classpath},
        {"classpath_separator", ":"}, {"user_type", "msa"}, {"clientid", ""}, {"auth_xuid", ""},
        {"launcher_name", "nyxstrel-launchpad"}, {"launcher_version", "0.1"},
        {"auth_session", "token:" + s.accessToken + ":" + s.uuid}, {"game_assets", gameAssets.string()},
        {"user_properties", "{}"}, {"profile_name", s.username},
        {"resolution_width", std::to_string(st0.width)}, {"resolution_height", std::to_string(st0.height)}};

    std::vector<std::string> argv;
    const char* javaEnv = std::getenv("JAVA");   // explicit override wins
    Settings& st = st0;
    std::string userJava = javaEnv && *javaEnv ? javaEnv : st.java;
    fs::path javaBin;
    if ((userJava.empty() || !run) && !ensure_runtime(meta, root, javaBin, err)) return -1;
    if (!run) {
        std::cout << "Installed " << id << " in " << root.string() << std::endl;
        if (!javaBin.empty()) std::cout << "Java: " << javaBin.string() << std::endl;
        return 0;
    }
    argv.push_back(!userJava.empty() ? userJava : !javaBin.empty() ? javaBin.string() : "java");
    argv.push_back("-Xmx" + (st.memory.empty() ? default_memory() : st.memory));   // default: 25% of RAM
    for (auto& a : split_args(st.args)) argv.push_back(a);
    if (meta.contains("arguments")) {
        collect_args(meta["arguments"]["jvm"], vars, argv);
        argv.push_back(meta["mainClass"]);
        collect_args(meta["arguments"]["game"], vars, argv);
    } else {   // legacy metadata: one "minecraftArguments" string and no JVM arguments of its own
        argv.push_back("-Djava.library.path=" + natives.string());
        argv.push_back("-Dminecraft.applet.TargetDirectory=" + gameDir.string());
        argv.push_back("-cp");
        argv.push_back(classpath);
        argv.push_back(meta["mainClass"]);
        for (auto& a : split_args(meta["minecraftArguments"].get<std::string>())) argv.push_back(expand(a, vars));
        if (st.width > 0 && st.height > 0) {   // legacy metadata has no resolution rule of its own
            argv.push_back("--width");
            argv.push_back(std::to_string(st.width));
            argv.push_back("--height");
            argv.push_back(std::to_string(st.height));
        }
    }

    if (javaBin.empty() && meta.contains("javaVersion"))
        std::cout << "Requires Java " << meta["javaVersion"]["majorVersion"] << " or newer." << std::endl;
    if (!st.options_profile.empty()) {   // edit options.txt for what you're about to do
        OptionProfile prof;
        int changed = 0, dataVersion = 0;
        std::string perr;
        std::vector<std::string> report;
        if (!load_profile(st.options_profile, prof)) std::cout << "Options profile \"" << st.options_profile << "\" not found; skipping." << std::endl;
        else {
            bool hasVersion = false;   // a missing "version" line makes the game run old-format fixers, so supply it
            {
                std::ifstream f(gameDir / "options.txt");
                for (std::string l; std::getline(f, l);) if (l.rfind("version:", 0) == 0) hasVersion = true;
            }
            if (!hasVersion && on_path("unzip")) {
                std::string vj;
                spawn({"unzip", "-p", jar.string(), "version.json"}, &vj);
                json j = json::parse(vj, nullptr, false);
                if (j.is_object()) dataVersion = j.value("world_version", 0);
            }
            VersionCtx ver = version_ctx(jarId, meta.value("releaseTime", ""));   // the base game, also for Fabric/Forge
            if (!apply_profile(prof, gameDir, changed, perr, &report, dataVersion, &ver)) std::cout << "Could not apply options profile: " << perr << std::endl;
            else {
                std::cout << "Options profile \"" << prof.name << "\": " << changed << " change(s) to " << (gameDir / "options.txt").string() << std::endl;
                for (size_t k = 0; k < report.size() && k < 25; ++k) std::cout << "  " << report[k] << std::endl;
                if (report.size() > 25) std::cout << "  ... and " << report.size() - 25 << " more" << std::endl;
            }
        }
    }
    std::cout << "Launching " << id << " as " << s.username << std::endl;

    pid_t pid = fork();
    if (pid < 0) { err = "fork failed"; return -1; }
    if (pid == 0) {
        if (chdir(gameDir.c_str()) != 0) _exit(126);
        std::vector<char*> cargv;
        for (auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
        cargv.push_back(nullptr);
        execvp(cargv[0], cargv.data());
        perror("exec java");
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void migrate_app_data() {
    const char* x = std::getenv("XDG_CONFIG_HOME");
    const char* h = std::getenv("HOME");
    fs::path config = x && *x ? fs::path(x) : fs::path(h ? h : ".") / ".config";
    for (const fs::path& base : {minecraft_dir(), config}) {
        std::error_code ec;
        fs::path from = base / "mc_launcher", to = base / APP_DIR;   // "mc_launcher" is the pre-rename folder name
        if (fs::is_directory(from, ec) && !fs::exists(to, ec)) fs::rename(from, to, ec);   // same filesystem: atomic
    }
}
