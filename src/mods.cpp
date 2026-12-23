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

#include "mods.hpp"
#include "http.hpp"
#include "launch.hpp"
#include "proc.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>
#include <fstream>
#include <set>
#include <unistd.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

const char* API = "https://api.modrinth.com/v2";

// ---- SHA-1 (public-domain style implementation) -------------------------------------------------------
struct Sha1 {
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    unsigned char buf[64];
    size_t n = 0;
    uint64_t total = 0;
    static uint32_t rol(uint32_t v, int b) { return (v << b) | (v >> (32 - b)); }
    void block(const unsigned char* p) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    void add(const unsigned char* p, size_t len) {
        total += len;
        while (len) {
            size_t take = std::min(len, 64 - n);
            std::copy(p, p + take, buf + n);
            n += take; p += take; len -= take;
            if (n == 64) { block(buf); n = 0; }
        }
    }
    std::string finish() {
        uint64_t bits = total * 8;
        unsigned char pad = 0x80;
        add(&pad, 1);
        unsigned char z = 0;
        while (n != 56) add(&z, 1);
        unsigned char len[8];
        for (int i = 0; i < 8; ++i) len[i] = (unsigned char)(bits >> (56 - 8 * i));
        add(len, 8);
        char out[41];
        for (int i = 0; i < 5; ++i) snprintf(out + i * 8, 9, "%08x", h[i]);
        return out;
    }
};

std::string lower(std::string s) { for (auto& c : s) c = std::tolower(static_cast<unsigned char>(c)); return s; }

std::vector<std::string> loaders_of(const Instance& i) {
    if (i.loader == "fabric") return {"fabric"};
    if (i.loader == "quilt") return {"quilt", "fabric"};   // Quilt runs Fabric mods
    if (i.loader == "forge") return {"forge"};
    if (i.loader == "neoforge") return {"neoforge"};
    return {};
}

fs::path mods_dir(const Instance& i) { return game_folder(i) / "mods"; }
fs::path manifest_path(const Instance& i) { return mods_dir(i) / ".nyxstrel-launchpad-mods.json"; }

json load_manifest(const Instance& i) {
    std::ifstream f(manifest_path(i));
    json j = json::parse(f, nullptr, false);
    return j.is_object() && j.contains("mods") && j["mods"].is_array() ? j : json{{"mods", json::array()}};
}

void save_manifest(const Instance& i, const json& m) {
    std::error_code ec;
    fs::create_directories(mods_dir(i), ec);
    fs::path tmp = manifest_path(i);
    tmp += ".tmp";
    { std::ofstream f(tmp, std::ios::trunc); f << m.dump(2); }
    fs::rename(tmp, manifest_path(i), ec);
}

bool get_json(const std::string& url, json& out, std::string& err, const std::vector<std::string>& headers = {}) {
    std::string body;
    if (!http_get_string(url, body, err, headers)) { err = "Modrinth did not answer (offline, or no such mod or version)"; return false; }
    out = json::parse(body, nullptr, false);
    if (out.is_discarded()) { err = "unexpected reply from Modrinth"; return false; }
    return true;
}

std::string array_param(const std::vector<std::string>& v) {   // ["a","b"] percent-encoded for a query string
    json a = json::array();
    for (auto& s : v) a.push_back(s);
    return url_encode(a.dump());
}

const char* kind_ext(PackKind k) { return k == PackKind::ModPack ? ".mrpack" : (k == PackKind::Mod || k == PackKind::Plugin) ? ".jar" : ".zip"; }

// A file name from a server must be a plain .jar name: nothing that could climb out of the mods folder.
bool safe_jar_name(const std::string& n) {
    if (n.empty() || n.size() > 200 || n[0] == '.') return false;
    if (n.find_first_of("/\\") != std::string::npos) return false;
    return n.size() > 4 && n.compare(n.size() - 4, 4, ".jar") == 0;
}

struct Pick { std::string project_id, version_id, version_number, filename, url, sha1; json deps; };

bool safe_pack_name(const std::string& n, PackKind k) {
    std::string ext = kind_ext(k);
    if (n.empty() || n.size() > 200 || n[0] == '.' || n.find_first_of("/\\") != std::string::npos) return false;
    return n.size() > ext.size() && n.compare(n.size() - ext.size(), ext.size(), ext) == 0;
}

