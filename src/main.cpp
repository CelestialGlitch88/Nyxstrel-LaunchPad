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
#include "bedrock.hpp"
#include "detect.hpp"
#include "settings.hpp"
#include "horizon.hpp"
#include "instances.hpp"
#include "mods.hpp"
#include "skins.hpp"
#include "launch.hpp"
#include "optionprofiles.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>

// Value of "--name value" anywhere on the command line, "" if absent.
static std::string lowerstr(std::string s) { for (auto& c : s) c = std::tolower(static_cast<unsigned char>(c)); return s; }

static std::string flag(int argc, char** argv, const std::string& name) {
    for (int i = 1; i + 1 < argc; ++i) if (name == argv[i]) return argv[i + 1];
    return "";
}
static bool has_flag(int argc, char** argv, const std::string& name) {
    for (int i = 1; i < argc; ++i) if (name == argv[i]) return true;
    return false;
}

namespace fs = std::filesystem;

int main(int argc, char** argv) {
    migrate_app_data();
    std::string cmd = argc > 1 ? argv[1] : "";
    std::string err;

    if (cmd == "login") {
        if (!login_device_code(err)) { std::cerr << "login: " << err << "\n"; return 1; }
        std::cout << "Logged in. Run: nyxstrel-launchpad auth\n";
        return 0;
    }
    if (cmd == "auth") {
        auto s = get_session(err);
        if (!s) { std::cerr << "auth: " << err << "\n"; return 1; }
        std::cout << "user: " << s->username << "\nuuid: " << s->uuid << "\nstatus: valid\n";
        return 0;
    }
    if (cmd == "skin" || cmd == "cape") {   // skin show|set <png> [--slim]|reset    cape list|set <name>|hide
        std::string sub = argc > 2 ? argv[2] : "", arg = argc > 3 ? argv[3] : "";
        bool skin = cmd == "skin";
        if (skin ? !(sub == "show" || sub == "reset" || (sub == "set" && !arg.empty())) : !(sub == "list" || sub == "hide" || (sub == "set" && !arg.empty()))) {
            std::cerr << "usage: nyxstrel-launchpad skin show | set <file.png> [--slim] | reset\n       nyxstrel-launchpad cape list | set <name> | hide\n";
            return 1;
        }
        auto s = get_session(err);
        if (!s) { std::cerr << cmd << ": " << err << "\n"; return 1; }
        SkinProfile p;
        bool ok = true;
        if (skin && sub == "set") ok = upload_skin(s->accessToken, arg, has_flag(argc, argv, "--slim") ? "slim" : "classic", err);
        else if (skin && sub == "reset") ok = reset_skin(s->accessToken, err);
        else if (!skin && sub == "hide") ok = set_cape(s->accessToken, "", err);
        else if (fetch_skin_profile(s->accessToken, p, err)) {
            if (sub == "show") std::cout << "model: " << (p.variant.empty() ? "default" : p.variant) << "\nurl: " << p.skinUrl << "\n";
            else if (sub == "list") {
                for (auto& c : p.capes) std::cout << (c.active ? "* " : "  ") << c.name << "\n";
                if (p.capes.empty()) std::cout << "this account owns no capes\n";
            } else {
                std::string id;
                for (auto& c : p.capes) if (c.name == arg || c.id == arg) id = c.id;
                if (id.empty()) { err = "you do not own a cape called " + arg; ok = false; }
                else ok = set_cape(s->accessToken, id, err);
            }
        } else ok = false;
        if (!ok) { std::cerr << cmd << ": " << err << "\n"; return 1; }
        if (sub == "set" || sub == "reset" || sub == "hide") std::cout << "done\n";
        return 0;
    }
    if (cmd == "launch") {
        auto s = get_session(err);
        if (!s) { std::cerr << "launch: " << err << "\n"; return 1; }
        std::string version = argc > 2 && std::string(argv[2]).rfind("--", 0) != 0 ? argv[2] : "latest";
        LaunchOptions opts;
        opts.jvm = load_settings();
        if (std::string p = flag(argc, argv, "--profile"); !p.empty()) opts.jvm.options_profile = p == "none" ? "" : p;
        int rc = launch_game(version, *s, err, true, &opts);
        if (rc < 0) { std::cerr << "launch: " << err << "\n"; return 1; }
        return rc;
    }
    if (cmd == "install") {  // download only, no login needed
        Session none;
        int rc = launch_game(argc > 2 ? argv[2] : "latest", none, err, false);
        if (rc < 0) { std::cerr << "install: " << err << "\n"; return 1; }
        return 0;
    }
    if (cmd == "profiles") {
        for (auto& n : list_profiles()) {
            OptionProfile p;
            if (load_profile(n, p)) std::cout << n << "\t" << p.options.size() << " option(s)\t" << p.description << "\n";
        }
        return 0;
    }
    if (cmd == "profile") {
        std::string sub = argc > 2 ? argv[2] : "", name = argc > 3 ? argv[3] : "";
        std::string instName = flag(argc, argv, "--instance");
        Instance inst;
        if (!instName.empty() && !load_instance(instName, inst)) { std::cerr << "profile: no instance named \"" << instName << "\"\n"; return 1; }
        fs::path gameDir = instName.empty() ? minecraft_dir() : game_folder(inst);   // which options.txt we mean
        list_profiles();   // makes sure the starter set exists
        std::string verArg = flag(argc, argv, "--version");   // the Minecraft version whose option names to use
        if (verArg.empty() && !instName.empty()) verArg = inst.minecraft;
        VersionCtx ver = version_ctx(verArg);
        if (sub == "options") {   // every option that version's options.txt can hold
            if (verArg.empty()) { std::cerr << "usage: nyxstrel-launchpad profile options --version <mc-version>\n"; return 1; }
            for (auto& o : option_catalog(ver)) std::cout << o.key << "\t" << o.kind << "\t" << o.def << "\t" << o.label << (o.note.empty() ? "" : " (" + o.note + ")") << "\n";
            return 0;
        }

        if (sub == "new") {
            if (name.empty()) { std::cerr << "usage: nyxstrel-launchpad profile new <name> [--from-current] [--instance <name>]\n"; return 1; }
            OptionProfile p;
            if (load_profile(name, p)) { std::cerr << "profile: \"" << name << "\" already exists\n"; return 1; }
            p.name = name;
            if (has_flag(argc, argv, "--from-current")) p.options = capture_options(gameDir);
            if (!save_profile(p, err)) { std::cerr << "profile: " << err << "\n"; return 1; }
            std::cout << "Created \"" << name << "\" with " << p.options.size() << " option(s)\n";
            return 0;
        }
        OptionProfile p;
        if (sub != "use" || name != "none")
            if (!load_profile(name, p)) { std::cerr << "profile: no profile named \"" << name << "\"\n"; return 1; }
        if (sub == "show") {
            std::cout << p.name << ": " << p.description << "\n";
            for (auto& [k, v] : p.options) std::cout << "  " << k << ":" << v << "\n";
            return 0;
        }
        if (sub == "set" && argc > 5) { p.options[argv[4]] = argv[5]; if (!save_profile(p, err)) { std::cerr << "profile: " << err << "\n"; return 1; } return 0; }
        if (sub == "unset" && argc > 4) { p.options.erase(argv[4]); if (!save_profile(p, err)) { std::cerr << "profile: " << err << "\n"; return 1; } return 0; }
        if (sub == "delete") { if (!delete_profile(name, err)) { std::cerr << "profile: " << err << "\n"; return 1; } return 0; }
        if (sub == "apply") {
            int changed = 0;
            std::vector<std::string> report;
            if (!apply_profile(p, gameDir, changed, err, &report, 0, verArg.empty() ? nullptr : &ver)) { std::cerr << "profile: " << err << "\n"; return 1; }
            std::cout << changed << " change(s) to " << (gameDir / "options.txt").string() << "\n";
            for (auto& line : report) std::cout << "  " << line << "\n";
            return 0;
        }
        if (sub == "use") {   // remember it for that install; "none" clears it
            std::string chosen = name == "none" ? "" : name;
            if (instName.empty()) { Settings s = load_settings(); s.options_profile = chosen; if (!save_settings(s, err)) { std::cerr << "profile: " << err << "\n"; return 1; } }
            else { inst.jvm.options_profile = chosen; if (!save_instance(inst, err)) { std::cerr << "profile: " << err << "\n"; return 1; } }
            return 0;
        }
        std::cerr << "usage: nyxstrel-launchpad profile new|show|set|unset|delete|apply|use <name> [--instance N] [--version V] | profile options --version V\n";
        return 1;
    }
    if (cmd == "instances" || (cmd == "instance" && argc > 2 && std::string(argv[2]) == "list")) {
        auto all = list_instances();
        for (auto& i : all)
            std::cout << i.name << "\t" << i.version << "\t" << (i.loader == "vanilla" ? "vanilla" : i.loader + " " + i.loader_version) << "\n";
        if (all.empty()) std::cerr << "No instances yet. Create one: nyxstrel-launchpad instance create <name> <minecraft-version> [fabric|quilt|forge|neoforge]\n";
        return 0;
    }
    if (cmd == "mods") {   // mods <search|install|list|update|remove|enable|disable> ... --instance NAME
        std::string sub = argc > 2 ? argv[2] : "", arg = argc > 3 && argv[3][0] != '-' ? argv[3] : "", iname = flag(argc, argv, "--instance");
        if (sub == "curseforge-key") {   // mods curseforge-key <key>: store your CurseForge API key (readable by you only)
            if (arg.empty() || !set_curseforge_key(arg, err)) { std::cerr << "mods: " << (arg.empty() ? "usage: mods curseforge-key <key>" : err) << "\n"; return 1; }
            std::cout << "CurseForge key saved\n";
            return 0;
        }
        if (sub == "install-modpack") {   // mods install-modpack <slug> [--name N]: creates a new instance
            std::vector<std::string> mlog;
            std::string created;
            bool mok = !arg.empty() && modpack_install(arg, flag(argc, argv, "--name"), created, mlog, err);
            for (auto& l : mlog) std::cout << l << "\n";
            if (!mok) { std::cerr << "mods: " << (arg.empty() ? "which modpack? give its Modrinth slug" : err) << "\n"; return 1; }
            return 0;
        }
        if (sub == "search" && lowerstr(flag(argc, argv, "--type")) == "modpack" && iname.empty()) {   // modpacks need no instance
            std::vector<ModHit> hits;
            Instance none;
            if (!mods_search(none, ModSource::Modrinth, arg, 20, hits, err, PackKind::ModPack)) { std::cerr << "mods: " << err << "\n"; return 1; }
            for (auto& h : hits) std::cout << "modrinth\t" << h.slug << "\t" << h.title << "\t" << h.author << "\t" << h.downloads << " downloads\t" << h.description << "\n";
            return 0;
        }
        Instance inst;
        if (sub.empty() || iname.empty() || !load_instance(iname, inst)) {
            std::cerr << "usage: nyxstrel-launchpad mods <search <text> | install <slug-or-curseforge-id> | list | update | remove <file> | enable <file> | disable <file>> --instance <name> [--source modrinth|curseforge|both] [--type mod|datapack|resourcepack|shader|plugin|modpack] [--world W]\n"
                         "       nyxstrel-launchpad mods curseforge-key <key>\n";
            return 1;
        }
        ModSource src = mod_source_from(flag(argc, argv, "--source"));
        PackKind kind = pack_kind_from(flag(argc, argv, "--type"));   // mod (default), datapack, resourcepack, shader, plugin, modpack
        bool both = lowerstr(flag(argc, argv, "--source")) == "both";
        std::vector<std::string> log;
        bool ok = true;
        if (sub == "search") {
            std::vector<ModHit> hits;
            std::vector<std::string> notes;
            ok = both && kind == PackKind::Mod ? mods_search_all(inst, arg, 20, hits, notes, err) : mods_search(inst, src, arg, 20, hits, err, kind);
            for (auto& h : hits) std::cout << (h.source == ModSource::CurseForge ? "curseforge" : "modrinth") << "\t" << h.slug << "\t" << h.title << "\t" << h.author << "\t" << h.downloads << " downloads\t" << h.description << "\n";
            for (auto& n : notes) std::cerr << n << "\n";
        } else if (sub == "worlds") { for (auto& w : list_worlds(inst)) std::cout << w << "\n"; }
        else if (sub == "install" && kind == PackKind::ModPack) { err = "modpacks create a new instance: mods install-modpack <slug>"; ok = false; }
        else if (sub == "install" && kind != PackKind::Mod) { ok = !arg.empty() && pack_install(inst, arg, kind, flag(argc, argv, "--world"), log, err); if (arg.empty()) err = "which one? give its Modrinth slug"; }
        else if (sub == "install") { ok = !arg.empty() && mods_install(inst, src, arg, log, err); if (arg.empty()) err = "which mod? give its slug (Modrinth) or numeric id (CurseForge)"; }
        else if (sub == "update") ok = mods_update(inst, log, err);
        else if (sub == "list") {
            for (auto& e : mods_list(inst))
                std::cout << (e.enabled ? "on " : "off") << "\t" << e.file << "\t" << e.title << (e.managed ? "" : "  (not installed here)") << (e.dependency ? "  (dependency)" : "") << "\n";
        } else if (sub == "remove") ok = mods_remove(inst, arg, err);
        else if (sub == "enable" || sub == "disable") ok = mods_set_enabled(inst, arg, sub == "enable", err);
        else { std::cerr << "unknown mods command: " << sub << "\n"; return 1; }
        for (auto& l : log) std::cout << l << "\n";
        if (!ok) { std::cerr << "mods: " << err << "\n"; return 1; }
        return 0;
    }
    if (cmd == "instance") {
        std::string sub = argc > 2 ? argv[2] : "", name = argc > 3 ? argv[3] : "";
        if (sub == "delete") {   // instance delete <name> [--delete-files] [--delete-version]
            std::vector<std::string> done;
            bool ok = delete_instance(name, has_flag(argc, argv, "--delete-files"), has_flag(argc, argv, "--delete-version"), err, &done);
            for (auto& d : done) std::cout << d << "\n";
            if (!ok) { std::cerr << "instance: " << err << "\n"; return 1; }
            return 0;
        }
        if (sub == "loader-versions") {   // instance loader-versions <fabric|quilt|forge|neoforge> <minecraft-version>
            if (argc < 5) { std::cerr << "usage: nyxstrel-launchpad instance loader-versions <loader> <minecraft-version>\n"; return 1; }
            auto vs = list_loader_versions(name, argv[4], err);
            if (vs.empty()) { std::cerr << "instance: " << err << "\n"; return 1; }
            for (auto& v : vs) std::cout << v << "\n";
            return 0;
        }
        if (sub == "create") {
            if (argc < 5) { std::cerr << "usage: nyxstrel-launchpad instance create <name> <minecraft-version> [vanilla|fabric|quilt|forge|neoforge] [--loader-version V] [--group G] [--profile P] [--jvm \"args\"] [--dir /game/folder]\n"; return 1; }
            if (!create_instance(name, argv[4], argc > 5 && argv[5][0] != '-' ? argv[5] : "vanilla", err, flag(argc, argv, "--dir"),
                                 flag(argc, argv, "--loader-version"))) { std::cerr << "instance: " << err << "\n"; return 1; }
            Instance i;
            load_instance(name, i);
            std::string pr = flag(argc, argv, "--profile"), jv = flag(argc, argv, "--jvm"), gr = flag(argc, argv, "--group");
            if (!pr.empty() || !jv.empty() || !gr.empty()) {   // options profile, JVM arguments and group chosen at creation
                if (!pr.empty() && pr != "none") i.jvm.options_profile = pr;
                if (!jv.empty()) i.jvm.args = jv;
                i.group = gr;
                if (!save_instance(i, err)) { std::cerr << "instance: " << err << "\n"; return 1; }
            }
            std::cout << "Created \"" << name << "\" (" << i.version << ") in " << i.dir.string() << "\n";
            return 0;
        }
        Instance inst;
        if (!load_instance(name, inst)) { std::cerr << "instance: no instance named \"" << name << "\"\n"; return 1; }
        if (sub == "path") { std::cout << game_folder(inst).string() << "\n"; return 0; }
        if (sub == "launch") {
            auto s = get_session(err);
            if (!s) { std::cerr << "launch: " << err << "\n"; return 1; }
            LaunchOptions opts;
            opts.game_dir = game_folder(inst);   // honours a game-directory override
            opts.jvm = effective_settings(inst);
            if (std::string p = flag(argc, argv, "--profile"); !p.empty()) opts.jvm.options_profile = p == "none" ? "" : p;
            int rc = launch_game(inst.version, *s, err, true, &opts);
            if (rc < 0) { std::cerr << "launch: " << err << "\n"; return 1; }
            return rc;
        }
        std::cerr << "usage: nyxstrel-launchpad instance create <name> <mc-version> [loader] | launch <name> | path <name>\n";
        return 1;
    }
    if (cmd == "installs") {
        std::cout << "Minecraft directory: " << minecraft_dir().string() << "\n";
        auto vs = installed_details();
        std::cout << "Versions (" << vs.size() << "):\n";
        for (auto& v : vs) {
            std::cout << "  " << v.id << "\t";
            if (v.kind == "vanilla") std::cout << "vanilla";
            else std::cout << v.kind << (v.loader_version.empty() ? "" : " " + v.loader_version) << " on " << v.base;
            std::cout << "\n";
        }
        std::cout << "Mods folder: " << count_mods() << " jar(s)\n";
        for (auto& l : other_launchers()) {
            std::cout << l.name << " (" << l.path << "): " << l.instances.size() << " instance(s)\n";
            for (auto& o : l.instances)
                std::cout << "  - " << o.name << ": " << o.minecraft << (o.loader.empty() ? "" : " + " + o.loader) << "\n";
        }
        return 0;
    }
    if (cmd == "jvm") {
        RamInfo ram = detect_ram();
        Settings s = load_settings();
        std::cout << "RAM: " << ram.total_mb << " MB installed, " << ram.available_mb << " MB available now\n"
                  << "Default max heap (25% of installed RAM): -Xmx" << default_memory() << "\n"
                  << "Default arguments: " << default_jvm_args() << "\n"
                  << "Saved: memory=" << (s.memory.empty() ? "(default)" : s.memory) << " args=" << (s.args.empty() ? "(none)" : s.args)
                  << " java=" << (s.java.empty() ? "(auto)" : s.java) << "\n";
        return 0;
    }
    if (cmd == "versions") {
        auto vs = installed_versions();
        for (auto& v : vs) std::cout << v << "\n";
        if (vs.empty()) std::cerr << "No Minecraft versions installed yet. Install one: nyxstrel-launchpad install <version>\n";
        return 0;
    }
    if (cmd == "java") {
        for (auto& j : detect_javas()) std::cout << j.version << "\t" << j.source << "\t" << j.path << "\n";
        return 0;
    }
    if (cmd == "bedrock") {
        std::string sub = argc > 2 ? argv[2] : "play";
        int rc;
        if (sub == "build") rc = bedrock_build(argc > 3 ? argv[3] : "", err);
        else if (sub == "import") rc = bedrock_import(std::vector<std::string>(argv + std::min(argc, 3), argv + argc), err);
        else if (sub == "login") rc = bedrock_login(argc > 3 ? argv[3] : "", err);
        else if (sub == "download") rc = bedrock_download(argc > 3 ? argv[3] : "", err);
        else if (sub == "mods") {
            std::string act = argc > 3 ? argv[3] : "list";
            if (act == "list") {
                for (auto& m : bedrock_mods())
                    std::cout << (m.enabled ? "on " : "off") << "\t" << m.name << "\t" << m.size << " bytes\t" << m.arch << "\n";
                std::cout << "folder: " << bedrock_mods_dir().string() << "\n";
                return 0;
            }
            if (act == "path") { std::cout << bedrock_mods_dir().string() << "\n"; return 0; }
            if (act == "add") rc = bedrock_mod_add(std::vector<std::string>(argv + std::min(argc, 4), argv + argc), err) < 0 ? -1 : 0;
            else if (act == "enable" || act == "disable" || act == "remove") {
                std::string name = argc > 4 ? argv[4] : "";
                bool ok = act == "remove" ? bedrock_mod_remove(name, err) : bedrock_mod_set_enabled(name, act == "enable", err);
                rc = ok ? 0 : -1;
            } else { std::cerr << "usage: nyxstrel-launchpad bedrock mods list | path | add <file.so...> | enable|disable|remove <name.so>\n"; return 1; }
        }
        else if (sub == "play") rc = bedrock_play(err);
        else { std::cerr << "usage: nyxstrel-launchpad bedrock build [git-url] | login | download [versionCode] | import <apk...> | mods ... | play\n"; return 1; }
        if (rc < 0) { std::cerr << "bedrock: " << err << "\n"; return 1; }
        return rc;
    }
    if (cmd == "horizon") {
        std::string sub = argc > 2 ? argv[2] : "";
        if (sub == "versions") {
            auto installed = horizon_installed_versions();
            auto rels = horizon_releases(err);
            if (rels.empty() && !err.empty()) { std::cerr << "horizon: " << err << "\n"; return 1; }
            for (const auto& r : rels) {
                bool have = std::find(installed.begin(), installed.end(), r.tag) != installed.end();
                std::cout << r.tag << "\t" << r.published << "\t" << r.name << (have ? "  [installed]" : "") << "\n";
            }
            if (rels.empty()) std::cerr << "No playable Horizon releases found.\n";
            return 0;
        }
        if (sub == "check") {
            std::string version = (argc > 3 && argv[3][0] != '-') ? argv[3] : "nightly";
            HorizonUpdateInfo info = horizon_check_update(version, err);
            if (!err.empty()) { std::cerr << "horizon: " << err << "\n"; return 1; }
            const char* kind = info.kind == HorizonUpdateKind::Major ? "major"
                             : info.kind == HorizonUpdateKind::Minor ? "minor" : "none";
            std::cout << "version: " << info.current_tag << "\n"
                      << "installed: " << (info.installed ? "yes" : "no") << "\n"
                      << "latest: " << info.latest_tag << (info.latest_name.empty() ? "" : " (" + info.latest_name + ")") << "\n"
                      << "update: " << kind << " (" << info.reason << ")\n";
            return 0;
        }
        HorizonUpdatePolicy policy = HorizonUpdatePolicy::Auto;
        if (sub == "update" || has_flag(argc, argv, "--update")) policy = HorizonUpdatePolicy::ForceUpdate;
        else if (has_flag(argc, argv, "--no-update")) policy = HorizonUpdatePolicy::SkipCheck;
        std::string version = "nightly";
        if (sub == "update") {
            if (argc > 3 && argv[3][0] != '-') version = argv[3];
        } else if (!sub.empty() && sub[0] != '-') {
            version = sub;
        }
        int rc = run_horizon(err, policy, version);
        if (rc < 0) { std::cerr << "horizon: " << err << "\n"; return 1; }
        return rc;
    }
    std::cerr << "usage: nyxstrel-launchpad login | auth | launch [version] | install [version] | horizon [versions | check [version] | [update] [version] [--no-update]] | bedrock build|login|download|import|play | versions | installs | instances | instance | profiles | profile | jvm | java\n";
    return 1;
}
