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

// GTK3 front end. Runs the CLI (nyxstrel-launchpad) and the Bedrock tool as child
// processes and streams their output into the log pane - no logic duplicated.
#include "bedrock.hpp"
#include "horizon.hpp"
#include "detect.hpp"
#include "http.hpp"
#include "instances.hpp"
#include "mods.hpp"
#include "skinstudio.hpp"
#include "auth.hpp"
#include "launch.hpp"
#include "optionprofiles.hpp"
#include "settings.hpp"
#include <curl/curl.h>
#include <gtk/gtk.h>
#include <nlohmann/json.hpp>
#include <sys/wait.h>
#include <cstdio>
#include <cctype>
#include <algorithm>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;

static struct {
    GtkWidget *javaVer, *bedVer, *horizonVer = nullptr, *logView, *instCombo = nullptr, *typeFilter = nullptr, *profCombo = nullptr;
    GtkTextBuffer* buf;
    std::vector<GtkWidget*> buttons;
    bool running = false;
    fs::path cli;
} app;

static void log_line(const std::string& s) {
    gchar* ok = g_utf8_make_valid(s.c_str(), -1);
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(app.buf, &end);
    gtk_text_buffer_insert(app.buf, &end, ok, -1);
    if (!s.empty() && s.back() != '\n') gtk_text_buffer_insert(app.buf, &end, "\n", 1);
    g_free(ok);
    gtk_text_buffer_get_end_iter(app.buf, &end);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(app.logView), &end, 0, FALSE, 0, 0);
}

static void set_busy(bool b) {
    app.running = b;
    for (auto* w : app.buttons) gtk_widget_set_sensitive(w, !b);
}

static gboolean on_output(GIOChannel* ch, GIOCondition cond, gpointer) {
    if (cond & G_IO_IN) {
        gchar* line = nullptr;
        gsize len = 0;
        GError* err = nullptr;
        GIOStatus st = g_io_channel_read_line(ch, &line, &len, nullptr, &err);
        if (err) g_error_free(err);
        if (st == G_IO_STATUS_NORMAL && line) { log_line(line); g_free(line); return TRUE; }
        if (st == G_IO_STATUS_AGAIN) return TRUE;
    }
    return FALSE;
}

static void refresh_instances(const std::string& select);
static void refresh_profile_combo();

static void on_exit_child(GPid pid, gint status, gpointer) {
    g_spawn_close_pid(pid);
    log_line(WIFEXITED(status) ? "[exit " + std::to_string(WEXITSTATUS(status)) + "]" : "[terminated]");
    set_busy(false);
    refresh_instances("");   // picks up instances created by the command that just finished
}

static void watch_fd(gint fd) {
    GIOChannel* ch = g_io_channel_unix_new(fd);
    g_io_channel_set_close_on_unref(ch, TRUE);   // otherwise every command leaks its two pipe fds
    g_io_channel_set_encoding(ch, nullptr, nullptr);
    g_io_channel_set_flags(ch, G_IO_FLAG_NONBLOCK, nullptr);
    g_io_add_watch(ch, (GIOCondition)(G_IO_IN | G_IO_HUP | G_IO_ERR), on_output, nullptr);
    g_io_channel_unref(ch);
}

static void run(const std::vector<std::string>& argv) {
    if (app.running) return;
    std::vector<gchar*> av;
    for (auto& a : argv) av.push_back(const_cast<gchar*>(a.c_str()));
    av.push_back(nullptr);
    log_line("$ " + [&] { std::string s; for (auto& a : argv) s += a + " "; return s; }());

    gint out = -1, err = -1;
    GPid pid;
    GError* e = nullptr;
    if (!g_spawn_async_with_pipes(nullptr, av.data(), nullptr,
            (GSpawnFlags)(G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD),
            nullptr, nullptr, &pid, nullptr, &out, &err, &e)) {
        log_line(std::string("error: ") + e->message);
        g_error_free(e);
        return;
    }
    watch_fd(out);
    watch_fd(err);
    g_child_watch_add(pid, on_exit_child, nullptr);
    set_busy(true);
}

static std::string entry_text(GtkWidget* combo, const char* fallback) {
    gchar* t = GTK_IS_COMBO_BOX_TEXT(combo) ? gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(combo)) : nullptr;
    std::string s = t ? t : "";
    g_free(t);
    return s.empty() ? fallback : s;
}

// ---- Java tab
static void java_login(GtkWidget*)  { run({app.cli.string(), "login"}); }
static void java_auth(GtkWidget*)   { run({app.cli.string(), "auth"}); }
static std::vector<std::pair<std::string, std::string>> allVersions;   // id, type: everything Mojang lists
static std::map<std::string, std::string> allReleased;                 // id -> release time
static std::vector<Instance> insts;
static const char* TYPE_LABELS[] = {"Releases", "Snapshots", "Old beta", "Old alpha / infdev / indev", "All"};
static const char* TYPE_KEYS[] = {"release", "snapshot", "old_beta", "old_alpha", ""};

static int selected_instance() {   // index into insts, -1 = the shared default
    int a = app.instCombo ? gtk_combo_box_get_active(GTK_COMBO_BOX(app.instCombo)) : 0;
    return a > 0 && a - 1 < static_cast<int>(insts.size()) ? a - 1 : -1;
}

static std::string entry_value(GtkWidget* w) {
    if (GTK_IS_COMBO_BOX_TEXT(w)) {
        gchar* t = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(w));
        std::string s = t ? t : "";
        g_free(t);
        return s;
    }
    return gtk_entry_get_text(GTK_ENTRY(w));
}

static std::string trimmed(std::string s) {
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

static void java_installs(GtkWidget*) { run({app.cli.string(), "installs"}); }
static void java_play(GtkWidget*) {
    int i = selected_instance();
    if (i >= 0) run({app.cli.string(), "instance", "launch", insts[i].name});
    else run({app.cli.string(), "launch", entry_text(app.javaVer, "latest")});
}

// ---- Bedrock tab (drives the BedrockOnLinux CLI)
static const char* BOL = "bedrock-on-linux";
static void bed_versions(GtkWidget*) { run({BOL, "versions"}); }
static void bed_setup(GtkWidget*) {
    std::string v = entry_text(app.bedVer, "");
    if (v.empty()) { log_line("Enter a Bedrock version first (use \"Versions\" to list them)."); return; }
    run({BOL, "setup", "--mc", v});
}
static void bed_login(GtkWidget*)  { run({BOL, "login"}); }
static void bed_play(GtkWidget*)   { run({BOL, "play"}); }
static void bed_doctor(GtkWidget*) { run({BOL, "doctor"}); }

// ---- native Bedrock (open-source client built from source, game from your own APK)
static void nat_build(GtkWidget*) { run({app.cli.string(), "bedrock", "build"}); }
static void nat_play(GtkWidget*)  { run({app.cli.string(), "bedrock", "play"}); }
static void nat_download(GtkWidget*) { run({app.cli.string(), "bedrock", "download"}); }

// ---- native Bedrock mods: .so libraries the client loads from <bedrock>/mods at startup
static void open_dir(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    gchar* uri = g_filename_to_uri(dir.c_str(), nullptr, nullptr);
    GError* e = nullptr;
    if (uri && g_app_info_launch_default_for_uri(uri, nullptr, &e)) log_line("Opened " + dir.string());
    else log_line("Could not open " + dir.string() + (e ? std::string(": ") + e->message : ""));
    if (e) g_error_free(e);
    g_free(uri);
}
static void nat_mods_folder(GtkWidget*) { open_dir(bedrock_mods_dir()); }

static void nat_mod_add(GtkWidget*) {
    GtkWidget* d = gtk_file_chooser_dialog_new("Add Bedrock mods (.so libraries)", nullptr, GTK_FILE_CHOOSER_ACTION_OPEN,
                                               "_Cancel", GTK_RESPONSE_CANCEL, "_Add", GTK_RESPONSE_ACCEPT, nullptr);
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(d), TRUE);
    GtkFileFilter* f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, "Shared libraries (*.so)");
    gtk_file_filter_add_pattern(f, "*.so");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), f);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        std::vector<std::string> argv = {app.cli.string(), "bedrock", "mods", "add"};
        GSList* files = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(d));
        for (GSList* l = files; l; l = l->next) { argv.push_back(static_cast<char*>(l->data)); g_free(l->data); }
        g_slist_free(files);
        gtk_widget_destroy(d);
        run(argv);
        return;
    }
    gtk_widget_destroy(d);
}

static void mods_fill(GtkListStore* s) {
    gtk_list_store_clear(s);
    for (auto& m : bedrock_mods()) {
        GtkTreeIter it;
        std::string size = std::to_string((m.size + 1023) / 1024) + " KB";
        gtk_list_store_append(s, &it);
        gtk_list_store_set(s, &it, 0, m.enabled, 1, m.name.c_str(), 2, size.c_str(), 3, m.arch.c_str(), -1);
    }
}

static void on_mod_toggled(GtkCellRendererToggle*, gchar* path, gpointer p) {
    auto* s = static_cast<GtkListStore*>(p);
    GtkTreeIter it;
    if (!gtk_tree_model_get_iter_from_string(GTK_TREE_MODEL(s), &it, path)) return;
    gboolean on = FALSE;
    gchar* name = nullptr;
    gtk_tree_model_get(GTK_TREE_MODEL(s), &it, 0, &on, 1, &name, -1);
    std::string err;
    if (name && !bedrock_mod_set_enabled(name, !on, err)) log_line("Mod: " + err);
    g_free(name);
    mods_fill(s);
}

static void nat_mods_manage(GtkWidget*) {
    GtkWidget* d = gtk_dialog_new_with_buttons("Bedrock mods", nullptr, GTK_DIALOG_MODAL,
                                               "Remove selected", 1, "_Close", GTK_RESPONSE_CLOSE, nullptr);
    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(GTK_BOX(box), 8);
    GtkListStore* store = gtk_list_store_new(4, G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
    GtkCellRenderer* tog = gtk_cell_renderer_toggle_new();
    g_signal_connect(tog, "toggled", G_CALLBACK(on_mod_toggled), store);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree), gtk_tree_view_column_new_with_attributes("On", tog, "active", 0, nullptr));
    const char* titles[] = {"", "Mod", "Size", "Built for"};
    for (int col = 1; col < 4; ++col) {
        GtkTreeViewColumn* c = gtk_tree_view_column_new_with_attributes(titles[col], gtk_cell_renderer_text_new(), "text", col, nullptr);
        gtk_tree_view_column_set_min_width(c, col == 1 ? 280 : 110);
        gtk_tree_view_append_column(GTK_TREE_VIEW(tree), c);
    }
    GtkWidget* sw = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_widget_set_size_request(sw, 560, 240);
    gtk_container_add(GTK_CONTAINER(sw), tree);
    gtk_box_pack_start(GTK_BOX(box), sw, TRUE, TRUE, 0);
    GtkWidget* help = gtk_label_new("Mods are x86_64 shared libraries that the native client loads when the game starts. Untick one to turn it off.\n"
                                    "Mods can break the game or get you banned on servers that forbid them. Only use ones you trust.");
    gtk_label_set_xalign(GTK_LABEL(help), 0);
    gtk_box_pack_start(GTK_BOX(box), help, FALSE, FALSE, 0);
    mods_fill(store);
    gtk_widget_show_all(d);
    for (;;) {
        int resp = gtk_dialog_run(GTK_DIALOG(d));
        if (resp != 1) break;
        GtkTreeIter it;
        GtkTreeModel* m;
        if (!gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), &m, &it)) continue;
        gchar* name = nullptr;
        gtk_tree_model_get(m, &it, 1, &name, -1);
        std::string err;
        if (name && !bedrock_mod_remove(name, err)) log_line("Mod: " + err);
        g_free(name);
        mods_fill(store);
    }
    gtk_widget_destroy(d);
    g_object_unref(store);
}

// Google sign-in: the token goes to the CLI through the environment, not the command line.
static const char* SIGNIN_URL =
    "https://accounts.google.com/embedded/setup/v2/android?source=com.android.settings&xoauth_display_name="
    "Android%20Phone&canFrp=1&canSk=1&lang=en&langCountry=en_us&hl=en-US&cc=us";