bool pick_from_version(const json& v, Pick& p, std::string& err, PackKind kind = PackKind::Mod) {
    if (!v.is_object() || !v.contains("files") || !v["files"].is_array() || v["files"].empty()) { err = "that version has no files"; return false; }
    const json* f = &v["files"][0];
    for (auto& x : v["files"]) if (x.value("primary", false)) { f = &x; break; }
    p.project_id = v.value("project_id", "");
    p.version_id = v.value("id", "");
    p.version_number = v.value("version_number", "");
    p.filename = f->value("filename", "");
    p.url = f->value("url", "");
    p.sha1 = f->contains("hashes") && (*f)["hashes"].is_object() ? (*f)["hashes"].value("sha1", "") : "";
    p.deps = v.contains("dependencies") ? v["dependencies"] : json::array();
    if (!safe_pack_name(p.filename, kind)) { err = "unsafe or unexpected file name from Modrinth: " + p.filename; return false; }
    if (p.url.rfind("https://cdn.modrinth.com/", 0) != 0) { err = "download is not on cdn.modrinth.com: " + p.url; return false; }
    if (p.sha1.size() != 40) { err = "Modrinth gave no SHA-1 for " + p.filename; return false; }
    return true;
}


// ---- CurseForge ----------------------------------------------------------------------------------------
const char* CF_API = "https://api.curseforge.com/v1";

int cf_loader(const Instance& i) { return i.loader == "forge" ? 1 : i.loader == "fabric" ? 4 : i.loader == "quilt" ? 5 : i.loader == "neoforge" ? 6 : 0; }

bool cf_get(const std::string& path, json& out, std::string& err) {
    std::string key = curseforge_key();
    if (key.empty()) { err = "CurseForge needs your API key: paste it in the Mods window, or run: mods curseforge-key <key>"; return false; }
    if (!get_json(std::string(CF_API) + path, out, err, {"x-api-key: " + key, "Accept: application/json"})) {
        err = "CurseForge did not answer (wrong API key, offline, or no such mod)";
        return false;
    }
    if (!out.is_object() || !out.contains("data")) { err = "unexpected reply from CurseForge"; return false; }
    return true;
}

bool cf_title(const std::string& modId, std::string& title, std::string& slug) {
    json j; std::string e;
    if (!cf_get("/mods/" + url_encode(modId), j, e) || !j["data"].is_object()) return false;
    title = j["data"].value("name", modId);
    slug = j["data"].value("slug", modId);
    return true;
}

// Newest compatible file of a CurseForge mod (a release if there is one). Some authors forbid downloads outside
// the CurseForge site; those files have no download URL and cannot be installed from here.
bool cf_latest(const Instance& inst, const std::string& modId, Pick& out, std::string& err) {
    if (modId.empty() || modId.find_first_not_of("0123456789") != std::string::npos) { err = "CurseForge mods are given by their numeric id: " + modId; return false; }
    json r;
    if (!cf_get("/mods/" + modId + "/files?gameVersion=" + url_encode(inst.minecraft) + "&modLoaderType=" + std::to_string(cf_loader(inst)) + "&pageSize=50", r, err)) return false;
    if (!r["data"].is_array() || r["data"].empty()) { err = "CurseForge mod " + modId + " has no file for " + inst.minecraft + " on " + inst.loader; return false; }
    const json* best = nullptr;
    auto newer = [](const json& a, const json& b) { return a.value("fileDate", "") > b.value("fileDate", ""); };
    for (auto& f : r["data"]) if (f.is_object() && f.value("releaseType", 0) == 1 && (!best || newer(f, *best))) best = &f;
    if (!best) for (auto& f : r["data"]) if (f.is_object() && (!best || newer(f, *best))) best = &f;
    if (!best) { err = "unexpected file list from CurseForge"; return false; }
    out.project_id = "cf:" + modId;
    out.version_id = std::to_string(best->value("id", 0LL));
    out.version_number = best->value("displayName", best->value("fileName", ""));
    out.filename = best->value("fileName", "");
    out.url = best->contains("downloadUrl") && (*best)["downloadUrl"].is_string() ? (*best)["downloadUrl"].get<std::string>() : "";
    out.sha1.clear();
    if (best->contains("hashes") && (*best)["hashes"].is_array())
        for (auto& h : (*best)["hashes"]) if (h.is_object() && h.value("algo", 0) == 1) out.sha1 = h.value("value", "");
    out.deps = json::array();
    if (best->contains("dependencies") && (*best)["dependencies"].is_array())
        for (auto& d : (*best)["dependencies"]) {
            if (!d.is_object()) continue;
            int rel = d.value("relationType", 0);   // 2 optional, 3 required, 5 incompatible
            std::string type = rel == 3 ? "required" : rel == 2 ? "optional" : rel == 5 ? "incompatible" : "";
            if (!type.empty()) out.deps.push_back({{"project_id", std::to_string(d.value("modId", 0LL))}, {"dependency_type", type}});
        }
    if (!safe_jar_name(out.filename)) { err = "unsafe file name from CurseForge: " + out.filename; return false; }
    if (out.url.empty()) { err = out.filename + " cannot be downloaded here: its author only allows downloads from the CurseForge website"; return false; }
    if (out.url.rfind("https://edge.forgecdn.net/", 0) != 0 && out.url.rfind("https://mediafilez.forgecdn.net/", 0) != 0) { err = "download is not on forgecdn.net: " + out.url; return false; }
    if (out.sha1.size() != 40) { err = "CurseForge gave no SHA-1 for " + out.filename; return false; }
    return true;
}

