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

#include "auth.hpp"
#include "launch.hpp"
#include <curl/curl.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

// Sign-in uses this project's own Azure app registration (public client, device-code flow, "Personal accounts only").
// An Application (client) ID is public, like the one inside any desktop app, and is NOT a secret: it is safe to commit.
// Never put a client secret, tenant ID or token here; a public client has no secret.
// Mojang must approve the ID before the Minecraft step accepts it (https://aka.ms/AppRegInfo).
const char* RELEASE_CLIENT_ID = "4a5ea53e-fdd9-418e-9fd0-f538fa9f21d5";   // Nyxstrel LaunchPad

// Order: $NYXSTREL_LAUNCHPAD_CLIENT_ID, then <.minecraft>/nyxstrel-launchpad/client_id (one line), then RELEASE_CLIENT_ID.
std::string client_id() {
    if (const char* e = getenv("NYXSTREL_LAUNCHPAD_CLIENT_ID")) if (*e) return e;
    std::ifstream f(minecraft_dir() / APP_DIR / "client_id");
    std::string id;
    if (f && std::getline(f, id) && !id.empty()) return id;
    return RELEASE_CLIENT_ID;
}

const char* DEVICE_URL = "https://login.microsoftonline.com/consumers/oauth2/v2.0/devicecode";
const char* TOKEN_URL  = "https://login.microsoftonline.com/consumers/oauth2/v2.0/token";
const char* SCOPE      = "XboxLive.signin offline_access";
const char* NO_ID_HELP = "no Azure client ID is set: put yours in RELEASE_CLIENT_ID (src/auth.cpp), in $NYXSTREL_LAUNCHPAD_CLIENT_ID, or in <.minecraft>/nyxstrel-launchpad/client_id";

struct Resp { long code = 0; std::string body; };

size_t sink(char* p, size_t s, size_t n, void* u) {
    static_cast<std::string*>(u)->append(p, s * n);
    return s * n;
}

std::string esc(const std::string& s) {
    char* e = curl_easy_escape(nullptr, s.c_str(), 0);
    std::string out = e ? e : "";
    curl_free(e);
    return out;
}

std::string form(std::initializer_list<std::pair<const char*, std::string>> kv) {
    std::string out;
    for (auto& p : kv) {
        if (!out.empty()) out += '&';
        out += std::string(p.first) + "=" + esc(p.second);
    }
    return out;
}

Resp http(const std::string& url, const std::string* body, const std::string& ctype,
          const std::string& bearer = "") {
    Resp r;
    CURL* c = curl_easy_init();
    if (!c) { r.code = 0; return r; }
    curl_slist* h = nullptr;
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, sink);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &r.body);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    h = curl_slist_append(h, "Accept: application/json");
    if (body) {
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body->c_str());
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, static_cast<long>(body->size()));
        h = curl_slist_append(h, ("Content-Type: " + ctype).c_str());
    }
    if (!bearer.empty()) h = curl_slist_append(h, ("Authorization: Bearer " + bearer).c_str());
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    if (curl_easy_perform(c) != CURLE_OK) r.code = 0;
    else curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &r.code);
    curl_slist_free_all(h);
    curl_easy_cleanup(c);
    return r;
}

Resp post_form(const std::string& url, const std::string& f) {
    return http(url, &f, "application/x-www-form-urlencoded");
}
Resp post_json(const std::string& url, const json& j) {
    std::string b = j.dump();
    return http(url, &b, "application/json");
}
json parse(const Resp& r) { return json::parse(r.body, nullptr, false); }

fs::path account_file() {
    const char* x = std::getenv("XDG_CONFIG_HOME");
    const char* h = std::getenv("HOME");
    fs::path base = x && *x ? fs::path(x) : fs::path(h ? h : ".") / ".config";
    return base / APP_DIR / "account.json";
}

void save_refresh(const std::string& token) {
    auto p = account_file();
    fs::create_directories(p.parent_path());
    fs::permissions(p.parent_path(), fs::perms::owner_all, fs::perm_options::replace);
    // Written to a temp file created 0600 and renamed over the old one, so a crash never leaves half a token.
    fs::path tmp = p;
    tmp += ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return;
    fchmod(fd, 0600);
    std::string out = json{{"refresh_token", token}}.dump();
    size_t done = 0;
    while (done < out.size()) {
        ssize_t w = write(fd, out.data() + done, out.size() - done);
        if (w <= 0) { close(fd); unlink(tmp.c_str()); return; }
        done += static_cast<size_t>(w);
    }
    fsync(fd);
    close(fd);
    std::error_code ec;
    fs::rename(tmp, p, ec);
    if (ec) unlink(tmp.c_str());
}

std::string load_refresh() {
    std::ifstream f(account_file());
    if (!f) return "";
    json j = json::parse(f, nullptr, false);
    return j.is_object() ? j.value("refresh_token", "") : "";
}