static void nat_signin(GtkWidget*) {
    GtkWidget* d = gtk_dialog_new_with_buttons("Sign in to Google Play", nullptr, GTK_DIALOG_MODAL,
                                               "_Cancel", GTK_RESPONSE_CANCEL, "_Sign in", GTK_RESPONSE_ACCEPT, nullptr);
    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(GTK_BOX(box), 8);
    GtkWidget* help = gtk_label_new("1. Sign in to the Google account that owns Minecraft on this page.\n"
                                    "2. In your browser's developer tools, open Storage (or Application) > Cookies >\n"
                                    "    accounts.google.com and copy the value of the cookie named oauth_token.\n"
                                    "3. Paste it below.");
    gtk_label_set_xalign(GTK_LABEL(help), 0);
    GtkWidget* link = gtk_link_button_new_with_label(SIGNIN_URL, "Open the Google sign-in page");
    GtkWidget* entry = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(entry), FALSE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "oauth2_4/...");
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_box_pack_start(GTK_BOX(box), help, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), link, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    gtk_widget_show_all(d);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        std::string token = gtk_entry_get_text(GTK_ENTRY(entry));
        gtk_widget_destroy(d);
        if (token.empty()) return;
        g_setenv("MCL_GOOGLE_TOKEN", token.c_str(), TRUE);
        run({app.cli.string(), "bedrock", "login"});     // the child copies the environment at spawn
        g_unsetenv("MCL_GOOGLE_TOKEN");
        return;
    }
    gtk_widget_destroy(d);
}
static void nat_import(GtkWidget*) {
    GtkWidget* d = gtk_file_chooser_dialog_new("Choose your Minecraft APK / XAPK", nullptr, GTK_FILE_CHOOSER_ACTION_OPEN,
                                               "_Cancel", GTK_RESPONSE_CANCEL, "_Import", GTK_RESPONSE_ACCEPT, nullptr);
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(d), TRUE);   // a base APK plus its splits
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        std::vector<std::string> argv = {app.cli.string(), "bedrock", "import"};
        GSList* files = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(d));
        for (GSList* f = files; f; f = f->next) { argv.push_back(static_cast<char*>(f->data)); g_free(f->data); }
        g_slist_free(files);
        gtk_widget_destroy(d);
        run(argv);
        return;
    }
    gtk_widget_destroy(d);
}

// ---- Horizon tab (Rust rewrite of Minecraft: Java Edition, reuses ~/.minecraft)
static std::vector<HorizonRelease> horizonRels;

static std::string selected_horizon_tag() {
    std::string raw = entry_value(app.horizonVer);
    size_t sp = raw.find_first_of(" \t");
    std::string tag = sp == std::string::npos ? raw : raw.substr(0, sp);
    return tag.empty() ? "nightly" : tag;
}

static void repopulate_horizon_versions() {
    if (!app.horizonVer) return;
    GtkComboBoxText* c = GTK_COMBO_BOX_TEXT(app.horizonVer);
    std::string keep = entry_value(app.horizonVer);
    gtk_combo_box_text_remove_all(c);
    std::set<std::string> seen;
    auto add = [&](const std::string& tag, const std::string& label) {
        if (seen.insert(tag).second) gtk_combo_box_text_append_text(c, label.c_str());
    };
    for (const auto& r : horizonRels) {
        std::string label = r.tag;
        if (!r.name.empty() && r.name != r.tag) label += "  (" + r.name + ")";
        else if (!r.published.empty()) label += "  (" + r.published + ")";
        add(r.tag, label);
    }
    for (const auto& v : horizon_installed_versions()) add(v, v + "  (installed)");
    add("nightly", "nightly");
    gtk_entry_set_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(c))), keep.empty() ? "nightly" : keep.c_str());
}

static gboolean fill_horizon_versions(gpointer p) {
    auto* v = static_cast<std::vector<HorizonRelease>*>(p);
    horizonRels = std::move(*v);
    delete v;
    repopulate_horizon_versions();
    return FALSE;
}

static void load_horizon_versions() {
    std::thread([] {
        std::string err;
        auto* v = new std::vector<HorizonRelease>(horizon_releases(err));
        g_idle_add(fill_horizon_versions, v);
    }).detach();
}

struct HorizonCheckResult {
    HorizonUpdateInfo info;
    std::string err;
    bool launch_after = false;
};

static gboolean on_horizon_check_done(gpointer p) {
    std::unique_ptr<HorizonCheckResult> res(static_cast<HorizonCheckResult*>(p));
    set_busy(false);
    const auto& info = res->info;

    if (!res->err.empty()) {
        log_line("Horizon update check failed: " + res->err);
        if (res->launch_after) run({app.cli.string(), "horizon", info.current_tag, "--no-update"});
        return FALSE;
    }

    if (!info.installed) {
        if (res->launch_after) {
            run({app.cli.string(), "horizon", info.current_tag, "--no-update"});
        } else {
            log_line("Horizon " + info.current_tag + " is not installed yet (latest: " + info.latest_tag + ").");
        }
        return FALSE;
    }

    if (info.kind == HorizonUpdateKind::Major) {
        log_line("Major Horizon update (" + info.current_tag + " -> " + info.latest_tag + ": " + info.reason + "). Updating automatically...");
        run({app.cli.string(), "horizon", "update", info.latest_tag});
        return FALSE;
    }

    if (info.kind == HorizonUpdateKind::Minor) {
        GtkWidget* dlg = gtk_message_dialog_new(
            nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
            "Minor Horizon update available (%s -> %s)", info.current_tag.c_str(), info.latest_tag.c_str());
        std::string detail = info.reason;
        if (!info.latest_name.empty()) detail += "\nRelease: " + info.latest_name;
        if (!info.published.empty()) detail += " (" + info.published + ")";
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", detail.c_str());
        gtk_dialog_add_button(GTK_DIALOG(dlg), res->launch_after ? "Update & Play" : "Update now", GTK_RESPONSE_ACCEPT);
        gtk_dialog_add_button(GTK_DIALOG(dlg), res->launch_after ? "Play Current" : "Later", GTK_RESPONSE_REJECT);
        if (res->launch_after) gtk_dialog_add_button(GTK_DIALOG(dlg), "Cancel", GTK_RESPONSE_CANCEL);
        gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
        gtk_widget_destroy(dlg);
        if (resp == GTK_RESPONSE_ACCEPT) {
            run({app.cli.string(), "horizon", "update", info.latest_tag});
        } else if (resp == GTK_RESPONSE_REJECT && res->launch_after) {
            run({app.cli.string(), "horizon", info.current_tag, "--no-update"});
        }
        return FALSE;
    }

    log_line("Horizon (" + info.current_tag + ") is up to date.");
    if (res->launch_after) run({app.cli.string(), "horizon", info.current_tag, "--no-update"});
    return FALSE;
}

static void start_horizon_check(bool launch_after) {
    if (app.running) return;
    std::string tag = selected_horizon_tag();
    set_busy(true);
    log_line("Checking GitHub (horizon-rust/horizon) for updates to " + tag + "...");
    std::thread([tag, launch_after] {
        auto* res = new HorizonCheckResult;
        res->launch_after = launch_after;
        res->info = horizon_check_update(tag, res->err);
        g_idle_add(on_horizon_check_done, res);
    }).detach();
}

static void horizon_refresh(GtkWidget*) { load_horizon_versions(); }
static void horizon_check(GtkWidget*) { start_horizon_check(false); }
static void horizon_play(GtkWidget*) { start_horizon_check(true); }
static void horizon_update(GtkWidget*) { run({app.cli.string(), "horizon", "update", selected_horizon_tag()}); }

static GtkWidget* button(const char* label, GCallback cb) {
    GtkWidget* b = gtk_button_new_with_label(label);
    g_signal_connect(b, "clicked", cb, nullptr);
    app.buttons.push_back(b);
    return b;
}

static GtkWidget* hrow(std::initializer_list<GtkWidget*> ws) {
    GtkWidget* r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    for (auto* w : ws) gtk_box_pack_start(GTK_BOX(r), w, FALSE, FALSE, 0);
    return r;
}

static GtkWidget* page(GtkWidget* body) {
    gtk_widget_set_margin_start(body, 12); gtk_widget_set_margin_end(body, 12);
    gtk_widget_set_margin_top(body, 12);   gtk_widget_set_margin_bottom(body, 12);
    return body;
}

static void repopulate_versions() {   // "latest", what's on disk, then Mojang's list filtered by type
    GtkComboBoxText* c = GTK_COMBO_BOX_TEXT(app.javaVer);
    std::string keep = entry_value(app.javaVer);
    gtk_combo_box_text_remove_all(c);
    std::set<std::string> seen;
    auto add = [&](const std::string& id) { if (seen.insert(id).second) gtk_combo_box_text_append_text(c, id.c_str()); };
    add("latest");
    for (auto& v : installed_versions()) add(v);
    int f = app.typeFilter ? gtk_combo_box_get_active(GTK_COMBO_BOX(app.typeFilter)) : 0;
    std::string key = TYPE_KEYS[f < 0 ? 0 : f];
    for (auto& [id, type] : allVersions) if (key.empty() || type == key) add(id);
    gtk_entry_set_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(c))), keep.empty() ? "latest" : keep.c_str());
}
static void on_type_filter(GtkComboBox*, gpointer) { repopulate_versions(); }

struct Versions { std::vector<std::pair<std::string, std::string>> items; std::map<std::string, std::string> released; };
static gboolean fill_versions(gpointer p) {
    auto* v = static_cast<Versions*>(p);
    allVersions = v->items;
    allReleased = v->released;
    delete v;
    repopulate_versions();
    return FALSE;
}

static void load_versions() {
    std::thread([] {
        std::string body, err;
        if (!http_get_string("https://piston-meta.mojang.com/mc/game/version_manifest_v2.json", body, err)) return;
        json m = json::parse(body, nullptr, false);
        if (m.is_discarded()) return;
        auto* v = new Versions;
        for (auto& x : m["versions"]) {   // every one, none skipped
            v->items.push_back({x["id"], x.value("type", "release")});
            v->released[x["id"]] = x.value("releaseTime", "");
        }
        g_idle_add(fill_versions, v);
    }).detach();
}

// ---- instances
static void on_instance_changed(GtkComboBox*, gpointer) {
    int i = selected_instance();
    gtk_widget_set_sensitive(app.javaVer, i < 0);          // an instance's version is fixed when it is created
    gtk_widget_set_sensitive(app.typeFilter, i < 0);
    if (i >= 0) gtk_entry_set_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(app.javaVer))), insts[i].version.c_str());
    refresh_profile_combo();
}

static void refresh_instances(const std::string& select) {
    if (!app.instCombo) return;
    int before = selected_instance();
    std::string old = before >= 0 ? insts[before].name : "";
    std::string keep = select.empty() ? old : select;
    insts = list_instances();
    g_signal_handlers_block_by_func(app.instCombo, reinterpret_cast<gpointer>(on_instance_changed), nullptr);
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(app.instCombo));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.instCombo), "Default (shared .minecraft)");
    int active = 0;
    for (size_t k = 0; k < insts.size(); ++k) {
        std::string label = (insts[k].group.empty() ? "" : insts[k].group + " / ") + insts[k].name + "  [" + insts[k].version + "]";
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.instCombo), label.c_str());
        if (insts[k].name == keep) active = static_cast<int>(k) + 1;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.instCombo), active);
    g_signal_handlers_unblock_by_func(app.instCombo, reinterpret_cast<gpointer>(on_instance_changed), nullptr);
    bool same = (active == 0 && before < 0) || (active > 0 && insts[active - 1].name == old);
    if (!same) on_instance_changed(nullptr, nullptr);   // keep unsaved edits when nothing changed
}

static void open_folder(const char* sub) {   // the selected instance's folder, or the shared .minecraft one
    int i = selected_instance();
    fs::path dir = (i >= 0 ? game_folder(insts[i]) : minecraft_dir()) / sub;
    std::error_code ec;
    fs::create_directories(dir, ec);
    gchar* uri = g_filename_to_uri(dir.c_str(), nullptr, nullptr);
    GError* e = nullptr;
    if (uri && g_app_info_launch_default_for_uri(uri, nullptr, &e)) log_line("Opened " + dir.string());
    else { log_line("Could not open " + dir.string() + (e ? std::string(": ") + e->message : "")); }
    if (e) g_error_free(e);
    g_free(uri);
}
static void open_mods(GtkWidget*) { open_folder("mods"); }
// ---- Mods: search Modrinth, install with dependencies, update, enable/disable, remove
struct ModsUI {
    Instance inst;
    GtkWidget *entry, *found, *have, *status, *installBtn, *source, *kind;
    GtkListStore *foundStore, *haveStore;
};
static ModsUI modc;

static void mods_say(const std::string& s) {
    gtk_label_set_text(GTK_LABEL(modc.status), s.c_str());
    while (gtk_events_pending()) gtk_main_iteration();   // show it before a blocking network call
}