// Newest compatible release of a project, falling back to beta/alpha if there is no release.
bool latest_for(const Instance& inst, const std::string& project, Pick& out, std::string& title, std::string& err, PackKind kind = PackKind::Mod) {
    json list;
    std::string url = std::string(API) + "/project/" + url_encode(project) + "/version";
    if (kind == PackKind::Mod) url += "?loaders=" + array_param(loaders_of(inst)) + "&game_versions=" + array_param({inst.minecraft});
    else if (kind == PackKind::DataPack) url += "?loaders=" + array_param({"datapack"}) + "&game_versions=" + array_param({inst.minecraft});
    else if (kind != PackKind::ModPack) url += "?game_versions=" + array_param({inst.minecraft});   // packs, shaders, plugins: the game version decides
    // a modpack brings its own Minecraft version, so its newest version is taken as is
    if (!get_json(url, list, err)) return false;
    if (!list.is_array() || list.empty()) { err = project + (kind == PackKind::ModPack ? " has no versions" : " has no version for " + inst.minecraft + (kind == PackKind::Mod ? " on " + inst.loader : "")); return false; }
    const json* best = &list[0];
    for (auto& v : list) if (v.value("version_type", "") == "release") { best = &v; break; }   // the API lists newest first
    title = project;
    return pick_from_version(*best, out, err, kind);
}

bool download_checked(const fs::path& dir, const Pick& p, std::string& err) {
    if (p.filename.empty() || p.filename[0] == '.' ||
        p.filename.find('/') != std::string::npos ||
        p.filename.find('\\') != std::string::npos ||
        p.filename.find("..") != std::string::npos ||
        fs::path(p.filename).filename().string() != p.filename) {
        err = "refusing unsafe filename from remote API: " + p.filename;
        return false;
    }
    fs::path dest = dir / p.filename;
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (fs::exists(dest, ec) && sha1_file(dest) == p.sha1) return true;   // already there
    fs::remove(dest, ec);
    if (!download_all({{p.url, dest, 0}}, 1, err)) return false;
    if (sha1_file(dest) != p.sha1) { fs::remove(dest, ec); err = "the download of " + p.filename + " did not match Modrinth's SHA-1"; return false; }
    return true;
}

void record(json& m, const std::string& file, const std::string& title, const std::string& slug, const Pick& p, bool dep,
            ModSource src = ModSource::Modrinth) {
    auto& a = m["mods"];
    a.erase(std::remove_if(a.begin(), a.end(), [&](const json& e) { return e.value("project_id", "") == p.project_id; }), a.end());
    a.push_back({{"file", file}, {"title", title}, {"slug", slug}, {"project_id", p.project_id}, {"version_id", p.version_id},
                 {"version_number", p.version_number}, {"dependency", dep}, {"source", src == ModSource::CurseForge ? "curseforge" : "modrinth"}});
}

bool project_title(const std::string& id, std::string& title, std::string& slug) {
    json j; std::string e;
    if (!get_json(std::string(API) + "/project/" + url_encode(id), j, e) || !j.is_object()) return false;
    title = j.value("title", id);
    slug = j.value("slug", id);
    return true;
}