// MS access token -> XBL -> XSTS -> Minecraft token -> profile
std::optional<Session> minecraft_session(const std::string& msToken, std::string& err) {
    auto xbl = parse(post_json("https://user.auth.xboxlive.com/user/authenticate", {
        {"Properties", {{"AuthMethod", "RPS"}, {"SiteName", "user.auth.xboxlive.com"},
                        {"RpsTicket", "d=" + msToken}}},
        {"RelyingParty", "http://auth.xboxlive.com"}, {"TokenType", "JWT"}}));
    if (!xbl.is_object() || !xbl.contains("Token")) { err = "Xbox Live authentication failed"; return std::nullopt; }
    std::string xblToken = xbl["Token"];
    std::string uhs = xbl["DisplayClaims"]["xui"][0]["uhs"];

    Resp xr = post_json("https://xsts.auth.xboxlive.com/xsts/authorize", {
        {"Properties", {{"SandboxId", "RETAIL"}, {"UserTokens", json::array({xblToken})}}},
        {"RelyingParty", "rp://api.minecraftservices.com/"}, {"TokenType", "JWT"}});
    json xsts = parse(xr);
    if (!xsts.is_object() || !xsts.contains("Token")) {
        long long xerr = xsts.is_object() ? xsts.value("XErr", 0LL) : 0;
        if (xerr == 2148916233LL) err = "this Microsoft account has no Xbox profile";
        else if (xerr == 2148916238LL) err = "child account: must be added to a Microsoft family";
        else err = "XSTS authorization failed (XErr " + std::to_string(xerr) + ")";
        return std::nullopt;
    }

    json mc = parse(post_json("https://api.minecraftservices.com/authentication/login_with_xbox", {
        {"identityToken", "XBL3.0 x=" + uhs + ";" + xsts["Token"].get<std::string>()}}));
    if (!mc.is_object() || !mc.contains("access_token")) {
        std::string msg = mc.is_object() ? mc.value("errorMessage", "") : "";
        if (msg.find("app registration") != std::string::npos)
            err = "Mojang has not approved this app registration yet (see https://aka.ms/AppRegInfo); the Xbox steps worked, the Minecraft step refused the client ID";
        else err = "Minecraft services login failed" + (msg.empty() ? std::string() : ": " + msg);
        return std::nullopt;
    }

    Session s;
    s.accessToken = mc["access_token"];
    s.expiresAt = std::time(nullptr) + mc.value("expires_in", 86400);

    Resp pr = http("https://api.minecraftservices.com/minecraft/profile", nullptr, "", s.accessToken);
    json prof = parse(pr);
    if (pr.code != 200 || !prof.is_object() || !prof.contains("id")) {
        err = "no Minecraft Java profile on this account (game not owned?)";
        return std::nullopt;
    }
    s.uuid = prof["id"];
    s.username = prof["name"];
    return s;
}

} // namespace

static bool login_device_code_impl(std::string& err) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    std::string cid = client_id();
    if (cid.empty()) { err = NO_ID_HELP; return false; }
    std::string body = form({{"client_id", cid}, {"scope", SCOPE}});
    json d = parse(post_form(DEVICE_URL, body));
    if (!d.is_object() || !d.contains("device_code")) {
        std::string why = d.is_object() ? d.value("error_description", d.value("error", "")) : "";
        err = "could not start device login" + (why.empty() ? std::string() : ": " + why.substr(0, 200));
        return false;
    }

    std::cout << "Open " << d.value("verification_uri", "") << " and enter code: "
              << d.value("user_code", "") << std::endl;

    int interval = d.value("interval", 5);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(d.value("expires_in", 900));
    while (std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::seconds(interval));
        json t = parse(post_form(TOKEN_URL, form({
            {"client_id", cid}, {"device_code", d["device_code"]},
            {"grant_type", "urn:ietf:params:oauth:grant-type:device_code"}})));
        if (!t.is_object()) continue;
        if (t.contains("refresh_token")) { save_refresh(t["refresh_token"]); return true; }
        std::string e = t.value("error", "");
        if (e == "slow_down") interval += 5;
        else if (e != "authorization_pending") { err = "login failed: " + e; return false; }
    }
    err = "login timed out";
    return false;
}

static std::optional<Session> get_session_impl(std::string& err) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    std::string rt = load_refresh();
    if (rt.empty()) { err = "not logged in - run: nyxstrel-launchpad login"; return std::nullopt; }
    std::string cid = client_id();
    if (cid.empty()) { err = NO_ID_HELP; return std::nullopt; }

    json t = parse(post_form(TOKEN_URL, form({
        {"client_id", cid}, {"refresh_token", rt},
        {"grant_type", "refresh_token"}, {"scope", SCOPE}})));
    if (!t.is_object() || !t.contains("access_token")) {
        err = "refresh failed - run: nyxstrel-launchpad login";
        return std::nullopt;
    }
    if (t.contains("refresh_token")) save_refresh(t["refresh_token"]);
    return minecraft_session(t["access_token"], err);
}

// A malformed reply from a server must end the login with a message, not terminate the launcher.
bool login_device_code(std::string& err) {
    try { return login_device_code_impl(err); }
    catch (const nlohmann::json::exception& e) { err = std::string("unexpected reply from Microsoft: ") + e.what(); return false; }
}

std::optional<Session> get_session(std::string& err) {
    try { return get_session_impl(err); }
    catch (const nlohmann::json::exception& e) { err = std::string("unexpected reply from the login servers: ") + e.what(); return std::nullopt; }
}