static void mods_fill_installed() {
    gtk_list_store_clear(modc.haveStore);
    for (auto& e : mods_list(modc.inst)) {
        GtkTreeIter it;
        gtk_list_store_append(modc.haveStore, &it);
        std::string what = e.title + (e.dependency ? "  (dependency)" : "") + (e.managed ? "" : "  (not installed here)") + (e.managed && e.source == ModSource::CurseForge ? "  [CurseForge]" : "");
        gtk_list_store_set(modc.haveStore, &it, 0, e.enabled ? "on" : "off", 1, what.c_str(), 2, e.version_number.c_str(), 3, e.file.c_str(), -1);
    }
}

static std::string mods_selected(GtkWidget* tree, int column) {
    GtkTreeModel* m = nullptr;
    GtkTreeIter it;
    if (!gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), &m, &it)) return "";
    gchar* v = nullptr;
    gtk_tree_model_get(m, &it, column, &v, -1);
    std::string out = v ? v : "";
    g_free(v);
    return out;
}

static PackKind mods_kind() {
    static const PackKind kinds[] = {PackKind::Mod, PackKind::DataPack, PackKind::ResourcePack, PackKind::ShaderPack, PackKind::Plugin, PackKind::ModPack};
    int k = gtk_combo_box_get_active(GTK_COMBO_BOX(modc.kind));
    return kinds[k >= 0 && k < 6 ? k : 0];
}

static void mods_on_kind(GtkWidget*, gpointer) {   // only mods come from CurseForge; the rest is Modrinth
    bool mods = mods_kind() == PackKind::Mod;
    if (!mods) gtk_combo_box_set_active(GTK_COMBO_BOX(modc.source), 0);
    gtk_widget_set_sensitive(modc.source, mods);
    gtk_button_set_label(GTK_BUTTON(modc.installBtn), mods_kind() == PackKind::ModPack ? "Create a new instance from the selected modpack"
                                                                                       : mods ? "Install selected (with required dependencies)" : "Install selected");
    gtk_list_store_clear(modc.foundStore);
}

static int mods_mode() { return gtk_combo_box_get_active(GTK_COMBO_BOX(modc.source)); }   // 0 Modrinth, 1 CurseForge, 2 both
static ModSource mods_source() { return mods_mode() == 1 ? ModSource::CurseForge : ModSource::Modrinth; }

// CurseForge needs a personal key; ask for it once and keep it (readable by the user only).
static bool mods_need_key() {
    if (mods_mode() != 1 || !curseforge_key().empty()) return true;   // "Both" works without a key: it just skips CurseForge
    GtkWidget* d = gtk_dialog_new_with_buttons("CurseForge API key", nullptr, GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, nullptr);
    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 14);
    gtk_box_set_spacing(GTK_BOX(box), 8);
    GtkWidget* l = gtk_label_new("CurseForge only serves mod searches to apps with a personal API key.\nCreate one for free at console.curseforge.com and paste it here.");
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    GtkWidget* e = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(e), FALSE);
    gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), e, FALSE, FALSE, 0);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    gtk_widget_show_all(d);
    bool ok = false;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        std::string err;
        ok = set_curseforge_key(trimmed(gtk_entry_get_text(GTK_ENTRY(e))), err);
        if (!ok) mods_say(err);
    }
    gtk_widget_destroy(d);
    return ok;
}

static void mods_on_search(GtkWidget*, gpointer) {
    std::string q = trimmed(gtk_entry_get_text(GTK_ENTRY(modc.entry))), err;
    if (!mods_need_key()) return;
    mods_say(mods_mode() == 1 ? "Searching CurseForge..." : mods_mode() == 2 ? "Searching Modrinth and CurseForge..." : "Searching Modrinth...");
    std::vector<ModHit> hits;
    std::vector<std::string> notes;
    gtk_list_store_clear(modc.foundStore);
    bool ok = mods_mode() == 2 && mods_kind() == PackKind::Mod ? mods_search_all(modc.inst, q, 30, hits, notes, err)
                                                                : mods_search(modc.inst, mods_source(), q, 30, hits, err, mods_kind());
    if (!ok) { mods_say(err); return; }
    for (auto& h : hits) {
        GtkTreeIter it;
        gtk_list_store_append(modc.foundStore, &it);
        std::string dl = std::to_string(h.downloads), src = h.source == ModSource::CurseForge ? "CurseForge" : "Modrinth";
        gtk_list_store_set(modc.foundStore, &it, 0, h.title.c_str(), 1, src.c_str(), 2, h.author.c_str(), 3, dl.c_str(), 4, h.description.c_str(),
                           5, h.slug.c_str(), 6, h.source == ModSource::CurseForge ? "curseforge" : "modrinth", -1);
    }
    std::string msg = std::to_string(hits.size()) + " mods for " + modc.inst.minecraft + " on " + modc.inst.loader;
    for (auto& n : notes) msg += "\n" + n;
    mods_say(msg);
}

static void mods_on_install(GtkWidget*, gpointer) {
    std::string slug = mods_selected(modc.found, 5), from = mods_selected(modc.found, 6), err;   // the row's own source, whatever the dropdown says
    if (slug.empty()) { mods_say("Select a mod in the search results first."); return; }
    std::vector<std::string> log;
    bool ok;
    PackKind kind = mods_kind();
    if (kind == PackKind::ModPack) {
        mods_say("Building the modpack instance (this downloads every file; Forge and NeoForge also run their installer)...");
        std::string made;
        ok = modpack_install(slug, "", made, log, err);
        if (ok) refresh_instances(made);
    } else if (kind != PackKind::Mod) {
        std::string world;
        if (kind == PackKind::DataPack) {   // a datapack belongs to one world
            auto worlds = list_worlds(modc.inst);
            if (worlds.empty()) { mods_say("This instance has no worlds yet. Start the game once and create one, then install the datapack."); return; }
            GtkWidget* d = gtk_dialog_new_with_buttons("Install datapack into", nullptr, GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Install", GTK_RESPONSE_ACCEPT, nullptr);
            GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(d));
            gtk_container_set_border_width(GTK_CONTAINER(box), 14);
            GtkWidget* c = gtk_combo_box_text_new();
            for (auto& w : worlds) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), w.c_str());
            gtk_combo_box_set_active(GTK_COMBO_BOX(c), 0);
            gtk_box_pack_start(GTK_BOX(box), gtk_label_new("World"), FALSE, FALSE, 0);
            gtk_box_pack_start(GTK_BOX(box), c, FALSE, FALSE, 0);
            gtk_widget_show_all(d);
            bool go = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT;
            if (go) world = entry_value(c);
            gtk_widget_destroy(d);
            if (!go) return;
        }
        mods_say("Installing " + slug + "...");
        ok = pack_install(modc.inst, slug, kind, world, log, err);
    } else {
        mods_say("Installing " + slug + " from " + (from == "curseforge" ? "CurseForge" : "Modrinth") + "...");
        ok = mods_install(modc.inst, mod_source_from(from), slug, log, err);
    }
    for (auto& l : log) log_line(l);
    mods_fill_installed();
    mods_say(ok ? "Done. " + (log.empty() ? std::string() : log.back()) : "Failed: " + err);
}

static void mods_on_toggle(GtkWidget*, gpointer) {
    std::string file = mods_selected(modc.have, 3), state = mods_selected(modc.have, 0), err;
    if (file.empty()) { mods_say("Select an installed mod first."); return; }
    if (!mods_set_enabled(modc.inst, file, state == "off", err)) mods_say(err);
    else mods_say(std::string(state == "off" ? "Enabled " : "Disabled ") + file + ". The game must be restarted.");
    mods_fill_installed();
}

static void mods_on_remove(GtkWidget*, gpointer) {
    std::string file = mods_selected(modc.have, 3), err;
    if (file.empty()) { mods_say("Select an installed mod first."); return; }
    GtkWidget* q = gtk_message_dialog_new(nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO, "Delete %s?", file.c_str());
    bool yes = gtk_dialog_run(GTK_DIALOG(q)) == GTK_RESPONSE_YES;
    gtk_widget_destroy(q);
    if (!yes) return;
    mods_say(mods_remove(modc.inst, file, err) ? "Removed " + file : err);
    mods_fill_installed();
}

static void mods_on_update(GtkWidget*, gpointer) {
    std::string err;
    mods_say("Checking Modrinth for newer versions...");
    std::vector<std::string> log;
    bool ok = mods_update(modc.inst, log, err);
    for (auto& l : log) log_line(l);
    mods_fill_installed();
    mods_say(ok ? (log.empty() ? "Nothing to do." : log.back()) : "Failed: " + err);
}

static void mods_on_folder(GtkWidget*, gpointer) { open_folder("mods"); }

static GtkWidget* mods_tree(GtkListStore* store, std::initializer_list<const char*> cols) {
    GtkWidget* t = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
    int k = 0;
    for (auto* c : cols) gtk_tree_view_append_column(GTK_TREE_VIEW(t), gtk_tree_view_column_new_with_attributes(c, gtk_cell_renderer_text_new(), "text", k++, nullptr));
    return t;
}

static void manage_skins(GtkWidget*) {
    std::string err;
    auto s = get_session(err);
    if (!s) { log_line("Skins: " + err); return; }
    open_skin_studio(s->accessToken);
}

static void manage_mods(GtkWidget*) {
    int idx = selected_instance();
    std::string why;
    if (idx < 0) { log_line("Pick an instance first: mods belong to an instance with a mod loader."); return; }
    modc = ModsUI{};
    modc.inst = insts[idx];
    GtkWidget* d = gtk_dialog_new_with_buttons(("Mods - " + modc.inst.name + " (" + modc.inst.minecraft + ", " + modc.inst.loader + ")").c_str(),
                                               nullptr, GTK_DIALOG_MODAL, "_Close", GTK_RESPONSE_CLOSE, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(d), 860, 720);
    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(GTK_BOX(box), 8);

    modc.kind = gtk_combo_box_text_new();
    for (auto* l : {"Mods", "Datapacks", "Resource packs", "Shaders", "Plugins", "Modpacks"}) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(modc.kind), l);
    gtk_combo_box_set_active(GTK_COMBO_BOX(modc.kind), 0);
    g_signal_connect(modc.kind, "changed", G_CALLBACK(mods_on_kind), nullptr);
    modc.source = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(modc.source), "Modrinth");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(modc.source), "CurseForge");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(modc.source), "Both (Modrinth first)");
    gtk_combo_box_set_active(GTK_COMBO_BOX(modc.source), 0);
    modc.entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(modc.entry), "Search mods, e.g. sodium");
    g_signal_connect(modc.entry, "activate", G_CALLBACK(mods_on_search), nullptr);
    GtkWidget* searchBtn = gtk_button_new_with_label("Search");
    g_signal_connect(searchBtn, "clicked", G_CALLBACK(mods_on_search), nullptr);
    GtkWidget* row = hrow({modc.kind, modc.source, modc.entry, searchBtn});
    gtk_box_set_child_packing(GTK_BOX(row), modc.entry, TRUE, TRUE, 0, GTK_PACK_START);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);

    modc.foundStore = gtk_list_store_new(7, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    modc.found = mods_tree(modc.foundStore, {"Mod", "Source", "Author", "Downloads", "Description"});
    GtkWidget* s1 = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(s1), modc.found);
    gtk_widget_set_size_request(s1, -1, 230);
    gtk_box_pack_start(GTK_BOX(box), s1, TRUE, TRUE, 0);
    modc.installBtn = gtk_button_new_with_label("Install selected (with required dependencies)");
    g_signal_connect(modc.installBtn, "clicked", G_CALLBACK(mods_on_install), nullptr);
    gtk_box_pack_start(GTK_BOX(box), hrow({modc.installBtn}), FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(box), gtk_label_new("Installed mods"), FALSE, FALSE, 0);
    modc.haveStore = gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    modc.have = mods_tree(modc.haveStore, {"State", "Mod", "Version", "File"});
    GtkWidget* s2 = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(s2), modc.have);
    gtk_widget_set_size_request(s2, -1, 200);
    gtk_box_pack_start(GTK_BOX(box), s2, TRUE, TRUE, 0);
    GtkWidget *tog = gtk_button_new_with_label("Enable / disable"), *rm = gtk_button_new_with_label("Remove"),
              *up = gtk_button_new_with_label("Update all"), *fo = gtk_button_new_with_label("Open folder");
    g_signal_connect(tog, "clicked", G_CALLBACK(mods_on_toggle), nullptr);
    g_signal_connect(rm, "clicked", G_CALLBACK(mods_on_remove), nullptr);
    g_signal_connect(up, "clicked", G_CALLBACK(mods_on_update), nullptr);
    g_signal_connect(fo, "clicked", G_CALLBACK(mods_on_folder), nullptr);
    gtk_box_pack_start(GTK_BOX(box), hrow({tog, rm, up, fo}), FALSE, FALSE, 0);
    modc.status = gtk_label_new("Every download is checked against the SHA-1 published by its source before it is kept. Plugins go in the game folder's plugins/ (useful when it is run as a server).");
    gtk_label_set_xalign(GTK_LABEL(modc.status), 0);
    gtk_label_set_line_wrap(GTK_LABEL(modc.status), TRUE);
    gtk_box_pack_start(GTK_BOX(box), modc.status, FALSE, FALSE, 0);

    mods_fill_installed();
    gtk_widget_show_all(d);
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