bool install_one(const Instance& inst, ModSource src, const std::string& project, bool dep, json& manifest, std::set<std::string>& done,
                 std::vector<std::string>& log, std::string& err, int depth) {
    if (depth > 8) { err = "dependency chain too deep at " + project; return false; }
    const bool cf = src == ModSource::CurseForge;
    Pick p;
    std::string title, slug;
    if (!(cf ? cf_latest(inst, project, p, err) : latest_for(inst, project, p, title, err))) return false;
    if (done.count(p.project_id)) return true;
    done.insert(p.project_id);
    for (auto& e : manifest["mods"])
        if (e.value("project_id", "") == p.project_id && e.value("version_id", "") == p.version_id) { log.push_back("already installed: " + e.value("title", project)); return true; }
    if (!(cf ? cf_title(project, title, slug) : project_title(p.project_id, title, slug))) { title = project; slug = project; }
    // Required dependencies first, so a failure leaves nothing half installed.
    for (auto& d : p.deps) {
        std::string type = d.value("dependency_type", "");
        std::string dp = d.contains("project_id") && d["project_id"].is_string() ? d["project_id"].get<std::string>() : "";
        if (type == "incompatible" && !dp.empty()) log.push_back("warning: " + title + " is incompatible with project " + dp + " (not checked against your other mods)");
        if (type == "optional" && !dp.empty()) log.push_back("optional dependency of " + title + ": project " + dp);
        if (type != "required" || dp.empty()) continue;
        std::string dkey = cf ? "cf:" + dp : dp;
        bool have = false;
        for (auto& e : manifest["mods"]) if (e.value("project_id", "") == dkey) have = true;
        if (have || done.count(dkey)) continue;
        if (!install_one(inst, src, dp, true, manifest, done, log, err, depth + 1)) { err = "dependency " + dp + " of " + title + ": " + err; return false; }
    }
    if (!download_checked(mods_dir(inst), p, err)) return false;
    record(manifest, p.filename, title, slug, p, dep, src);
    log.push_back(std::string(dep ? "installed dependency " : "installed ") + title + " " + p.version_number + " (" + p.filename + ")");
    return true;
}

} // namespace

std::string sha1_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return "";
    Sha1 s;
    char buf[65536];
    while (f.read(buf, sizeof buf) || f.gcount() > 0) s.add(reinterpret_cast<unsigned char*>(buf), static_cast<size_t>(f.gcount()));
    return s.finish();
}

bool mods_supported(const Instance& inst, std::string& why) {
    if (loaders_of(inst).empty()) { why = "this instance has no mod loader; create one with Fabric, Quilt, Forge or NeoForge"; return false; }
    return true;
}

bool mods_search(const Instance& inst, ModSource src, const std::string& query, int limit, std::vector<ModHit>& out, std::string& err, PackKind kind) {
    if (kind == PackKind::Mod && !mods_supported(inst, err)) return false;
    if (kind != PackKind::Mod && src == ModSource::CurseForge) { err = std::string("CurseForge is only searched for mods here; ") + pack_kind_label(kind) + " come from Modrinth"; return false; }
    if (src == ModSource::CurseForge) {   // gameId 432 = Minecraft, classId 6 = mods, sortField 2 = popularity
        json r;
        std::string path = "/mods/search?gameId=432&classId=6&sortField=2&sortOrder=desc&pageSize=" + std::to_string(std::max(1, std::min(limit, 50))) +
                           "&gameVersion=" + url_encode(inst.minecraft) + "&modLoaderType=" + std::to_string(cf_loader(inst)) + "&searchFilter=" + url_encode(query);
        if (!cf_get(path, r, err)) return false;
        if (!r["data"].is_array()) { err = "unexpected search reply from CurseForge"; return false; }
        for (auto& h : r["data"]) {
            if (!h.is_object()) continue;
            ModHit m;
            m.id = std::to_string(h.value("id", 0LL));
            m.slug = m.id;   // CurseForge installs are addressed by numeric id
            m.title = h.value("name", "");
            m.description = h.value("summary", "");
            m.downloads = static_cast<long long>(h.value("downloadCount", 0.0));
            m.source = ModSource::CurseForge;
            if (h.contains("authors") && h["authors"].is_array() && !h["authors"].empty() && h["authors"][0].is_object()) m.author = h["authors"][0].value("name", "");
            if (m.id != "0") out.push_back(m);
        }
        return true;
    }
    const char* type = kind == PackKind::ResourcePack ? "resourcepack" : kind == PackKind::ShaderPack ? "shader" : kind == PackKind::ModPack ? "modpack" : "mod";
    json facets = json::array({json::array({std::string("project_type:") + type})});
    if (kind != PackKind::ModPack) facets.push_back(json::array({"versions:" + inst.minecraft}));
    json cats = json::array();
    if (kind == PackKind::Mod) for (auto& l : loaders_of(inst)) cats.push_back("categories:" + l);
    else if (kind == PackKind::DataPack) cats.push_back("categories:datapack");
    else if (kind == PackKind::Plugin) for (const char* l : {"paper", "spigot", "bukkit", "purpur", "folia"}) cats.push_back(std::string("categories:") + l);
    if (!cats.empty()) facets.push_back(cats);   // inside one group the entries are alternatives
    std::string url = std::string(API) + "/search?query=" + url_encode(query) + "&limit=" + std::to_string(std::max(1, std::min(limit, 50))) +
                      "&facets=" + url_encode(facets.dump());
    json r;
    if (!get_json(url, r, err)) return false;
    if (!r.is_object() || !r.contains("hits") || !r["hits"].is_array()) { err = "unexpected search reply from Modrinth"; return false; }
    for (auto& h : r["hits"]) {
        if (!h.is_object()) continue;
        ModHit m;
        m.id = h.value("project_id", "");
        m.slug = h.value("slug", "");
        m.title = h.value("title", "");
        m.author = h.value("author", "");
        m.description = h.value("description", "");
        m.downloads = h.value("downloads", 0LL);
        if (!m.id.empty()) out.push_back(m);
    }
    return true;
}

