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

#include "skins.hpp"
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <cstring>
#include <fstream>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

const std::string API = "https://api.minecraftservices.com/minecraft/profile";

size_t collect(char* p, size_t s, size_t n, void* u) {
    auto* out = static_cast<std::string*>(u);
    if (out->size() + s * n > 1u << 20) return 0;
    out->append(p, s * n);
    return s * n;
}

// One authorised request. `jsonBody` or a skin file (multipart) may be attached. Redirects are not followed,
// so the token is never sent anywhere but the Minecraft services.
bool request(const char* method, const std::string& url, const std::string& token, const std::string& jsonBody,
             const fs::path* skin, const std::string& variant, std::string& body, std::string& err) {
    CURL* c = curl_easy_init();
    if (!c) { err = "could not start curl"; return false; }
    curl_slist* h = curl_slist_append(nullptr, ("Authorization: Bearer " + token).c_str());
    curl_mime* mime = nullptr;
    if (!jsonBody.empty()) {
        h = curl_slist_append(h, "Content-Type: application/json");
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, jsonBody.c_str());
    }
    if (skin) {
        mime = curl_mime_init(c);
        curl_mimepart* part = curl_mime_addpart(mime);
        curl_mime_name(part, "variant");
        curl_mime_data(part, variant.c_str(), CURL_ZERO_TERMINATED);
        part = curl_mime_addpart(mime);
        curl_mime_name(part, "file");
        curl_mime_filedata(part, skin->c_str());
        curl_mime_type(part, "image/png");
        curl_easy_setopt(c, CURLOPT_MIMEPOST, mime);
    }
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 60L);
    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_mime_free(mime);
    curl_slist_free_all(h);
    curl_easy_cleanup(c);
    if (rc != CURLE_OK) { err = std::string("request failed: ") + curl_easy_strerror(rc); return false; }
    if (code < 200 || code >= 300) {
        json j = json::parse(body, nullptr, false);
        std::string msg = j.is_object() && j.contains("errorMessage") && j["errorMessage"].is_string() ? j["errorMessage"].get<std::string>() : "";
        err = "Minecraft services answered HTTP " + std::to_string(code) + (msg.empty() ? "" : ": " + msg);
        if (code == 429) err += " (too many changes, wait a minute)";
        return false;
    }
    return true;
}

std::string str(const json& o, const char* key) { return o.contains(key) && o[key].is_string() ? o[key].get<std::string>() : ""; }

} // namespace

bool fetch_skin_profile(const std::string& token, SkinProfile& out, std::string& err) {
    std::string body;
    if (!request("GET", API, token, "", nullptr, "", body, err)) return false;
    json j = json::parse(body, nullptr, false);
    if (!j.is_object()) { err = "unexpected reply from Minecraft services"; return false; }
    out = SkinProfile{};
    out.name = str(j, "name");
    if (j.contains("skins") && j["skins"].is_array())
        for (auto& s : j["skins"])
            if (s.is_object() && str(s, "state") == "ACTIVE") {
                out.skinUrl = str(s, "url");
                out.variant = str(s, "variant") == "SLIM" ? "slim" : "classic";
            }
    if (j.contains("capes") && j["capes"].is_array())
        for (auto& c : j["capes"])
            if (c.is_object() && !str(c, "id").empty())
                out.capes.push_back({str(c, "id"), str(c, "alias").empty() ? str(c, "id") : str(c, "alias"), str(c, "state") == "ACTIVE", str(c, "url")});
    return true;
}

bool check_skin_file(const fs::path& png, std::string& err) {
    std::error_code ec;
    if (!fs::is_regular_file(png, ec)) { err = "no such file: " + png.string(); return false; }
    if (fs::file_size(png, ec) > 1u << 20) { err = "that file is far too large to be a skin"; return false; }
    unsigned char h[24] = {};
    std::ifstream f(png, std::ios::binary);
    f.read(reinterpret_cast<char*>(h), sizeof h);
    if (f.gcount() != sizeof h || std::memcmp(h, "\x89PNG\r\n\x1a\n", 8) != 0 || std::memcmp(h + 12, "IHDR", 4) != 0) { err = "a skin must be a PNG image"; return false; }
    auto be = [&](int i) { return (unsigned)h[i] << 24 | (unsigned)h[i + 1] << 16 | (unsigned)h[i + 2] << 8 | h[i + 3]; };
    unsigned w = be(16), ht = be(20);
    if (w != 64 || (ht != 64 && ht != 32)) { err = "a skin must be 64x64 or 64x32 pixels, this one is " + std::to_string(w) + "x" + std::to_string(ht); return false; }
    return true;
}

bool upload_skin(const std::string& token, const fs::path& png, const std::string& variant, std::string& err) {
    if (variant != "classic" && variant != "slim") { err = "the model must be classic or slim"; return false; }
    if (!check_skin_file(png, err)) return false;
    std::string body;
    return request("POST", API + "/skins", token, "", &png, variant, body, err);
}

bool reset_skin(const std::string& token, std::string& err) {
    std::string body;
    return request("DELETE", API + "/skins/active", token, "", nullptr, "", body, err);
}

bool set_cape(const std::string& token, const std::string& capeId, std::string& err) {
    std::string body;
    if (capeId.empty()) return request("DELETE", API + "/capes/active", token, "", nullptr, "", body, err);
    return request("PUT", API + "/capes/active", token, json{{"capeId", capeId}}.dump(), nullptr, "", body, err);
}