static void delete_instance_dialog(GtkWidget*) {
    int idx = selected_instance();
    if (idx < 0) { log_line("Pick an instance to delete. The shared default install cannot be deleted from here."); return; }
    Instance inst = insts[idx];
    GtkWidget* d = gtk_dialog_new_with_buttons("Delete instance", nullptr, GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Delete", GTK_RESPONSE_ACCEPT, nullptr);
    gtk_widget_set_name(gtk_dialog_get_widget_for_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT), "delete-button");
    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 14);
    gtk_box_set_spacing(GTK_BOX(box), 10);
    std::string where = game_folder(inst).string();
    GtkWidget* msg = gtk_label_new(("Delete \"" + inst.name + "\" (" + inst.minecraft + ", " + inst.loader + ")?\nIts settings and everything in\n" + inst.dir.string() + "\nare removed. This cannot be undone.").c_str());
    gtk_label_set_xalign(GTK_LABEL(msg), 0);
    gtk_label_set_selectable(GTK_LABEL(msg), TRUE);
    gtk_box_pack_start(GTK_BOX(box), msg, FALSE, FALSE, 0);
    GtkWidget* files = nullptr;
    if (!inst.game_dir.empty()) {
        files = gtk_check_button_new_with_label(("Also delete its game folder (mods, saves, screenshots):\n" + where).c_str());
        gtk_box_pack_start(GTK_BOX(box), files, FALSE, FALSE, 0);
    }
    GtkWidget* ver = nullptr;
    if (inst.loader != "vanilla" && inst.version != inst.minecraft) {
        ver = gtk_check_button_new_with_label(("Also remove its loader profile (" + inst.version + ") if no other instance uses it").c_str());
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ver), TRUE);
        gtk_box_pack_start(GTK_BOX(box), ver, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(d);
    bool go = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT;
    bool df = files && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(files)), dv = ver && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ver));
    gtk_widget_destroy(d);
    if (!go) return;
    std::vector<std::string> cmd = {app.cli.string(), "instance", "delete", inst.name};
    if (df) cmd.push_back("--delete-files");
    if (dv) cmd.push_back("--delete-version");
    run(cmd);   // the list refreshes when this finishes
}

// A titled section: a frame with even padding, so related controls read as one group.
static GtkWidget* section(const char* title, GtkWidget* content) {
    GtkWidget* f = gtk_frame_new(title);
    gtk_container_set_border_width(GTK_CONTAINER(content), 10);
    gtk_container_add(GTK_CONTAINER(f), content);
    return f;
}

// Rows of "label | control(s)": labels line up in one column, the control column takes the spare width.
static GtkWidget* form_grid() {
    GtkWidget* g = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(g), 8);
    gtk_grid_set_row_spacing(GTK_GRID(g), 8);
    return g;
}
static void form_row(GtkWidget* grid, int row, const char* label, GtkWidget* control, GtkWidget* extra = nullptr, GtkWidget* extra2 = nullptr) {
    GtkWidget* l = gtk_label_new(label);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    gtk_widget_set_hexpand(control, TRUE);
    gtk_grid_attach(GTK_GRID(grid), control, 1, row, 1, 1);
    if (extra) gtk_grid_attach(GTK_GRID(grid), extra, 2, row, 1, 1);
    if (extra2) gtk_grid_attach(GTK_GRID(grid), extra2, 3, row, 1, 1);
}

static void open_packs(GtkWidget*) { open_folder("resourcepacks"); }


// ---- options profiles: values written into options.txt just before the game starts
static fs::path current_game_dir() {
    int i = selected_instance();
    return i >= 0 ? game_folder(insts[i]) : minecraft_dir();
}

static void on_profile_changed(GtkComboBox* b, gpointer) {   // remember the choice for the selected install
    int a = gtk_combo_box_get_active(b);
    std::string name = a > 0 ? entry_value(GTK_WIDGET(b)) : "";
    std::string err;
    int i = selected_instance();
    if (i >= 0) {
        insts[i].jvm.options_profile = name;
        if (!save_instance(insts[i], err)) log_line("Could not remember the profile: " + err);
    } else {
        Settings s = load_settings();
        s.options_profile = name;
        if (!save_settings(s, err)) log_line("Could not remember the profile: " + err);
    }
}

static void refresh_profile_combo() {
    if (!app.profCombo) return;
    int i = selected_instance();
    std::string want = i >= 0 ? insts[i].jvm.options_profile : load_settings().options_profile;
    g_signal_handlers_block_by_func(app.profCombo, reinterpret_cast<gpointer>(on_profile_changed), nullptr);
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(app.profCombo));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.profCombo), "(none)");
    int active = 0, k = 1;
    for (auto& n : list_profiles()) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.profCombo), n.c_str());
        if (n == want) active = k;
        ++k;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.profCombo), active);
    g_signal_handlers_unblock_by_func(app.profCombo, reinterpret_cast<gpointer>(on_profile_changed), nullptr);
}

static std::string lower_text(std::string s) {
    for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

// Does a key/value pair pass the search text and category chosen in the editor? catIdx 0 = all categories.
static bool option_matches(const std::string& key, const std::string& value, const std::string& query, int catIdx) {
    if (catIdx > 0 && option_category(key) != option_categories()[catIdx - 1]) return false;
    if (query.empty()) return true;
    std::string q = lower_text(query);
    return lower_text(key).find(q) != std::string::npos || lower_text(value).find(q) != std::string::npos;
}

static GtkWidget* category_combo() {
    GtkWidget* c = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), "All categories");
    for (auto& n : option_categories()) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), n.c_str());
    gtk_combo_box_set_active(GTK_COMBO_BOX(c), 0);
    return c;
}

// The editor lists every option of the selected install (from its options.txt); ticking one makes the
// profile control it. Unticked options are left alone when the profile is applied.
enum { COL_ON, COL_KEY, COL_VALUE, COL_NOW, COL_GREY };

struct ProfCtx {
    GtkWidget *dialog, *combo, *desc, *tree, *search, *cat, *onlyOn, *count;
    GtkListStore* store;            // include?, key, value, what the install's options.txt has now, greyed?
    GtkTreeModelFilter* filter;
    std::string current;            // the profile the table shows
    std::map<std::string, std::string> installOptions;   // the selected install's options.txt (debug keys left out)
};

static void prof_update_count(ProfCtx* c) {
    int total = 0, on = 0;
    GtkTreeModel* m = GTK_TREE_MODEL(c->store);
    GtkTreeIter it;
    for (gboolean ok = gtk_tree_model_get_iter_first(m, &it); ok; ok = gtk_tree_model_iter_next(m, &it)) {
        gboolean inc = FALSE;
        gtk_tree_model_get(m, &it, COL_ON, &inc, -1);
        ++total;
        if (inc) ++on;
    }
    int shown = gtk_tree_model_iter_n_children(GTK_TREE_MODEL(c->filter), nullptr);
    std::string s = std::to_string(on) + " of " + std::to_string(total) + " options included, " + std::to_string(shown) + " shown";
    gtk_label_set_text(GTK_LABEL(c->count), s.c_str());
}

static void prof_set_row(ProfCtx* c, GtkTreeIter* it, bool on, const std::string& value) {
    gtk_list_store_set(c->store, it, COL_ON, on, COL_VALUE, value.c_str(), COL_GREY, !on, -1);
}

static void prof_add_row(ProfCtx* c, const std::string& key, const std::string& value, bool on) {
    auto now = c->installOptions.find(key);
    GtkTreeIter it;
    gtk_list_store_append(c->store, &it);
    gtk_list_store_set(c->store, &it, COL_KEY, key.c_str(), COL_NOW, now == c->installOptions.end() ? "" : now->second.c_str(), -1);
    prof_set_row(c, &it, on, value);
}

static void prof_load(ProfCtx* c, const std::string& name) {
    c->current = name;
    gtk_list_store_clear(c->store);
    OptionProfile p;
    bool have = load_profile(name, p);
    gtk_entry_set_text(GTK_ENTRY(c->desc), have ? p.description.c_str() : "");

    std::set<std::string> keys;
    for (auto& [k, v] : c->installOptions) keys.insert(k);
    for (auto& [k, v] : p.options) keys.insert(k);
    std::vector<std::string> ordered(keys.begin(), keys.end());
    auto rank = [](const std::string& k) {
        auto& cats = option_categories();
        return std::find(cats.begin(), cats.end(), option_category(k)) - cats.begin();
    };
    std::stable_sort(ordered.begin(), ordered.end(), [&](const std::string& x, const std::string& y) { return rank(x) < rank(y); });
    for (auto& k : ordered) {
        auto in = p.options.find(k);
        auto now = c->installOptions.find(k);
        bool on = in != p.options.end();
        prof_add_row(c, k, on ? in->second : (now != c->installOptions.end() ? now->second : ""), on);
    }
    prof_update_count(c);
}

static void prof_commit(ProfCtx* c) {   // writes the ticked rows back to the profile file
    if (c->current.empty()) return;
    OptionProfile p;
    p.name = c->current;
    p.description = trimmed(gtk_entry_get_text(GTK_ENTRY(c->desc)));
    GtkTreeModel* m = GTK_TREE_MODEL(c->store);
    GtkTreeIter it;
    for (gboolean ok = gtk_tree_model_get_iter_first(m, &it); ok; ok = gtk_tree_model_iter_next(m, &it)) {
        gboolean on = FALSE;
        gchar *k = nullptr, *v = nullptr;
        gtk_tree_model_get(m, &it, COL_ON, &on, COL_KEY, &k, COL_VALUE, &v, -1);
        std::string key = trimmed(k ? k : "");
        if (on && !key.empty() && key != "version") p.options[key] = trimmed(v ? v : "");
        g_free(k);
        g_free(v);
    }
    std::string err;
    if (!save_profile(p, err)) log_line("Could not save profile: " + err);
}

static gboolean prof_row_visible(GtkTreeModel* m, GtkTreeIter* it, gpointer p) {
    auto* c = static_cast<ProfCtx*>(p);
    gboolean on = FALSE;
    gchar *k = nullptr, *v = nullptr;
    gtk_tree_model_get(m, it, COL_ON, &on, COL_KEY, &k, COL_VALUE, &v, -1);
    bool ok = option_matches(k ? k : "", v ? v : "", gtk_entry_get_text(GTK_ENTRY(c->search)),
                             gtk_combo_box_get_active(GTK_COMBO_BOX(c->cat)));
    if (ok && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->onlyOn)) && !on) ok = false;
    g_free(k);
    g_free(v);
    return ok;
}

static void on_prof_refilter(GtkWidget*, gpointer p) {
    auto* c = static_cast<ProfCtx*>(p);
    gtk_tree_model_filter_refilter(c->filter);
    prof_update_count(c);
}

static void prof_fill_combo(ProfCtx* c, const std::string& select) {
    g_signal_handlers_block_matched(c->combo, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, c);
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(c->combo));
    int active = 0, k = 0;
    for (auto& n : list_profiles()) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c->combo), n.c_str());
        if (n == select) active = k;
        ++k;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(c->combo), active);
    g_signal_handlers_unblock_matched(c->combo, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, c);
    prof_load(c, entry_value(c->combo));
}

static void on_prof_switch(GtkComboBox*, gpointer p) {
    auto* c = static_cast<ProfCtx*>(p);
    prof_commit(c);                          // keep edits to the profile we are leaving
    prof_load(c, entry_value(c->combo));
}

// The table shows the filter model, so paths coming from it have to be mapped back to the store.
static bool prof_child_iter(ProfCtx* c, const char* filterPath, GtkTreeIter* out) {
    GtkTreePath* fp = gtk_tree_path_new_from_string(filterPath);
    GtkTreePath* cp = gtk_tree_model_filter_convert_path_to_child_path(c->filter, fp);
    gtk_tree_path_free(fp);
    if (!cp) return false;
    bool ok = gtk_tree_model_get_iter(GTK_TREE_MODEL(c->store), out, cp);
    gtk_tree_path_free(cp);
    return ok;
}