bool mods_install(const Instance& inst, ModSource src, const std::string& project, std::vector<std::string>& log, std::string& err) {
    if (!mods_supported(inst, err)) return false;
    json manifest = load_manifest(inst);
    std::set<std::string> done;
    bool ok = install_one(inst, src, project, false, manifest, done, log, err, 0);
    save_manifest(inst, manifest);   // dependencies that did install stay recorded even if a later one failed
    return ok;
}

std::vector<ModEntry> mods_list(const Instance& inst) {
    std::vector<ModEntry> out;
    json m = load_manifest(inst);
    std::set<std::string> seen;
    std::error_code ec;
    for (fs::directory_iterator it(mods_dir(inst), ec), end; !ec && it != end; it.increment(ec)) {
        std::string n = it->path().filename().string();
        bool disabled = n.size() > 13 && n.compare(n.size() - 13, 13, ".jar.disabled") == 0;
        bool jar = n.size() > 4 && n.compare(n.size() - 4, 4, ".jar") == 0;
        if (!jar && !disabled) continue;
        ModEntry e;
        e.file = disabled ? n.substr(0, n.size() - 9) : n;
        e.enabled = !disabled;
        e.title = e.file;
        for (auto& x : m["mods"])
            if (x.value("file", "") == e.file) {
                e.title = x.value("title", e.file); e.slug = x.value("slug", ""); e.project_id = x.value("project_id", "");
                e.version_id = x.value("version_id", ""); e.version_number = x.value("version_number", "");
                e.dependency = x.value("dependency", false); e.managed = true;
                e.source = x.value("source", "modrinth") == "curseforge" ? ModSource::CurseForge : ModSource::Modrinth;
            }
        if (seen.insert(e.file).second) out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const ModEntry& a, const ModEntry& b) { return lower(a.title) < lower(b.title); });
    return out;
}

bool mods_set_enabled(const Instance& inst, const std::string& file, bool enabled, std::string& err) {
    if (!safe_jar_name(file)) { err = "not a mod file name: " + file; return false; }
    fs::path on = mods_dir(inst) / file, off = on;
    off += ".disabled";
    std::error_code ec;
    if (enabled) { if (!fs::exists(off, ec)) { err = file + " is not disabled"; return false; } fs::rename(off, on, ec); }
    else { if (!fs::exists(on, ec)) { err = file + " is not enabled"; return false; } fs::rename(on, off, ec); }
    if (ec) { err = ec.message(); return false; }
    return true;
}

bool mods_remove(const Instance& inst, const std::string& file, std::string& err) {
    if (!safe_jar_name(file)) { err = "not a mod file name: " + file; return false; }
    fs::path p = mods_dir(inst) / file, off = p;
    off += ".disabled";
    std::error_code ec;
    bool gone = fs::remove(p, ec) || fs::remove(off, ec);
    if (!gone) { err = file + " is not in the mods folder"; return false; }
    json m = load_manifest(inst);
    auto& a = m["mods"];
    a.erase(std::remove_if(a.begin(), a.end(), [&](const json& e) { return e.value("file", "") == file; }), a.end());
    save_manifest(inst, m);
    return true;
}

