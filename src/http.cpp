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

#include "http.hpp"
#include <curl/curl.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <set>
#include <thread>

namespace fs = std::filesystem;

namespace {

const size_t MAX_STRING_BODY = 64u * 1024 * 1024;   // metadata and manifests are well under this

size_t to_string(char* p, size_t s, size_t n, void* u) {
    auto* out = static_cast<std::string*>(u);
    if (out->size() + s * n > MAX_STRING_BODY) return 0;   // makes curl abort the transfer
    out->append(p, s * n);
    return s * n;
}
// A redirect may only lead to https and at most a few hops: no downgrade to http, no file://, no loops.
// Why a request failed, in words: the HTTP status for an error reply, else libcurl's own description
// ("Could not resolve host", "Connection timed out", "SSL certificate problem"...). Call before curl_easy_cleanup.
std::string why_failed(CURL* c, CURLcode rc) {
    if (rc == CURLE_HTTP_RETURNED_ERROR) {
        long code = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
        return "HTTP " + std::to_string(code);
    }
    return curl_easy_strerror(rc);
}

const char* USER_AGENT = "GalacticLagg19/nyxstrel-launchpad/0.10";   // Modrinth asks for an identifying agent

void limit_redirects(CURL* c) {
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
#endif
}
size_t to_file(char* p, size_t s, size_t n, void* u) {
    return fwrite(p, s, n, static_cast<FILE*>(u)) * s;
}

bool fetch_file(const DlJob& j, std::string& err) {
    fs::create_directories(j.path.parent_path());
    fs::path tmp = j.path;
    tmp += ".part";
    const int attempts = 4;
    for (int attempt = 1; attempt <= attempts; ++attempt) {
        FILE* f = fopen(tmp.c_str(), "wb");
        if (!f) { err = "cannot write " + tmp.string(); return false; }
        CURL* c = curl_easy_init();
        if (!c) { fclose(f); err = "could not start curl"; return false; }
        limit_redirects(c);
        curl_easy_setopt(c, CURLOPT_URL, j.url.c_str());
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_file);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);          // required when used from threads
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 300L);
        CURLcode rc = curl_easy_perform(c);
        long code = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
        curl_easy_cleanup(c);
        fclose(f);
        if (rc == CURLE_OK) {
            std::error_code rec;
            fs::rename(tmp, j.path, rec);
            if (rec && !fs::exists(j.path)) { err = "could not save " + j.path.string() + ": " + rec.message(); return false; }
            return true;
        }

        fs::remove(tmp);
        err = "download failed (" + (code ? "HTTP " + std::to_string(code) : std::string(curl_easy_strerror(rc))) +
              "): " + j.url;
        bool retryable = code == 0 || code == 429 || code >= 500;   // network error, rate limit, server error
        if (!retryable || attempt == attempts) return false;
        std::this_thread::sleep_for(std::chrono::seconds(attempt));
    }
    return false;
}

bool up_to_date(const DlJob& j) {
    std::error_code ec;
    if (!fs::exists(j.path, ec)) return false;
    return j.size == 0 || static_cast<long long>(fs::file_size(j.path, ec)) == j.size;
}

} // namespace

bool http_get_string(const std::string& url, std::string& out, std::string& err, const std::vector<std::string>& headers) {
    CURL* c = curl_easy_init();
    if (!c) { err = "could not start curl"; return false; }
    limit_redirects(c);
    curl_slist* hl = nullptr;
    for (auto& h : headers) hl = curl_slist_append(hl, h.c_str());
    if (hl) curl_easy_setopt(c, CURLOPT_HTTPHEADER, hl);
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_string);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 60L);
    CURLcode rc = curl_easy_perform(c);
    std::string why = rc == CURLE_OK ? "" : why_failed(c, rc);
    curl_slist_free_all(hl);
    curl_easy_cleanup(c);
    if (rc != CURLE_OK) { err = "request failed (" + why + "): " + url; return false; }
    return true;
}

bool http_post_json(const std::string& url, const std::string& body, std::string& out, std::string& err) {
    CURL* c = curl_easy_init();
    if (!c) { err = "could not start curl"; return false; }
    limit_redirects(c);
    curl_slist* h = curl_slist_append(nullptr, "Content-Type: application/json");
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_string);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 60L);
    CURLcode rc = curl_easy_perform(c);
    std::string why = rc == CURLE_OK ? "" : why_failed(c, rc);
    curl_slist_free_all(h);
    curl_easy_cleanup(c);
    if (rc != CURLE_OK) { err = "request failed (" + why + "): " + url; return false; }
    return true;
}

std::string url_encode(const std::string& s) {
    CURL* c = curl_easy_init();
    char* e = c ? curl_easy_escape(c, s.c_str(), static_cast<int>(s.size())) : nullptr;
    std::string out = e ? e : "";
    if (e) curl_free(e);
    if (c) curl_easy_cleanup(c);
    return out;
}

bool download_all(const std::vector<DlJob>& all, int threads, std::string& err) {
    std::vector<const DlJob*> todo;
    std::set<fs::path> seen;   // the same file can be listed twice (old asset indexes reuse hashes); fetch it once
    for (auto& j : all) if (!up_to_date(j) && seen.insert(j.path).second) todo.push_back(&j);
    if (todo.empty()) return true;

    std::atomic<size_t> next{0}, done{0};
    std::atomic<bool> failed{false};
    std::mutex m;
    auto worker = [&] {
        for (size_t i; !failed && (i = next++) < todo.size();) {
            std::string e;
            if (!fetch_file(*todo[i], e)) {
                std::lock_guard<std::mutex> g(m);
                if (!failed.exchange(true)) err = e;
                return;
            }
            size_t d = ++done;
            if (d % 100 == 0 || d == todo.size())
                std::cout << "  downloaded " << d << "/" << todo.size() << std::endl;
        }
    };
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t) pool.emplace_back(worker);
    for (auto& t : pool) t.join();
    return !failed;
}