static void on_row_toggled(GtkCellRendererToggle*, gchar* path, gpointer p) {   // tick / untick an option
    auto* c = static_cast<ProfCtx*>(p);
    GtkTreeIter it;
    if (!prof_child_iter(c, path, &it)) return;
    gboolean on = FALSE;
    gchar *v = nullptr, *now = nullptr;
    gtk_tree_model_get(GTK_TREE_MODEL(c->store), &it, COL_ON, &on, COL_VALUE, &v, COL_NOW, &now, -1);
    std::string value = trimmed(v ? v : "");
    if (!on && value.empty()) value = now ? now : "";   // a newly ticked option starts at its current value
    prof_set_row(c, &it, !on, value);
    g_free(v);
    g_free(now);
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->onlyOn))) gtk_tree_model_filter_refilter(c->filter);
    prof_update_count(c);
}

static void on_value_edited(GtkCellRendererText*, gchar* path, gchar* text, gpointer p) {   // editing a value ticks it
    auto* c = static_cast<ProfCtx*>(p);
    GtkTreeIter it;
    if (!prof_child_iter(c, path, &it)) return;
    prof_set_row(c, &it, true, text ? text : "");
    prof_update_count(c);
}

static void prof_set_shown(ProfCtx* c, bool on) {   // tick or untick everything currently shown (e.g. a whole category)
    GtkTreeModel* fm = GTK_TREE_MODEL(c->filter);
    GtkTreeIter fit;
    std::vector<GtkTreeIter> targets;
    for (gboolean ok = gtk_tree_model_get_iter_first(fm, &fit); ok; ok = gtk_tree_model_iter_next(fm, &fit)) {
        GtkTreeIter child;
        gtk_tree_model_filter_convert_iter_to_child_iter(c->filter, &child, &fit);
        targets.push_back(child);
    }
    for (auto& child : targets) {
        gchar *v = nullptr, *now = nullptr;
        gtk_tree_model_get(GTK_TREE_MODEL(c->store), &child, COL_VALUE, &v, COL_NOW, &now, -1);
        std::string value = trimmed(v ? v : "");
        if (on && value.empty()) value = now ? now : "";
        prof_set_row(c, &child, on, value);
        g_free(v);
        g_free(now);
    }
    gtk_tree_model_filter_refilter(c->filter);
    prof_update_count(c);
}
static void on_include_shown(GtkWidget*, gpointer p) { prof_set_shown(static_cast<ProfCtx*>(p), true); }
static void on_exclude_shown(GtkWidget*, gpointer p) { prof_set_shown(static_cast<ProfCtx*>(p), false); }

static void on_prof_add(GtkWidget*, gpointer p) {   // for a key that isn't in the list (a mod's option, say)
    auto* c = static_cast<ProfCtx*>(p);
    GtkWidget* d = gtk_dialog_new_with_buttons("Add a custom option", GTK_WINDOW(c->dialog), GTK_DIALOG_MODAL,
                                               "_Cancel", GTK_RESPONSE_CANCEL, "_Add", GTK_RESPONSE_ACCEPT, nullptr);
    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(GTK_BOX(box), 8);
    GtkWidget* key = gtk_entry_new();
    GtkWidget* value = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(key), "options.txt key, e.g. rawMouseInput");
    gtk_box_pack_start(GTK_BOX(box), hrow({gtk_label_new("Option"), key}), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), hrow({gtk_label_new("Value"), value}), FALSE, FALSE, 0);
    gtk_widget_show_all(d);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        std::string k = trimmed(gtk_entry_get_text(GTK_ENTRY(key))), v = trimmed(gtk_entry_get_text(GTK_ENTRY(value)));
        gtk_widget_destroy(d);
        if (k.empty() || k.find(':') != std::string::npos || k.find(' ') != std::string::npos || k == "version") {
            log_line("An option name can't be empty, contain spaces or a colon, or be \"version\".");
            return;
        }
        GtkTreeModel* m = GTK_TREE_MODEL(c->store);
        GtkTreeIter it;
        bool found = false;
        for (gboolean ok = gtk_tree_model_get_iter_first(m, &it); ok && !found; ok = gtk_tree_model_iter_next(m, &it)) {
            gchar* existing = nullptr;
            gtk_tree_model_get(m, &it, COL_KEY, &existing, -1);
            if (existing && k == existing) { prof_set_row(c, &it, true, v); found = true; }
            g_free(existing);
        }
        if (!found) prof_add_row(c, k, v, true);
        on_prof_refilter(nullptr, c);
        return;
    }
    gtk_widget_destroy(d);
}

static void on_prof_new(GtkWidget*, gpointer p) {
    auto* c = static_cast<ProfCtx*>(p);
    GtkWidget* d = gtk_dialog_new_with_buttons("New options profile", GTK_WINDOW(c->dialog), GTK_DIALOG_MODAL,
                                               "_Cancel", GTK_RESPONSE_CANCEL, "_Create", GTK_RESPONSE_ACCEPT, nullptr);
    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(GTK_BOX(box), 8);
    GtkWidget* name = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(name), "e.g. Streaming");
    GtkWidget* from = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(from), "An empty profile");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(from), "All of my current options.txt (selected install)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(from), "A copy of the profile shown");
    gtk_combo_box_set_active(GTK_COMBO_BOX(from), 0);
    GtkWidget* tip = gtk_label_new("Tip: start empty, then tick the options you want this profile to control.\n"
                                   "Copying everything includes all key bindings and chat settings.");
    gtk_label_set_xalign(GTK_LABEL(tip), 0);
    gtk_box_pack_start(GTK_BOX(box), hrow({gtk_label_new("Name"), name}), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), hrow({gtk_label_new("Start from"), from}), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), tip, FALSE, FALSE, 0);
    gtk_widget_show_all(d);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        std::string n = trimmed(gtk_entry_get_text(GTK_ENTRY(name)));
        int mode = gtk_combo_box_get_active(GTK_COMBO_BOX(from));
        gtk_widget_destroy(d);
        OptionProfile np, exists;
        np.name = n;
        if (load_profile(n, exists)) { log_line("A profile named \"" + n + "\" already exists."); return; }
        if (mode == 1) np.options = capture_options(current_game_dir());
        if (mode == 2) { prof_commit(c); OptionProfile src; if (load_profile(c->current, src)) { np.options = src.options; np.description = src.description; } }
        std::string err;
        if (!save_profile(np, err)) { log_line("Could not create the profile: " + err); return; }
        prof_commit(c);
        prof_fill_combo(c, n);
        return;
    }
    gtk_widget_destroy(d);
}

static void on_prof_delete(GtkWidget*, gpointer p) {
    auto* c = static_cast<ProfCtx*>(p);
    if (c->current.empty()) return;
    GtkWidget* m = gtk_message_dialog_new(GTK_WINDOW(c->dialog), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO,
                                          "Delete the profile \"%s\"?", c->current.c_str());
    bool yes = gtk_dialog_run(GTK_DIALOG(m)) == GTK_RESPONSE_YES;
    gtk_widget_destroy(m);
    if (!yes) return;
    std::string err;
    if (!delete_profile(c->current, err)) { log_line("Could not delete: " + err); return; }
    c->current.clear();
    prof_fill_combo(c, "");
}

static void edit_profiles(GtkWidget*) {
    ProfCtx ctx;
    ctx.installOptions = capture_options(current_game_dir());
    if (ctx.installOptions.empty() && selected_instance() >= 0)   // a fresh instance has no options.txt yet: list what ITS version has
        for (auto& o : option_catalog(version_ctx(insts[selected_instance()].minecraft))) ctx.installOptions[o.key] = o.def;
    ctx.dialog = gtk_dialog_new_with_buttons("Options profiles", nullptr, GTK_DIALOG_MODAL,
                                             "Apply to selected install now", 1, "_Close", GTK_RESPONSE_CLOSE, nullptr);
    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(ctx.dialog));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(GTK_BOX(box), 8);

    ctx.combo = gtk_combo_box_text_new();
    ctx.desc = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ctx.desc), "what this profile is for");
    gtk_widget_set_hexpand(ctx.desc, TRUE);
    gtk_entry_set_width_chars(GTK_ENTRY(ctx.desc), 40);
    GtkWidget* bNew = gtk_button_new_with_label("New...");
    GtkWidget* bDel = gtk_button_new_with_label("Delete");
    gtk_box_pack_start(GTK_BOX(box), hrow({gtk_label_new("Profile"), ctx.combo, bNew, bDel}), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), hrow({gtk_label_new("About"), ctx.desc}), FALSE, FALSE, 0);

    ctx.search = gtk_search_entry_new();
    gtk_widget_set_hexpand(ctx.search, TRUE);
    ctx.cat = category_combo();
    ctx.onlyOn = gtk_check_button_new_with_label("Only ticked");
    gtk_box_pack_start(GTK_BOX(box), hrow({gtk_label_new("Show"), ctx.cat, ctx.search, ctx.onlyOn}), FALSE, FALSE, 0);

    ctx.store = gtk_list_store_new(5, G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN);
    ctx.filter = GTK_TREE_MODEL_FILTER(gtk_tree_model_filter_new(GTK_TREE_MODEL(ctx.store), nullptr));
    gtk_tree_model_filter_set_visible_func(ctx.filter, prof_row_visible, &ctx, nullptr);
    ctx.tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(ctx.filter));
    gtk_tree_view_set_search_column(GTK_TREE_VIEW(ctx.tree), COL_KEY);

    GtkCellRenderer* tog = gtk_cell_renderer_toggle_new();
    g_signal_connect(tog, "toggled", G_CALLBACK(on_row_toggled), &ctx);
    gtk_tree_view_append_column(GTK_TREE_VIEW(ctx.tree), gtk_tree_view_column_new_with_attributes("Use", tog, "active", COL_ON, nullptr));
    struct Col { const char* title; int col; bool edit; int width; };
    for (Col c : {Col{"Option (options.txt key)", COL_KEY, false, 230}, Col{"Value in this profile", COL_VALUE, true, 190},
                  Col{"Now in options.txt", COL_NOW, false, 170}}) {
        GtkCellRenderer* r = gtk_cell_renderer_text_new();
        g_object_set(r, "foreground", "#8a8a8a", nullptr);
        if (c.edit) {
            g_object_set(r, "editable", TRUE, nullptr);
            g_signal_connect(r, "edited", G_CALLBACK(on_value_edited), &ctx);
        }
        GtkTreeViewColumn* column = c.col == COL_NOW
            ? gtk_tree_view_column_new_with_attributes(c.title, r, "text", c.col, nullptr)
            : gtk_tree_view_column_new_with_attributes(c.title, r, "text", c.col, "foreground-set", COL_GREY, nullptr);
        if (c.col == COL_NOW) g_object_set(r, "foreground-set", TRUE, nullptr);
        gtk_tree_view_column_set_min_width(column, c.width);
        gtk_tree_view_column_set_resizable(column, TRUE);
        gtk_tree_view_append_column(GTK_TREE_VIEW(ctx.tree), column);
    }
    GtkWidget* sw = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_widget_set_size_request(sw, 660, 320);
    gtk_container_add(GTK_CONTAINER(sw), ctx.tree);
    gtk_box_pack_start(GTK_BOX(box), sw, TRUE, TRUE, 0);

    GtkWidget* bOn = gtk_button_new_with_label("Tick all shown");
    GtkWidget* bOff = gtk_button_new_with_label("Untick all shown");
    GtkWidget* bAdd = gtk_button_new_with_label("Add custom option...");
    ctx.count = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(box), hrow({bOn, bOff, bAdd}), FALSE, FALSE, 0);
    gtk_label_set_xalign(GTK_LABEL(ctx.count), 0);
    gtk_box_pack_start(GTK_BOX(box), ctx.count, FALSE, FALSE, 0);

    GtkWidget* help = gtk_label_new(
        "Tick an option to make this profile control it; unticked options are left as they are in options.txt. Click a value to edit "
        "it (that ticks it too). Pick a category above to work on Music & Sounds, Online, Controls, Chat and the rest, and use Tick all "
        "shown for a whole group. Text values keep their quotes, as in the file. Debug options are left out. Your original options.txt "
        "is kept as options.txt.mcl-backup the first time a profile changes it.");
    gtk_label_set_xalign(GTK_LABEL(help), 0);
    gtk_label_set_line_wrap(GTK_LABEL(help), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(help), 88);
    gtk_box_pack_start(GTK_BOX(box), help, FALSE, FALSE, 0);

    g_signal_connect(ctx.combo, "changed", G_CALLBACK(on_prof_switch), &ctx);
    g_signal_connect(ctx.search, "search-changed", G_CALLBACK(on_prof_refilter), &ctx);
    g_signal_connect(ctx.cat, "changed", G_CALLBACK(on_prof_refilter), &ctx);
    g_signal_connect(ctx.onlyOn, "toggled", G_CALLBACK(on_prof_refilter), &ctx);
    g_signal_connect(bNew, "clicked", G_CALLBACK(on_prof_new), &ctx);
    g_signal_connect(bDel, "clicked", G_CALLBACK(on_prof_delete), &ctx);
    g_signal_connect(bOn, "clicked", G_CALLBACK(on_include_shown), &ctx);
    g_signal_connect(bOff, "clicked", G_CALLBACK(on_exclude_shown), &ctx);
    g_signal_connect(bAdd, "clicked", G_CALLBACK(on_prof_add), &ctx);

    int i = selected_instance();
    prof_fill_combo(&ctx, i >= 0 ? insts[i].jvm.options_profile : load_settings().options_profile);
    gtk_widget_show_all(ctx.dialog);

    for (;;) {
        int resp = gtk_dialog_run(GTK_DIALOG(ctx.dialog));
        if (resp != 1) break;
        prof_commit(&ctx);
        OptionProfile p;
        int changed = 0;
        std::string err;
        std::vector<std::string> report;
        if (!load_profile(ctx.current, p)) log_line("Choose a profile first.");
        else if (VersionCtx av = selected_instance() >= 0 ? version_ctx(insts[selected_instance()].minecraft) : VersionCtx();
                 !apply_profile(p, current_game_dir(), changed, err, &report, 0, av.id.empty() ? nullptr : &av)) log_line("Could not apply: " + err);
        else {
            log_line("Applied \"" + p.name + "\": " + std::to_string(changed) + " change(s) to " + (current_game_dir() / "options.txt").string());
            for (size_t k = 0; k < report.size() && k < 25; ++k) log_line("  " + report[k]);
        }
    }
    prof_commit(&ctx);
    gtk_widget_destroy(ctx.dialog);
    g_object_unref(ctx.filter);
    g_object_unref(ctx.store);
    refresh_profile_combo();
}