bool mods_update(const Instance& inst, std::vector<std::string>& log, std::string& err) {
    if (!mods_supported(inst, err)) return false;
    json manifest = load_manifest(inst);
    std::set<std::string> cfFiles;   // installed from CurseForge: updated from there, not by Modrinth's hash lookup
    for (auto& e : manifest["mods"]) if (e.value("source", "modrinth") == "curseforge") cfFiles.insert(e.value("file", ""));
    std::map<std::string, std::string> hashToFile;   // sha1 -> file name (without .disabled)
    for (auto& e : mods_list(inst)) {
        if (cfFiles.count(e.file)) continue;
        fs::path p = mods_dir(inst) / e.file;
        if (!e.enabled) p += ".disabled";
        std::string h = sha1_file(p);
        if (!h.empty()) hashToFile[h] = e.file;
    }
    json r = json::object();
    if (!hashToFile.empty()) {
        json req = {{"hashes", json::array()}, {"algorithm", "sha1"}, {"loaders", loaders_of(inst)}, {"game_versions", json::array({inst.minecraft})}};
        for (auto& [h, f] : hashToFile) req["hashes"].push_back(h);
        std::string body;
        if (!http_post_json(std::string(API) + "/version_files/update", req.dump(), body, err)) return false;
        r = json::parse(body, nullptr, false);
        if (!r.is_object()) { err = "unexpected update reply from Modrinth"; return false; }
    }

    int updated = 0, current = 0, unknown = 0;
    for (auto& [h, file] : hashToFile) {
        if (!r.contains(h) || !r[h].is_object()) { ++unknown; continue; }
        Pick p;
        std::string perr;
        if (!pick_from_version(r[h], p, perr)) { log.push_back("skipped " + file + ": " + perr); continue; }
        std::string title, slug;
        if (!project_title(p.project_id, title, slug)) { title = file; slug = ""; }
        if (p.sha1 == h) {   // already the newest: adopt it into the manifest if it was unmanaged
            ++current;
            bool known = false;
            for (auto& e : manifest["mods"]) if (e.value("file", "") == file) known = true;
            if (!known) record(manifest, file, title, slug, p, false);
            continue;
        }
        if (!download_checked(mods_dir(inst), p, perr)) { log.push_back("could not update " + file + ": " + perr); continue; }
        if (p.filename != file) {   // the new release has another file name: retire the old file in the same state
            fs::path old = mods_dir(inst) / file, oldOff = old;
            oldOff += ".disabled";
            std::error_code ec;
            bool wasDisabled = fs::exists(oldOff, ec);
            fs::remove(old, ec); fs::remove(oldOff, ec);
            if (wasDisabled) { fs::path nw = mods_dir(inst) / p.filename, nwOff = nw; nwOff += ".disabled"; fs::rename(nw, nwOff, ec); }
        }
        record(manifest, p.filename, title, slug, p, false);
        log.push_back("updated " + title + " -> " + p.version_number);
        ++updated;
    }
    if (!cfFiles.empty() && !curseforge_key().empty()) {
        json snapshot = manifest["mods"];
        for (auto& e : snapshot) {
            if (e.value("source", "modrinth") != "curseforge") continue;
            std::string file = e.value("file", ""), pid = e.value("project_id", "");
            Pick p;
            std::string perr;
            if (pid.rfind("cf:", 0) != 0 || !cf_latest(inst, pid.substr(3), p, perr)) { log.push_back("could not check " + file + ": " + perr); continue; }
            if (p.version_id == e.value("version_id", "")) { ++current; continue; }
            if (!download_checked(mods_dir(inst), p, perr)) { log.push_back("could not update " + file + ": " + perr); continue; }
            if (p.filename != file) { std::error_code ec; fs::remove(mods_dir(inst) / file, ec); fs::remove(mods_dir(inst) / (file + ".disabled"), ec); }
            record(manifest, p.filename, e.value("title", file), e.value("slug", ""), p, e.value("dependency", false), ModSource::CurseForge);
            log.push_back("updated " + e.value("title", file) + " -> " + p.version_number);
            ++updated;
        }
    } else if (!cfFiles.empty()) log.push_back("CurseForge mods were not checked: no API key set");
    save_manifest(inst, manifest);
    log.push_back(std::to_string(updated) + " updated, " + std::to_string(current) + " up to date, " + std::to_string(unknown) + " not on Modrinth");
    return true;
}

ModSource mod_source_from(const std::string& name) { return lower(name) == "curseforge" ? ModSource::CurseForge : ModSource::Modrinth; }

static fs::path curseforge_key_path() { return minecraft_dir() / APP_DIR / "curseforge.key"; }

std::string curseforge_key() {
    if (const char* e = getenv("CURSEFORGE_API_KEY")) if (*e) return e;
    std::ifstream f(curseforge_key_path());
    std::string k;
    std::getline(f, k);
    return k;
}

bool set_curseforge_key(const std::string& key, std::string& err) {
    if (key.empty() || key.size() > 200 || key.find_first_of(" \t\r\n") != std::string::npos) { err = "that does not look like an API key (one line, no spaces)"; return false; }
    std::error_code ec;
    fs::create_directories(curseforge_key_path().parent_path(), ec);
    fs::path tmp = curseforge_key_path();
    tmp += ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);   // readable by you only, from the start
    if (fd < 0) { err = "could not write the key file"; return false; }
    fchmod(fd, 0600);
    std::string out = key + "\n";
    bool ok = write(fd, out.data(), out.size()) == static_cast<ssize_t>(out.size());
    close(fd);
    if (!ok) { unlink(tmp.c_str()); err = "could not write the key file"; return false; }
    fs::rename(tmp, curseforge_key_path(), ec);
    if (ec) { err = ec.message(); return false; }
    return true;
}