static GtkWidget* browse_button(GtkWidget* entry, bool folder);

// ---- New instance: a filterable version table, a loader with its own build list, group and game folder
struct NewInst {
    GtkListStore* store;
    GtkTreeModel* filter;
    GtkWidget *tree, *search, *chk[4], *loader[5], *loaderVer, *status;
};
static const char* NEW_TYPE_KEYS[] = {"release", "snapshot", "old_beta", "old_alpha"};
static const char* NEW_LOADERS[] = {"vanilla", "fabric", "quilt", "forge", "neoforge"};
static NewInst newc;   // the open dialog's widgets (it is modal, so there is only one)

static GtkWidget* fill_row(GtkWidget* row, GtkWidget* w) {   // let one widget in a row take the spare width
    gtk_box_set_child_packing(GTK_BOX(row), w, TRUE, TRUE, 0, GTK_PACK_START);
    return row;
}

static void new_fill_store(NewInst* c) {
    gtk_list_store_clear(c->store);
    auto add = [&](const std::string& id, const std::string& when, const std::string& type) {
        GtkTreeIter it;
        gtk_list_store_append(c->store, &it);
        gtk_list_store_set(c->store, &it, 0, id.c_str(), 1, when.substr(0, 10).c_str(), 2, type.c_str(), -1);
    };
    std::set<std::string> seen;
    for (auto& [id, type] : allVersions)
        if (seen.insert(id).second) add(id, allReleased.count(id) ? allReleased[id] : "", type);
    if (allVersions.empty())   // offline: only what is already on disk
        for (auto& v : installed_details())
            if (v.kind == "vanilla" && seen.insert(v.id).second) add(v.id, v.release_time, "release");
}

static gboolean new_visible(GtkTreeModel* m, GtkTreeIter* it, gpointer p) {
    auto* c = static_cast<NewInst*>(p);
    gchar *id = nullptr, *type = nullptr;
    gtk_tree_model_get(m, it, 0, &id, 2, &type, -1);
    bool ok = false;
    for (int k = 0; k < 4; ++k)
        if (type && std::string(type) == NEW_TYPE_KEYS[k] && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->chk[k]))) ok = true;
    std::string q = gtk_entry_get_text(GTK_ENTRY(c->search)), name = id ? id : "";
    for (auto& ch : q) ch = std::tolower(static_cast<unsigned char>(ch));
    for (auto& ch : name) ch = std::tolower(static_cast<unsigned char>(ch));
    if (ok && !q.empty() && name.find(q) == std::string::npos) ok = false;
    g_free(id);
    g_free(type);
    return ok;
}

static std::string new_selected_mc(NewInst* c) {
    GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(c->tree));
    GtkTreeModel* m = nullptr;
    GtkTreeIter it;
    if (!gtk_tree_selection_get_selected(sel, &m, &it)) return "";
    gchar* id = nullptr;
    gtk_tree_model_get(m, &it, 0, &id, -1);
    std::string out = id ? id : "";
    g_free(id);
    return out;
}

static int new_loader_index(NewInst* c) {
    for (int k = 0; k < 5; ++k) if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->loader[k]))) return k;
    return 0;
}

static void new_reset_loader_versions(NewInst* c) {   // a list loaded for another game version or loader would be wrong
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(c->loaderVer));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c->loaderVer), "Latest stable (default)");
    gtk_combo_box_set_active(GTK_COMBO_BOX(c->loaderVer), 0);
    gtk_widget_set_sensitive(c->loaderVer, new_loader_index(c) > 0);
}

static void new_refilter(NewInst* c) {
    gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(c->filter));
    GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(c->tree));
    GtkTreeIter it;
    if (!gtk_tree_selection_get_selected(sel, nullptr, &it) && gtk_tree_model_get_iter_first(c->filter, &it))
        gtk_tree_selection_select_iter(sel, &it);   // keep the choice if it is still listed, else the newest
    new_reset_loader_versions(c);
}

static void new_on_refresh(GtkButton*, gpointer) {
        std::string body, err;
        gtk_label_set_text(GTK_LABEL(newc.status), "Fetching the version list...");
        while (gtk_events_pending()) gtk_main_iteration();
        json m = http_get_string("https://piston-meta.mojang.com/mc/game/version_manifest_v2.json", body, err) ? json::parse(body, nullptr, false) : json();
        if (!m.is_object() || !m.contains("versions")) { gtk_label_set_text(GTK_LABEL(newc.status), ("Could not refresh: " + err).c_str()); return; }
        allVersions.clear();
        allReleased.clear();
        for (auto& x : m["versions"]) { allVersions.push_back({x["id"], x.value("type", "release")}); allReleased[x["id"]] = x.value("releaseTime", ""); }
        new_fill_store(&newc);
        new_refilter(&newc);
        gtk_label_set_text(GTK_LABEL(newc.status), "");
}

static void new_on_load_list(GtkButton*, gpointer) {
        int li = new_loader_index(&newc);
        std::string mc = new_selected_mc(&newc), err;
        if (li == 0 || mc.empty()) { gtk_label_set_text(GTK_LABEL(newc.status), "Pick a version and a loader first."); return; }
        gtk_label_set_text(GTK_LABEL(newc.status), "Loading builds...");
        while (gtk_events_pending()) gtk_main_iteration();
        auto vs = list_loader_versions(NEW_LOADERS[li], mc, err);
        if (vs.empty()) { gtk_label_set_text(GTK_LABEL(newc.status), err.c_str()); return; }
        new_reset_loader_versions(&newc);
        for (auto& v : vs) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(newc.loaderVer), v.c_str());
        gtk_label_set_text(GTK_LABEL(newc.status), (std::to_string(vs.size()) + " builds for " + mc).c_str());
}

static void new_instance(GtkWidget*) {
    GtkWidget* d = gtk_dialog_new_with_buttons("New instance", nullptr, GTK_DIALOG_MODAL,
                                               "_Cancel", GTK_RESPONSE_CANCEL, "_Create", GTK_RESPONSE_ACCEPT, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(d), 700, 760);
    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(GTK_BOX(box), 8);

    GtkWidget* name = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(name), "e.g. Fabric 26.4");
    gtk_widget_set_hexpand(name, TRUE);
    GtkWidget* group = gtk_combo_box_text_new_with_entry();
    gtk_entry_set_placeholder_text(GTK_ENTRY(gtk_bin_get_child(GTK_BIN(group))), "No group");
    std::set<std::string> groups;
    for (auto& i : list_instances()) if (!i.group.empty() && groups.insert(i.group).second) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(group), i.group.c_str());
    gtk_box_pack_start(GTK_BOX(box), fill_row(hrow({gtk_label_new("Name"), name}), name), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), fill_row(hrow({gtk_label_new("Group"), group}), group), FALSE, FALSE, 0);

    // Version table with release dates, type filters and search, like a launcher's version picker
    newc = NewInst{};   // one dialog is open at a time
    newc.store = gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    newc.filter = gtk_tree_model_filter_new(GTK_TREE_MODEL(newc.store), nullptr);
    gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(newc.filter), new_visible, &newc, nullptr);
    newc.tree = gtk_tree_view_new_with_model(newc.filter);
    const char* cols[] = {"Version", "Released", "Type"};
    for (int k = 0; k < 3; ++k)
        gtk_tree_view_append_column(GTK_TREE_VIEW(newc.tree), gtk_tree_view_column_new_with_attributes(cols[k], gtk_cell_renderer_text_new(), "text", k, nullptr));
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(scroll), newc.tree);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_widget_set_size_request(scroll, -1, 240);

    const char* chkLabels[] = {"Releases", "Snapshots", "Old beta", "Old alpha"};
    GtkWidget* filters = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_pack_start(GTK_BOX(filters), gtk_label_new("Filter"), FALSE, FALSE, 0);
    for (int k = 0; k < 4; ++k) {
        newc.chk[k] = gtk_check_button_new_with_label(chkLabels[k]);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(newc.chk[k]), k == 0);
        gtk_box_pack_start(GTK_BOX(filters), newc.chk[k], FALSE, FALSE, 0);
        g_signal_connect(newc.chk[k], "toggled", G_CALLBACK(+[](GtkToggleButton*, gpointer) { new_refilter(&newc); }), nullptr);
    }
    newc.search = gtk_search_entry_new();
    gtk_widget_set_hexpand(newc.search, TRUE);
    g_signal_connect(newc.search, "search-changed", G_CALLBACK(+[](GtkSearchEntry*, gpointer) { new_refilter(&newc); }), nullptr);
    GtkWidget* refresh = gtk_button_new_with_label("Refresh");
    g_signal_connect(refresh, "clicked", G_CALLBACK(new_on_refresh), nullptr);
    GtkWidget* left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_box_pack_start(GTK_BOX(left), scroll, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(left), fill_row(hrow({newc.search, refresh}), newc.search), FALSE, FALSE, 0);
    GtkWidget* table = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(table), left, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(table), filters, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), table, TRUE, TRUE, 0);

    // Mod loader, with the choice of a specific build
    GtkWidget* loaders = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(loaders), gtk_label_new("Mod loader"), FALSE, FALSE, 0);
    const char* loaderLabels[] = {"None", "Fabric", "Quilt", "Forge", "NeoForge"};
    for (int k = 0; k < 5; ++k) {
        newc.loader[k] = k == 0 ? gtk_radio_button_new_with_label(nullptr, loaderLabels[k])
                               : gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(newc.loader[0]), loaderLabels[k]);
        gtk_box_pack_start(GTK_BOX(loaders), newc.loader[k], FALSE, FALSE, 0);
        g_signal_connect(newc.loader[k], "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer) { if (gtk_toggle_button_get_active(b)) new_reset_loader_versions(&newc); }), nullptr);
    }
    gtk_box_pack_start(GTK_BOX(box), loaders, FALSE, FALSE, 0);
    newc.loaderVer = gtk_combo_box_text_new();
    gtk_widget_set_hexpand(newc.loaderVer, TRUE);
    GtkWidget* loadList = gtk_button_new_with_label("Load list");
    newc.status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(newc.status), 0);
    g_signal_connect(loadList, "clicked", G_CALLBACK(new_on_load_list), nullptr);
    gtk_box_pack_start(GTK_BOX(box), fill_row(hrow({gtk_label_new("Loader build"), newc.loaderVer, loadList}), newc.loaderVer), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), newc.status, FALSE, FALSE, 0);

    GtkWidget* prof = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(prof), "(none)");
    for (auto& pn : list_profiles()) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(prof), pn.c_str());
    gtk_combo_box_set_active(GTK_COMBO_BOX(prof), 0);
    GtkWidget* jvm = gtk_combo_box_text_new();
    for (auto* l : {"Default settings", "Fabric (G1 defaults, 1G)", "Vanilla performance (ZGC, 4G)"}) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(jvm), l);
    gtk_combo_box_set_active(GTK_COMBO_BOX(jvm), 0);
    gtk_box_pack_start(GTK_BOX(box), hrow({gtk_label_new("Options profile"), prof}), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), hrow({gtk_label_new("JVM preset"), jvm}), FALSE, FALSE, 0);
    GtkWidget* gdir = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(gdir), "<use the instance folder>");
    gtk_widget_set_hexpand(gdir, TRUE);
    gtk_box_pack_start(GTK_BOX(box), fill_row(hrow({gtk_label_new("Location"), gdir, browse_button(gdir, true)}), gdir), FALSE, FALSE, 0);
    GtkWidget* note = gtk_label_new("The loader is installed for you. Fabric and Quilt need Minecraft 1.14 or newer; NeoForge needs\n"
                                    "1.20.2 or newer. Forge and NeoForge run their official installer, which can take a few minutes.\n"
                                    "Each instance gets its own mods, resource packs, saves and settings.");
    gtk_label_set_xalign(GTK_LABEL(note), 0);
    gtk_box_pack_start(GTK_BOX(box), note, FALSE, FALSE, 0);

    new_fill_store(&newc);
    new_refilter(&newc);
    {   // a fresh machine, or no network: say why the table is empty instead of leaving it blank
        GtkTreeIter first;
        if (!gtk_tree_model_get_iter_first(GTK_TREE_MODEL(newc.store), &first))
            gtk_label_set_text(GTK_LABEL(newc.status), "No version list yet. Click Refresh (needs an internet connection).");
    }
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(newc.tree)), "changed", G_CALLBACK(+[](GtkTreeSelection*, gpointer) { new_reset_loader_versions(&newc); }), nullptr);
    gtk_widget_show_all(d);

    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        std::string n = trimmed(gtk_entry_get_text(GTK_ENTRY(name))), mc = new_selected_mc(&newc), gr = trimmed(entry_value(group));
        int li = new_loader_index(&newc), pa = gtk_combo_box_get_active(GTK_COMBO_BOX(prof)), ja = gtk_combo_box_get_active(GTK_COMBO_BOX(jvm));
        std::string lv = li > 0 && gtk_combo_box_get_active(GTK_COMBO_BOX(newc.loaderVer)) > 0 ? entry_value(newc.loaderVer) : "";
        std::string pv = pa > 0 ? entry_value(prof) : "", gd = trimmed(gtk_entry_get_text(GTK_ENTRY(gdir)));
        gtk_widget_destroy(d);
        if (n.empty() || mc.empty()) { log_line("Give the instance a name and pick a Minecraft version."); return; }
        std::vector<std::string> cmd = {app.cli.string(), "instance", "create", n, mc, NEW_LOADERS[li]};
        if (!lv.empty()) { cmd.push_back("--loader-version"); cmd.push_back(lv); }
        if (!gr.empty()) { cmd.push_back("--group"); cmd.push_back(gr); }
        if (pa > 0) { cmd.push_back("--profile"); cmd.push_back(pv); }
        if (!gd.empty()) { cmd.push_back("--dir"); cmd.push_back(gd); }
        if (ja == 1) { cmd.push_back("--jvm"); cmd.push_back(default_jvm_args() + " -Xmx1G"); }
        if (ja == 2) { cmd.push_back("--jvm"); cmd.push_back("-Xms2G -Xmx4G -XX:+UseCompactObjectHeaders -XX:+AlwaysPreTouch -XX:+UseStringDeduplication -XX:+UseZGC"); }
        run(cmd);   // the list refreshes when this finishes
        return;
    }
    gtk_widget_destroy(d);
}


// ---- Edit installation: game folder, resolution, Java, memory and JVM arguments in one place
struct EditCtx {
    GtkWidget *dialog, *preset, *width, *height, *java, *mem, *unit, *args;
    bool busy = false;   // set while one field updates another, so they don't loop
};
enum { UNIT_MB, UNIT_GB, UNIT_TB };

static std::string xmx_value(const std::string& args) {   // "-Xmx4G" -> "4G"; the last one wins, as in the JVM
    std::string v;
    for (auto& a : split_args(args)) if (a.rfind("-Xmx", 0) == 0) v = a.substr(4);
    return v;
}

static std::string with_xmx(const std::string& args, const std::string& value) {   // sets -Xmx<value>, replacing any existing
    std::string out;
    bool placed = false;
    auto add = [&](const std::string& a) { out += (out.empty() ? "" : " ") + a; };
    for (auto& a : split_args(args)) {
        if (a.rfind("-Xmx", 0) != 0) add(a);
        else if (!placed) { add("-Xmx" + value); placed = true; }
    }
    if (!placed) add("-Xmx" + value);
    return out;
}

static bool parse_memory(const std::string& v, long long& amount, int& unit) {   // "4G", "512m", "1T"
    size_t n = 0;
    while (n < v.size() && std::isdigit(static_cast<unsigned char>(v[n]))) ++n;
    if (n == 0 || n + 1 != v.size() || n > 9) return false;
    long long num = std::stoll(v.substr(0, n));
    switch (std::tolower(static_cast<unsigned char>(v.back()))) {
        case 't': amount = num; unit = UNIT_TB; return true;
        case 'g': amount = num; unit = UNIT_GB; return true;
        case 'm': amount = num; unit = UNIT_MB; return true;
        case 'k': amount = std::max(1LL, num / 1024); unit = UNIT_MB; return true;
    }
    return false;
}

static void sync_from_args(EditCtx* c) {   // the -Xmx in the arguments drives the memory selector
    std::string v = xmx_value(gtk_entry_get_text(GTK_ENTRY(c->args)));
    if (v.empty()) v = default_memory();   // none set: show what will be used
    long long amount;
    int unit;
    if (!parse_memory(v, amount, unit)) return;
    c->busy = true;
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->mem), static_cast<double>(amount));
    gtk_combo_box_set_active(GTK_COMBO_BOX(c->unit), unit);
    c->busy = false;
}

static void sync_from_memory(EditCtx* c) {   // the memory selector rewrites -Xmx in the arguments
    if (c->busy) return;
    static const char* suffix[] = {"M", "G", "T"};
    int u = std::max(0, gtk_combo_box_get_active(GTK_COMBO_BOX(c->unit)));
    std::string v = std::to_string(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(c->mem))) + suffix[u];
    std::string args = with_xmx(gtk_entry_get_text(GTK_ENTRY(c->args)), v);
    c->busy = true;
    gtk_entry_set_text(GTK_ENTRY(c->args), args.c_str());
    c->busy = false;
}

static void on_mem_changed(GtkWidget*, gpointer p) { sync_from_memory(static_cast<EditCtx*>(p)); }
static void on_args_changed(GtkWidget*, gpointer p) {
    auto* c = static_cast<EditCtx*>(p);
    if (!c->busy) sync_from_args(c);
}
static void on_unit_changed(GtkWidget*, gpointer p) {
    auto* c = static_cast<EditCtx*>(p);
    if (c->busy) return;
    if (gtk_combo_box_get_active(GTK_COMBO_BOX(c->unit)) == UNIT_TB) {
        GtkWidget* m = gtk_message_dialog_new(GTK_WINDOW(c->dialog), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_OK, "flexing eh?");
        gtk_dialog_run(GTK_DIALOG(m));
        gtk_widget_destroy(m);
    }
    sync_from_memory(c);
}

static void on_preset(GtkComboBox* b, gpointer p) {
    auto* c = static_cast<EditCtx*>(p);
    static const int sizes[][2] = {{0, 0}, {854, 480}, {1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}};
    int i = gtk_combo_box_get_active(b);
    if (i < 0 || i >= 7) return;
    gtk_entry_set_text(GTK_ENTRY(c->width), sizes[i][0] ? std::to_string(sizes[i][0]).c_str() : "");
    gtk_entry_set_text(GTK_ENTRY(c->height), sizes[i][1] ? std::to_string(sizes[i][1]).c_str() : "");
}

static void on_use_default_args(GtkWidget*, gpointer p) {   // default flags, keeping the chosen -Xmx
    auto* c = static_cast<EditCtx*>(p);
    std::string v = xmx_value(gtk_entry_get_text(GTK_ENTRY(c->args)));
    std::string args = default_jvm_args();
    if (!v.empty()) args = "-Xmx" + v + " " + args;
    gtk_entry_set_text(GTK_ENTRY(c->args), args.c_str());
}

static void on_browse(GtkWidget* b, gpointer) {   // writes the chosen file or folder into the entry stored on the button
    GtkWidget* entry = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(b), "entry"));
    bool folder = g_object_get_data(G_OBJECT(b), "folder") != nullptr;
    GtkWidget* d = gtk_file_chooser_dialog_new(folder ? "Choose a folder" : "Choose the java executable", nullptr,
                                               folder ? GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER : GTK_FILE_CHOOSER_ACTION_OPEN,
                                               "_Cancel", GTK_RESPONSE_CANCEL, "_Choose", GTK_RESPONSE_ACCEPT, nullptr);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        gchar* f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
        if (f) gtk_entry_set_text(GTK_ENTRY(entry), f);
        g_free(f);
    }
    gtk_widget_destroy(d);
}

static GtkWidget* browse_button(GtkWidget* entry, bool folder) {
    GtkWidget* b = gtk_button_new_with_label("Browse");
    g_object_set_data(G_OBJECT(b), "entry", entry);
    if (folder) g_object_set_data(G_OBJECT(b), "folder", GINT_TO_POINTER(1));
    g_signal_connect(b, "clicked", G_CALLBACK(on_browse), nullptr);
    return b;
}