bool mods_search_all(const Instance& inst, const std::string& query, int limit, std::vector<ModHit>& out, std::vector<std::string>& notes, std::string& err) {
    std::vector<ModHit> mr, cf;
    std::string merr, cerr;
    bool mrOk = mods_search(inst, ModSource::Modrinth, query, limit, mr, merr);
    if (!mrOk) notes.push_back("Modrinth: " + merr);
    bool cfOk = false;
    if (curseforge_key().empty()) notes.push_back("CurseForge skipped: no API key set");
    else {
        cfOk = mods_search(inst, ModSource::CurseForge, query, limit, cf, cerr);
        if (!cfOk) notes.push_back("CurseForge: " + cerr);
    }
    if (!mrOk && !cfOk) { err = merr; return false; }
    auto norm = [](std::string t) {   // "Sodium" == "sodium " == "Sodium!"
        std::string o;
        for (char c : t) if (std::isalnum(static_cast<unsigned char>(c))) o += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return o;
    };
    std::set<std::string> onModrinth;
    for (auto& h : mr) { onModrinth.insert(norm(h.title)); out.push_back(h); }
    int hidden = 0;
    for (auto& h : cf) {
        if (onModrinth.count(norm(h.title))) { ++hidden; continue; }
        out.push_back(h);
    }
    if (hidden) notes.push_back(std::to_string(hidden) + " CurseForge result" + (hidden == 1 ? "" : "s") + " hidden: the same name is on Modrinth");
    return true;
}

PackKind pack_kind_from(const std::string& name) {
    std::string n = lower(name);
    if (n == "datapack" || n == "datapacks") return PackKind::DataPack;
    if (n == "resourcepack" || n == "resourcepacks") return PackKind::ResourcePack;
    if (n == "shader" || n == "shaders" || n == "shaderpack") return PackKind::ShaderPack;
    if (n == "plugin" || n == "plugins") return PackKind::Plugin;
    if (n == "modpack" || n == "modpacks") return PackKind::ModPack;
    return PackKind::Mod;
}

const char* pack_kind_label(PackKind k) {
    switch (k) {
        case PackKind::DataPack: return "datapacks";
        case PackKind::ResourcePack: return "resource packs";
        case PackKind::ShaderPack: return "shaders";
        case PackKind::Plugin: return "plugins";
        case PackKind::ModPack: return "modpacks";
        default: return "mods";
    }
}

std::vector<std::string> list_worlds(const Instance& inst) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(game_folder(inst) / "saves", ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory(ec) && fs::exists(it->path() / "level.dat", ec)) out.push_back(it->path().filename().string());
    std::sort(out.begin(), out.end());
    return out;
}

bool pack_install(const Instance& inst, const std::string& project, PackKind kind, const std::string& world,
                  std::vector<std::string>& log, std::string& err) {
    if (kind == PackKind::Mod || kind == PackKind::ModPack) { err = "use the mod or modpack installer for that"; return false; }
    fs::path dir = game_folder(inst);
    if (kind == PackKind::DataPack) {
        auto worlds = list_worlds(inst);
        if (std::find(worlds.begin(), worlds.end(), world) == worlds.end()) { err = world.empty() ? "pick the world to install the datapack into" : "no such world: " + world; return false; }
        dir = dir / "saves" / world / "datapacks";
    } else dir /= kind == PackKind::ResourcePack ? "resourcepacks" : kind == PackKind::ShaderPack ? "shaderpacks" : "plugins";
    Pick p;
    std::string title;
    if (!latest_for(inst, project, p, title, err, kind)) return false;
    if (!download_checked(dir, p, err)) return false;
    log.push_back("installed " + p.filename + " (" + p.version_number + ") into " + dir.string());
    return true;
}