static void edit_installation(GtkWidget*) {
    int idx = selected_instance();
    Settings s = idx >= 0 ? insts[idx].jvm : load_settings();
    std::string args = s.args;
    if (!s.memory.empty() && xmx_value(args).empty()) args = with_xmx(args, s.memory);   // an older saved layout

    EditCtx ctx;
    std::string title = idx >= 0 ? "Edit installation: " + insts[idx].name : "Edit installation: Default";
    ctx.dialog = gtk_dialog_new_with_buttons(title.c_str(), nullptr, GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL,
                                             "_Save", GTK_RESPONSE_ACCEPT, nullptr);
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 14);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(ctx.dialog))), grid, TRUE, TRUE, 0);
    auto label = [&](const char* text, int row) {
        GtkWidget* l = gtk_label_new(text);
        gtk_label_set_xalign(GTK_LABEL(l), 0);
        gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    };

    label("Version", 0);
    GtkWidget* ver = gtk_label_new(idx >= 0 ? insts[idx].version.c_str() : "chosen on the main page");
    gtk_label_set_xalign(GTK_LABEL(ver), 0);
    gtk_grid_attach(GTK_GRID(grid), ver, 1, 0, 3, 1);

    label("Game directory", 1);
    GtkWidget* gameDir = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(gameDir), 30);
    gtk_widget_set_hexpand(gameDir, TRUE);
    if (idx >= 0) {
        gtk_entry_set_text(GTK_ENTRY(gameDir), insts[idx].game_dir.c_str());
        gtk_entry_set_placeholder_text(GTK_ENTRY(gameDir), ("<use the instance folder> " + insts[idx].dir.string()).c_str());
    } else {
        gtk_entry_set_text(GTK_ENTRY(gameDir), minecraft_dir().c_str());
        gtk_widget_set_sensitive(gameDir, FALSE);   // the shared default always runs in ~/.minecraft
    }
    gtk_grid_attach(GTK_GRID(grid), gameDir, 1, 1, 2, 1);
    GtkWidget* gameBrowse = browse_button(gameDir, true);
    gtk_widget_set_sensitive(gameBrowse, idx >= 0);
    gtk_grid_attach(GTK_GRID(grid), gameBrowse, 3, 1, 1, 1);

    label("Resolution", 2);
    ctx.preset = gtk_combo_box_text_new();
    for (auto* l : {"Auto", "854 x 480", "1280 x 720", "1600 x 900", "1920 x 1080", "2560 x 1440", "3840 x 2160"})
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx.preset), l);
    ctx.width = gtk_entry_new();
    ctx.height = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(ctx.width), 7);
    gtk_entry_set_width_chars(GTK_ENTRY(ctx.height), 7);
    gtk_entry_set_placeholder_text(GTK_ENTRY(ctx.width), "auto");
    gtk_entry_set_placeholder_text(GTK_ENTRY(ctx.height), "auto");
    if (s.width > 0 && s.height > 0) {
        gtk_entry_set_text(GTK_ENTRY(ctx.width), std::to_string(s.width).c_str());
        gtk_entry_set_text(GTK_ENTRY(ctx.height), std::to_string(s.height).c_str());
    }
    {
        static const int sizes[][2] = {{0, 0}, {854, 480}, {1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}};
        int sel = 0;
        for (int k = 0; k < 7; ++k) if (sizes[k][0] == s.width && sizes[k][1] == s.height) sel = k;
        gtk_combo_box_set_active(GTK_COMBO_BOX(ctx.preset), sel);
    }
    GtkWidget* sizeRow = hrow({ctx.preset, ctx.width, gtk_label_new("x"), ctx.height});
    gtk_grid_attach(GTK_GRID(grid), sizeRow, 1, 2, 3, 1);
    g_signal_connect(ctx.preset, "changed", G_CALLBACK(on_preset), &ctx);

    label("Java executable", 3);
    ctx.java = gtk_combo_box_text_new_with_entry();
    GtkWidget* javaEntry = gtk_bin_get_child(GTK_BIN(ctx.java));
    for (auto& j : detect_javas()) {
        std::string row = j.path + "  [" + j.version + " " + j.source + "]";
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx.java), row.c_str());
    }
    gtk_entry_set_text(GTK_ENTRY(javaEntry), s.java.c_str());
    gtk_entry_set_placeholder_text(GTK_ENTRY(javaEntry), "<use Mojang's Java runtime for the version>");
    gtk_entry_set_width_chars(GTK_ENTRY(javaEntry), 30);
    gtk_widget_set_hexpand(ctx.java, TRUE);
    gtk_grid_attach(GTK_GRID(grid), ctx.java, 1, 3, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), browse_button(javaEntry, false), 3, 3, 1, 1);

    label("Memory", 4);
    ctx.mem = gtk_spin_button_new_with_range(1, 1048576, 1);
    ctx.unit = gtk_combo_box_text_new();
    for (auto* u : {"MB", "GB", "TB"}) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx.unit), u);
    gtk_combo_box_set_active(GTK_COMBO_BOX(ctx.unit), UNIT_GB);
    GtkWidget* memHint = gtk_label_new("sets -Xmx in the arguments below");
    gtk_label_set_xalign(GTK_LABEL(memHint), 0);
    gtk_grid_attach(GTK_GRID(grid), hrow({ctx.mem, ctx.unit, memHint}), 1, 4, 3, 1);

    label("JVM arguments", 5);
    ctx.args = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(ctx.args), args.c_str());
    gtk_entry_set_placeholder_text(GTK_ENTRY(ctx.args), default_jvm_args().c_str());
    gtk_entry_set_width_chars(GTK_ENTRY(ctx.args), 40);
    gtk_widget_set_hexpand(ctx.args, TRUE);
    gtk_grid_attach(GTK_GRID(grid), ctx.args, 1, 5, 3, 1);

    RamInfo ram = detect_ram();
    char info[600];
    std::snprintf(info, sizeof info,
                  "RAM: %.1f GB installed, %.1f GB free now. Default max heap: %s (25%% of installed).\n%s",
                  ram.total_mb / 1024.0, ram.available_mb / 1024.0, default_memory().c_str(),
                  idx >= 0 ? "Empty fields use the Default settings." : "These are the settings every instance inherits.");
    GtkWidget* infoLabel = gtk_label_new(info);
    gtk_label_set_xalign(GTK_LABEL(infoLabel), 0);
    gtk_label_set_line_wrap(GTK_LABEL(infoLabel), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(infoLabel), 60);
    GtkWidget* useDefault = gtk_button_new_with_label("Use default arguments");
    g_signal_connect(useDefault, "clicked", G_CALLBACK(on_use_default_args), &ctx);
    gtk_grid_attach(GTK_GRID(grid), infoLabel, 1, 6, 3, 1);
    gtk_grid_attach(GTK_GRID(grid), useDefault, 1, 7, 1, 1);

    sync_from_args(&ctx);   // show the current -Xmx (or the default) in the memory selector
    g_signal_connect(ctx.mem, "value-changed", G_CALLBACK(on_mem_changed), &ctx);
    g_signal_connect(ctx.unit, "changed", G_CALLBACK(on_unit_changed), &ctx);
    g_signal_connect(ctx.args, "changed", G_CALLBACK(on_args_changed), &ctx);
    gtk_widget_set_size_request(ctx.dialog, 640, -1);
    gtk_widget_show_all(ctx.dialog);

    if (gtk_dialog_run(GTK_DIALOG(ctx.dialog)) == GTK_RESPONSE_ACCEPT) {
        Settings n;
        n.options_profile = s.options_profile;   // chosen on the main page, not in this dialog
        n.java = entry_value(ctx.java);
        if (size_t cut = n.java.find("  ["); cut != std::string::npos) n.java.resize(cut);   // "<path>  [21 system]" rows
        n.java = trimmed(n.java);
        n.args = trimmed(gtk_entry_get_text(GTK_ENTRY(ctx.args)));   // -Xmx lives here now
        n.width = std::atoi(gtk_entry_get_text(GTK_ENTRY(ctx.width)));
        n.height = std::atoi(gtk_entry_get_text(GTK_ENTRY(ctx.height)));
        std::string gd = trimmed(gtk_entry_get_text(GTK_ENTRY(gameDir)));
        gtk_widget_destroy(ctx.dialog);
        if ((n.width > 0) != (n.height > 0)) { log_line("Resolution: set both width and height, or leave both empty."); return; }
        if (n.width < 0 || n.height < 0) n.width = n.height = 0;
        std::string err;
        if (idx >= 0) {
            insts[idx].jvm = n;
            insts[idx].game_dir = (gd.empty() || fs::path(gd) == insts[idx].dir) ? "" : gd;
            if (!save_instance(insts[idx], err)) { log_line("Could not save: " + err); return; }
        } else if (!save_settings(n, err)) { log_line("Could not save: " + err); return; }
        log_line("Installation settings saved.");
        return;
    }
    gtk_widget_destroy(ctx.dialog);
}

int main(int argc, char** argv) {
    migrate_app_data();   // pick up folders from before the rename
    curl_global_init(CURL_GLOBAL_DEFAULT);
    gtk_init(&argc, &argv);
    std::error_code ec;
    app.cli = fs::read_symlink("/proc/self/exe", ec).parent_path() / "nyxstrel-launchpad";

    GtkWidget* win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Nyxstrel LaunchPad");
    gtk_window_set_default_size(GTK_WINDOW(win), 680, 560);
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), nullptr);

    // Java page
    app.javaVer = gtk_combo_box_text_new_with_entry();
    app.typeFilter = gtk_combo_box_text_new();
    for (auto* l : TYPE_LABELS) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.typeFilter), l);
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.typeFilter), 0);
    g_signal_connect(app.typeFilter, "changed", G_CALLBACK(on_type_filter), nullptr);
    repopulate_versions();                          // "latest" + what's on disk; Mojang's full list joins once loaded
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.javaVer), 0);
    app.instCombo = gtk_combo_box_text_new();
    g_signal_connect(app.instCombo, "changed", G_CALLBACK(on_instance_changed), nullptr);
    GtkWidget* jp = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget* ig = form_grid();
    form_row(ig, 0, "Instance", app.instCombo, button("New...", G_CALLBACK(new_instance)), button("Edit...", G_CALLBACK(edit_installation)));
    gtk_grid_attach(GTK_GRID(ig), button("Delete...", G_CALLBACK(delete_instance_dialog)), 4, 0, 1, 1);
    form_row(ig, 1, "Version", app.javaVer, gtk_label_new("Show"), app.typeFilter);
    gtk_box_pack_start(GTK_BOX(jp), section("Instance", ig), FALSE, FALSE, 0);

    GtkWidget* pg = form_grid();
    app.profCombo = gtk_combo_box_text_new();
    g_signal_connect(app.profCombo, "changed", G_CALLBACK(on_profile_changed), nullptr);
    form_row(pg, 0, "Options profile", app.profCombo, button("Edit profiles...", G_CALLBACK(edit_profiles)));
    GtkWidget* tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    for (GtkWidget* b : {button("Manage mods...", G_CALLBACK(manage_mods)), button("Mods folder", G_CALLBACK(open_mods)),
                         button("Resource packs", G_CALLBACK(open_packs)), button("Detect Java", G_CALLBACK(java_installs))})
        gtk_box_pack_start(GTK_BOX(tools), b, FALSE, FALSE, 0);
    gtk_grid_attach(GTK_GRID(pg), tools, 0, 1, 3, 1);
    gtk_box_pack_start(GTK_BOX(jp), section("Game", pg), FALSE, FALSE, 0);

    GtkWidget* play = gtk_button_new_with_label("Play");
    app.buttons.push_back(play);
    g_signal_connect(play, "clicked", G_CALLBACK(java_play), nullptr);
    gtk_style_context_add_class(gtk_widget_get_style_context(play), "suggested-action");
    GtkWidget* acct = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(acct), button("Log in", G_CALLBACK(java_login)), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(acct), button("Check account", G_CALLBACK(java_auth)), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(acct), button("Skins & capes...", G_CALLBACK(manage_skins)), FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(acct), play, FALSE, FALSE, 0);
    gtk_widget_set_size_request(play, 140, -1);
    gtk_box_pack_start(GTK_BOX(jp), section("Account", acct), FALSE, FALSE, 0);

    // Bedrock page
    app.bedVer = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app.bedVer), "e.g. 1.26.50.4");
    GtkWidget* bp = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget* nat = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget* natNote = gtk_label_new("Open-source client. The game comes from Google Play or your own APK.");
    gtk_label_set_xalign(GTK_LABEL(natNote), 0);
    gtk_box_pack_start(GTK_BOX(nat), natNote, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(nat), hrow({button("Build client", G_CALLBACK(nat_build)),
                                           button("Import APK...", G_CALLBACK(nat_import)),
                                           button("Google sign-in...", G_CALLBACK(nat_signin)),
                                           button("Download from Google Play", G_CALLBACK(nat_download))}), FALSE, FALSE, 0);
    GtkWidget* natRow = hrow({button("Mods folder", G_CALLBACK(nat_mods_folder)),
                              button("Add mod...", G_CALLBACK(nat_mod_add)),
                              button("Manage mods...", G_CALLBACK(nat_mods_manage))});
    GtkWidget* natPlay = button("Play native", G_CALLBACK(nat_play));
    gtk_style_context_add_class(gtk_widget_get_style_context(natPlay), "suggested-action");
    gtk_widget_set_size_request(natPlay, 140, -1);
    gtk_box_pack_end(GTK_BOX(natRow), natPlay, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(nat), natRow, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bp), section("Native client", nat), FALSE, FALSE, 0);

    GtkWidget* winBuild = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gchar* found = g_find_program_in_path(BOL);
    GtkWidget* bolNote = gtk_label_new(found ? "Runs through the BedrockOnLinux tool (found on PATH)."
                                             : "BedrockOnLinux is not installed - these buttons will fail until it is.");
    gtk_label_set_xalign(GTK_LABEL(bolNote), 0);
    g_free(found);
    gtk_box_pack_start(GTK_BOX(winBuild), bolNote, FALSE, FALSE, 0);
    GtkWidget* wg = form_grid();
    form_row(wg, 0, "Version", app.bedVer);
    gtk_box_pack_start(GTK_BOX(winBuild), wg, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(winBuild), hrow({button("Versions", G_CALLBACK(bed_versions)),
                                           button("Install version", G_CALLBACK(bed_setup)),
                                           button("Log in", G_CALLBACK(bed_login)),
                                           button("Doctor", G_CALLBACK(bed_doctor)),
                                           button("Play", G_CALLBACK(bed_play))}), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bp), section("Windows build", winBuild), FALSE, FALSE, 0);

    // Horizon page
    GtkWidget* hp = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    app.horizonVer = gtk_combo_box_text_new_with_entry();
    repopulate_horizon_versions();
    GtkWidget* hg = form_grid();
    form_row(hg, 0, "Version", app.horizonVer, button("Refresh", G_CALLBACK(horizon_refresh)));
    gtk_box_pack_start(GTK_BOX(hp), section("Release (horizon-rust/horizon)", hg), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hp), hrow({button("Play Horizon", G_CALLBACK(horizon_play)),
                                          button("Check updates", G_CALLBACK(horizon_check)),
                                          button("Update & Play", G_CALLBACK(horizon_update))}), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hp), gtk_label_new("Rust rewrite of Minecraft: Java Edition. Pick a release from horizon-rust/horizon; Play downloads it on first use and reuses your ~/.minecraft files."), FALSE, FALSE, 0);

    GtkWidget* nb = gtk_notebook_new();
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), page(jp), gtk_label_new("Java Edition"));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), page(hp), gtk_label_new("Horizon (Rust)"));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), page(bp), gtk_label_new("Bedrock Edition"));

    app.logView = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(app.logView), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(app.logView), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(app.logView), GTK_WRAP_WORD_CHAR);
    app.buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app.logView));
    GtkWidget* sw = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(sw), app.logView);

    GtkWidget* vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(vb), nb, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vb), sw, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(win), vb);

    refresh_instances("");   // fills the instance list
    refresh_profile_combo();
    load_versions();
    load_horizon_versions();
    gtk_widget_show_all(win);
    gtk_main();
}