bool modpack_install(const std::string& project, const std::string& wantedName, std::string& createdName,
                     std::vector<std::string>& log, std::string& err) {
    Instance none;
    Pick p;
    std::string title;
    if (!latest_for(none, project, p, title, err, PackKind::ModPack)) return false;
    fs::path cache = minecraft_dir() / APP_DIR / "cache" / "modpacks";
    if (!download_checked(cache, p, err)) return false;
    fs::path pack = cache / p.filename;
    std::string idxText;
    if (spawn({"unzip", "-p", fs::absolute(pack).string(), "modrinth.index.json"}, &idxText) != 0) { err = "that is not a Modrinth modpack (no modrinth.index.json); is unzip installed?"; return false; }
    json idx = json::parse(idxText, nullptr, false);
    if (!idx.is_object() || idx.value("formatVersion", 0) != 1 || idx.value("game", "") != "minecraft" || !idx.contains("dependencies") || !idx["dependencies"].is_object()) { err = "unsupported modpack format"; return false; }

    json deps = idx["dependencies"];
    std::string mc = deps.value("minecraft", ""), loader = "vanilla", loaderVersion;
    for (auto [key, name] : std::vector<std::pair<const char*, const char*>>{{"fabric-loader", "fabric"}, {"quilt-loader", "quilt"}, {"forge", "forge"}, {"neoforge", "neoforge"}})
        if (deps.contains(key) && deps[key].is_string()) { loader = name; loaderVersion = deps[key].get<std::string>(); }
    if (mc.empty()) { err = "the modpack does not say which Minecraft version it needs"; return false; }

    // Validate every file entry before anything is created: a bad path or host rejects the whole pack.
    struct F { fs::path rel; std::string url, sha1; long long size = 0; };
    std::vector<F> files;
    static const char* hosts[] = {"https://cdn.modrinth.com/", "https://github.com/", "https://raw.githubusercontent.com/", "https://gitlab.com/"};
    for (auto& f : idx.value("files", json::array())) {
        if (!f.is_object()) continue;
        if (f.contains("env") && f["env"].is_object() && f["env"].value("client", "") == "unsupported") continue;   // server-only file
        F x;
        x.rel = fs::path(f.value("path", "")).lexically_normal();
        if (x.rel.empty() || x.rel.is_absolute() || x.rel.native().find("..") != std::string::npos || x.rel.filename().empty()) { err = "the modpack lists an unsafe path: " + f.value("path", ""); return false; }
        x.sha1 = f.contains("hashes") && f["hashes"].is_object() ? f["hashes"].value("sha1", "") : "";
        if (x.sha1.size() != 40) { err = "the modpack gives no SHA-1 for " + x.rel.string(); return false; }
        x.size = f.value("fileSize", 0LL);
        if (f.contains("downloads") && f["downloads"].is_array())
            for (auto& u : f["downloads"]) if (u.is_string()) for (auto* h : hosts) if (u.get<std::string>().rfind(h, 0) == 0) { x.url = u.get<std::string>(); break; }
        if (x.url.empty()) { err = "no download from an allowed host for " + x.rel.string(); return false; }
        files.push_back(x);
    }

    std::string base = wantedName.empty() ? idx.value("name", title) : wantedName, name;
    for (char c : base) name += (std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' || c == '_' || c == '.') ? c : '_';
    if (name.empty() || name[0] == '.') name = "modpack";
    std::string unique = name;
    auto taken = [](const std::string& n) { Instance t; return load_instance(n, t); };
    for (int n = 2; taken(unique); ++n) unique = name + " " + std::to_string(n);
    log.push_back("creating instance \"" + unique + "\" for Minecraft " + mc + (loader == "vanilla" ? "" : " with " + loader + " " + loaderVersion));
    if (!create_instance(unique, mc, loader, err, "", loaderVersion)) return false;
    Instance inst;
    load_instance(unique, inst);
    fs::path game = game_folder(inst);

    std::vector<DlJob> jobs;
    for (auto& f : files) jobs.push_back({f.url, game / f.rel, f.size});
    log.push_back("downloading " + std::to_string(jobs.size()) + " files");
    if (!download_all(jobs, 8, err)) return false;
    for (auto& f : files)
        if (sha1_file(game / f.rel) != f.sha1) { std::error_code ec; fs::remove(game / f.rel, ec); err = f.rel.string() + " did not match the modpack's SHA-1"; return false; }

    // overrides/ and client-overrides/ are plain files to copy over the game folder (unzip refuses paths that climb out)
    fs::path tmp = cache / ("extract-" + std::to_string(getpid()));
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    spawn({"unzip", "-o", "-q", fs::absolute(pack).string(), "overrides/*", "client-overrides/*", "-d", tmp.string()});   // exit 11: a folder is absent, fine
    int copied = 0;
    for (const char* top : {"overrides", "client-overrides"}) {
        fs::path root = tmp / top;
        if (!fs::is_directory(root, ec)) continue;
        for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_symlink(ec) || !it->is_regular_file(ec)) continue;
            fs::path rel = fs::relative(it->path(), root, ec).lexically_normal();
            if (rel.empty() || rel.is_absolute() || rel.native().find("..") != std::string::npos) continue;
            fs::create_directories((game / rel).parent_path(), ec);
            fs::copy_file(it->path(), game / rel, fs::copy_options::overwrite_existing, ec);
            if (!ec) ++copied;
        }
    }
    fs::remove_all(tmp, ec);
    log.push_back("copied " + std::to_string(copied) + " override files");
    createdName = unique;
    log.push_back("done: instance \"" + unique + "\" is ready");
    return true;
}
