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
#include "skinstudio.hpp"
#include "skins.hpp"
#include "http.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <unistd.h>
#include <vector>

namespace {

enum Tool { PENCIL, ERASER, FILL, PICK };
struct Studio {
    std::string token;
    GdkPixbuf* skin = nullptr;                 // 64x64 RGBA: what you see is what gets uploaded
    cairo_surface_t* cape = nullptr;
    std::vector<Cape> capes;
    std::vector<GdkPixbuf*> undo;
    std::map<std::string, cairo_surface_t*> capeCache;
    GtkWidget *view, *canvas, *status, *model, *capeBox, *overlay, *walk, *color;
    int tool = PENCIL;
    double yaw = 0.5, pitch = 0.15, dragX = 0, dragY = 0, phase = 0;
} st;

void say(const std::string& s) {
    gtk_label_set_text(GTK_LABEL(st.status), s.c_str());
    while (gtk_events_pending()) gtk_main_iteration();
}
void redraw() { gtk_widget_queue_draw(st.view); gtk_widget_queue_draw(st.canvas); }
guchar* px(GdkPixbuf* p, int x, int y) { return gdk_pixbuf_get_pixels(p) + y * gdk_pixbuf_get_rowstride(p) + x * 4; }

void push_undo() {
    st.undo.push_back(gdk_pixbuf_copy(st.skin));
    if (st.undo.size() > 60) { g_object_unref(st.undo.front()); st.undo.erase(st.undo.begin()); }
}

// Takes ownership of `in`. Old 64x32 skins are widened to 64x64 by giving the left limbs a copy of the right ones.
bool adopt_skin(GdkPixbuf* in) {
    if (!in) return false;
    int w = gdk_pixbuf_get_width(in), h = gdk_pixbuf_get_height(in);
    if (w != 64 || (h != 64 && h != 32)) { g_object_unref(in); return false; }
    GdkPixbuf* rgba = gdk_pixbuf_add_alpha(in, FALSE, 0, 0, 0);
    g_object_unref(in);
    GdkPixbuf* full = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 64, 64);
    gdk_pixbuf_fill(full, 0);
    gdk_pixbuf_copy_area(rgba, 0, 0, 64, h, full, 0, 0);
    if (h == 32) { gdk_pixbuf_copy_area(rgba, 0, 16, 16, 16, full, 16, 48); gdk_pixbuf_copy_area(rgba, 40, 16, 16, 16, full, 32, 48); }
    g_object_unref(rgba);
    if (st.skin) g_object_unref(st.skin);
    st.skin = full;
    return true;
}

GdkPixbuf* download_png(std::string url) {
    if (url.rfind("http://textures.minecraft.net/", 0) == 0) url.insert(4, "s");
    if (url.rfind("https://textures.minecraft.net/", 0) != 0) return nullptr;
    std::string body, err;
    if (!http_get_string(url, body, err)) return nullptr;
    GdkPixbufLoader* l = gdk_pixbuf_loader_new();
    bool ok = gdk_pixbuf_loader_write(l, reinterpret_cast<const guchar*>(body.data()), body.size(), nullptr);
    ok = gdk_pixbuf_loader_close(l, nullptr) && ok;
    GdkPixbuf* p = ok ? gdk_pixbuf_loader_get_pixbuf(l) : nullptr;
    if (p) g_object_ref(p);
    g_object_unref(l);
    return p;
}

// ---- 3D preview: orthographic, so every textured face is a plain affine transform -------------------
struct V { double x, y, z; };
struct Face { V o, u, v, n; int tx, ty, tw, th; cairo_surface_t* tex; double depth, shade = 0; };

V rot_x(V p, double a, double py) { double y = p.y - py; return {p.x, py + y * std::cos(a) - p.z * std::sin(a), y * std::sin(a) + p.z * std::cos(a)}; }
V camera(V p) {
    V q{p.x * std::cos(st.yaw) + p.z * std::sin(st.yaw), p.y, -p.x * std::sin(st.yaw) + p.z * std::cos(st.yaw)};
    return rot_x(q, st.pitch, 16);
}

// One cuboid with Minecraft's unwrapped-box texture layout at (u,v). `swing` turns it about the joint at height `joint`.
void box(std::vector<Face>& out, cairo_surface_t* tex, double x, double y, double z, int w, int h, int d, int u, int v,
         double grow, double swing, double joint, bool flip = false, bool cull = true) {
    double x0 = x - grow, x1 = x + w + grow, y0 = y - grow, y1 = y + h + grow, z0 = z - grow, z1 = z + d + grow;
    double W = x1 - x0, H = y1 - y0, D = z1 - z0;
    Face f[6] = {
        {{x0, y1, z1}, {W, 0, 0}, {0, -H, 0}, {0, 0, 1}, u + d, v + d, w, h, tex, 0},
        {{x1, y1, z0}, {-W, 0, 0}, {0, -H, 0}, {0, 0, -1}, u + 2 * d + w, v + d, w, h, tex, 0},
        {{x0, y1, z0}, {0, 0, D}, {0, -H, 0}, {-1, 0, 0}, u, v + d, d, h, tex, 0},
        {{x1, y1, z1}, {0, 0, -D}, {0, -H, 0}, {1, 0, 0}, u + d + w, v + d, d, h, tex, 0},
        {{x0, y1, z0}, {W, 0, 0}, {0, 0, D}, {0, 1, 0}, u + d, v, w, d, tex, 0},
        {{x0, y0, z1}, {W, 0, 0}, {0, 0, -D}, {0, -1, 0}, u + d + w, v, w, d, tex, 0}};
    for (Face& a : f) {
        V pts[3] = {a.o, {a.o.x + a.u.x, a.o.y + a.u.y, a.o.z + a.u.z}, {a.o.x + a.v.x, a.o.y + a.v.y, a.o.z + a.v.z}};
        V n = a.n;
        for (V& p : pts) {
            if (flip) { p.x = -p.x; p.z = 2 * z + d - p.z; }   // turn the box half a turn about its own middle
            p = camera(rot_x(p, swing, joint));
        }
        if (flip) { n.x = -n.x; n.z = -n.z; }
        n = camera(rot_x(n, swing, 0));
        V o0 = camera({0, 0, 0});
        if (cull && n.z - o0.z <= 0) continue;
        a.shade = .34 * (1 - std::fabs(n.z - o0.z));   // faces turned away from the viewer are darker
        a.o = pts[0];
        a.u = {pts[1].x - pts[0].x, pts[1].y - pts[0].y, pts[1].z - pts[0].z};
        a.v = {pts[2].x - pts[0].x, pts[2].y - pts[0].y, pts[2].z - pts[0].z};
        a.depth = a.o.z + (a.u.z + a.v.z) / 2;
        out.push_back(a);
    }
}

gboolean draw_view(GtkWidget* w, cairo_t* cr, gpointer) {
    double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    cairo_pattern_t* g = cairo_pattern_create_radial(W / 2, H * .45, 20, W / 2, H / 2, H * .75);
    cairo_pattern_add_color_stop_rgb(g, 0, .09, .08, .19);
    cairo_pattern_add_color_stop_rgb(g, 1, .012, .012, .016);
    cairo_set_source(cr, g);
    cairo_paint(cr);
    cairo_pattern_destroy(g);
    for (int i = 0; i < 70; ++i) {   // starfield
        cairo_set_source_rgba(cr, i % 3 ? 1 : .55, i % 3 ? 1 : .86, 1, .15 + (i % 5) * .09);
        cairo_rectangle(cr, std::fmod(i * 97.3 + 13, W), std::fmod(i * 57.9 + 7, H), i % 7 ? 1 : 2, i % 7 ? 1 : 2);
        cairo_fill(cr);
    }
    double s = std::min(W / 22.0, H / 40.0), cx = W / 2, cy = H / 2;
    cairo_save(cr);   // cyan platform glow
    cairo_translate(cr, cx, cy + 17 * s);
    cairo_scale(cr, 1, .28);
    cairo_set_source_rgba(cr, .45, .91, 1, .16);
    cairo_arc(cr, 0, 0, 9 * s, 0, 2 * G_PI);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, .45, .91, 1, .55);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
    cairo_restore(cr);
    if (!st.skin) return FALSE;

    cairo_surface_t* skin = gdk_cairo_surface_create_from_pixbuf(st.skin, 1, nullptr);
    bool slim = gtk_combo_box_get_active(GTK_COMBO_BOX(st.model)) == 1, over = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(st.overlay));
    int a = slim ? 3 : 4;
    double sw = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(st.walk)) ? std::sin(st.phase) * .6 : 0;
    struct Part { double x, y, z; int w, h, d, u, v, ou, ov; double swing, joint; };
    const Part parts[] = {{-4, 24, -4, 8, 8, 8, 0, 0, 32, 0, 0, 24},
                          {-4, 12, -2, 8, 12, 4, 16, 16, 16, 32, 0, 24},
                          {-4.0 - a, 12, -2, a, 12, 4, 40, 16, 40, 32, sw, 22},
                          {4, 12, -2, a, 12, 4, 32, 48, 48, 48, -sw, 22},
                          {-4, 0, -2, 4, 12, 4, 0, 16, 0, 32, -sw, 12},
                          {0, 0, -2, 4, 12, 4, 16, 48, 0, 48, sw, 12}};
    std::vector<Face> faces;
    for (const Part& p : parts) {
        box(faces, skin, p.x, p.y, p.z, p.w, p.h, p.d, p.u, p.v, 0, p.swing, p.joint);
        if (over) box(faces, skin, p.x, p.y, p.z, p.w, p.h, p.d, p.ou, p.ov, p.y == 24 ? .5 : .28, p.swing, p.joint, false, false);
    }
    if (st.cape) box(faces, st.cape, -5, 8, -3.4, 10, 16, 1, 0, 0, 0, .18 + std::fabs(sw) * .4, 24, true);
    std::stable_sort(faces.begin(), faces.end(), [](const Face& l, const Face& r) { return l.depth < r.depth; });
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
    for (const Face& f : faces) {
        cairo_matrix_t m;
        cairo_matrix_init(&m, f.u.x * s / f.tw, -f.u.y * s / f.tw, f.v.x * s / f.th, -f.v.y * s / f.th, cx + f.o.x * s, cy - (f.o.y - 16) * s);
        if (std::fabs(m.xx * m.yy - m.xy * m.yx) < 1e-4) continue;   // edge-on: a singular matrix would break the context
        cairo_save(cr);
        cairo_transform(cr, &m);
        cairo_rectangle(cr, 0, 0, f.tw, f.th);
        cairo_clip(cr);
        cairo_set_source_surface(cr, f.tex, -f.tx, -f.ty);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
        cairo_paint(cr);
        cairo_set_source_rgba(cr, 0, 0, .06, f.shade);
        cairo_mask_surface(cr, f.tex, -f.tx, -f.ty);   // shade only where the texture is opaque
        cairo_restore(cr);
    }
    cairo_surface_destroy(skin);
    return FALSE;
}

// ---- pixel editor ----------------------------------------------------------------------------------
const int Z = 8;

gboolean draw_canvas(GtkWidget*, cairo_t* cr, gpointer) {
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            double c = ((x / 4 + y / 4) & 1) ? .16 : .12;
            cairo_set_source_rgb(cr, c, c, c);
            cairo_rectangle(cr, x * Z, y * Z, Z, Z);
            cairo_fill(cr);
            if (!st.skin) continue;
            guchar* p = px(st.skin, x, y);
            if (!p[3]) continue;
            cairo_set_source_rgba(cr, p[0] / 255., p[1] / 255., p[2] / 255., p[3] / 255.);
            cairo_rectangle(cr, x * Z, y * Z, Z, Z);
            cairo_fill(cr);
        }
    struct R { int x, y, w, h; const char* name; };
    const R parts[] = {{0, 0, 32, 16, "head"}, {32, 0, 32, 16, "hat"}, {0, 16, 16, 16, "r leg"}, {16, 16, 24, 16, "body"},
                       {40, 16, 16, 16, "r arm"}, {0, 32, 16, 16, "r pant"}, {16, 32, 24, 16, "jacket"}, {40, 32, 16, 16, "r sleeve"},
                       {0, 48, 16, 16, "l pant"}, {16, 48, 16, 16, "l leg"}, {32, 48, 16, 16, "l arm"}, {48, 48, 16, 16, "l sleeve"}};
    cairo_set_line_width(cr, 1);
    cairo_set_font_size(cr, 10);
    for (const R& r : parts) {
        cairo_set_source_rgba(cr, .45, .91, 1, .45);
        cairo_rectangle(cr, r.x * Z + .5, r.y * Z + .5, r.w * Z - 1, r.h * Z - 1);
        cairo_stroke(cr);
        cairo_move_to(cr, r.x * Z + 3, r.y * Z + 11);
        cairo_show_text(cr, r.name);
    }
    return FALSE;
}

void paint_at(double mx, double my) {
    int x = static_cast<int>(mx) / Z, y = static_cast<int>(my) / Z;
    if (!st.skin || mx < 0 || my < 0 || x > 63 || y > 63) return;
    GdkRGBA c;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(st.color), &c);
    guchar want[4] = {guchar(c.red * 255), guchar(c.green * 255), guchar(c.blue * 255), guchar(c.alpha * 255)};
    if (st.tool == ERASER) std::memset(want, 0, 4);
    guchar* p = px(st.skin, x, y);
    if (st.tool == PICK) {
        if (!p[3]) return;
        GdkRGBA got{p[0] / 255., p[1] / 255., p[2] / 255., p[3] / 255.};
        gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(st.color), &got);
        return;
    }
    if (st.tool == FILL) {
        guchar from[4];
        std::memcpy(from, p, 4);
        if (!std::memcmp(from, want, 4)) return;
        std::vector<int> todo{y * 64 + x};
        while (!todo.empty()) {
            int i = todo.back(); todo.pop_back();
            int a = i % 64, b = i / 64;
            if (std::memcmp(px(st.skin, a, b), from, 4)) continue;
            std::memcpy(px(st.skin, a, b), want, 4);
            if (a > 0) todo.push_back(i - 1);
            if (a < 63) todo.push_back(i + 1);
            if (b > 0) todo.push_back(i - 64);
            if (b < 63) todo.push_back(i + 64);
        }
    } else std::memcpy(p, want, 4);
    redraw();
}

// ---- actions ---------------------------------------------------------------------------------------
void show_cape() {
    int k = gtk_combo_box_get_active(GTK_COMBO_BOX(st.capeBox)) - 1;
    st.cape = nullptr;
    if (k >= 0 && k < static_cast<int>(st.capes.size())) {
        auto& slot = st.capeCache[st.capes[k].id];
        if (!slot) if (GdkPixbuf* p = download_png(st.capes[k].url)) { slot = gdk_cairo_surface_create_from_pixbuf(p, 1, nullptr); g_object_unref(p); }
        st.cape = slot;
    }
    redraw();
}

void load_account() {
    SkinProfile p;
    std::string err;
    say("Fetching your skin...");
    if (!fetch_skin_profile(st.token, p, err)) { say(err); return; }
    gtk_combo_box_set_active(GTK_COMBO_BOX(st.model), p.variant == "slim" ? 1 : 0);
    st.capes = p.capes;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(st.capeBox));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(st.capeBox), "No cape");
    int active = 0;
    for (size_t k = 0; k < p.capes.size(); ++k) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(st.capeBox), p.capes[k].name.c_str());
        if (p.capes[k].active) active = static_cast<int>(k) + 1;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(st.capeBox), active);
    if (st.skin) push_undo();
    if (adopt_skin(download_png(p.skinUrl))) say("Wearing: " + p.name + "'s current skin. Paint on it, or open a PNG.");
    else say("Could not load your current skin; open a PNG to start.");
    redraw();
}

std::string choose(GtkWindow* parent, bool save) {
    GtkWidget* d = gtk_file_chooser_dialog_new(save ? "Save skin" : "Open skin", parent, save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN,
                                               "_Cancel", GTK_RESPONSE_CANCEL, save ? "_Save" : "_Open", GTK_RESPONSE_ACCEPT, nullptr);
    if (save) { gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d), "skin.png"); gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(d), TRUE); }
    std::string out;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        gchar* f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
        if (f) out = f;
        g_free(f);
    }
    gtk_widget_destroy(d);
    return out;
}
GtkWindow* window_of(GtkWidget* w) { return GTK_WINDOW(gtk_widget_get_toplevel(w)); }

void on_open(GtkWidget* b, gpointer) {
    std::string f = choose(window_of(b), false), err;
    if (f.empty()) return;
    if (!check_skin_file(f, err)) { say(err); return; }
    if (st.skin) push_undo();
    say(adopt_skin(gdk_pixbuf_new_from_file(f.c_str(), nullptr)) ? "Opened " + f : "Could not read that image.");
    redraw();
}
void on_save(GtkWidget* b, gpointer) {
    if (!st.skin) return;
    std::string f = choose(window_of(b), true);
    if (!f.empty()) say(gdk_pixbuf_save(st.skin, f.c_str(), "png", nullptr, nullptr) ? "Saved " + f : "Could not save there.");
}
void on_upload(GtkWidget*, gpointer) {
    if (!st.skin) return;
    gchar* tmp = nullptr;
    int fd = g_file_open_tmp("nyxstrel-skin-XXXXXX.png", &tmp, nullptr);
    if (fd < 0) { say("Could not create a temporary file."); return; }
    close(fd);
    std::string err = "could not write the skin";
    say("Uploading...");
    bool ok = gdk_pixbuf_save(st.skin, tmp, "png", nullptr, nullptr) &&
              upload_skin(st.token, tmp, gtk_combo_box_get_active(GTK_COMBO_BOX(st.model)) == 1 ? "slim" : "classic", err);
    unlink(tmp);
    g_free(tmp);
    say(ok ? "Uploaded. You are wearing what you see." : err);
}
void on_reset(GtkWidget*, gpointer) {
    std::string err;
    say("Resetting...");
    if (reset_skin(st.token, err)) load_account(); else say(err);
}
void on_cape(GtkWidget*, gpointer) {
    int k = gtk_combo_box_get_active(GTK_COMBO_BOX(st.capeBox));
    if (k < 0) return;
    std::string err;
    say("Changing cape...");
    say(set_cape(st.token, k == 0 ? "" : st.capes[k - 1].id, err) ? (k == 0 ? "Cape hidden." : "Cape equipped.") : err);
}
void on_undo(GtkWidget*, gpointer) {
    if (st.undo.empty()) return;
    g_object_unref(st.skin);
    st.skin = st.undo.back();
    st.undo.pop_back();
    redraw();
}

GtkWidget* btn(const char* label, GCallback cb, const char* cls = nullptr) {
    GtkWidget* b = gtk_button_new_with_label(label);
    g_signal_connect(b, "clicked", cb, nullptr);
    if (cls) gtk_style_context_add_class(gtk_widget_get_style_context(b), cls);
    return b;
}
GtkWidget* row(std::initializer_list<GtkWidget*> ws) {
    GtkWidget* r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    for (auto* w : ws) gtk_box_pack_start(GTK_BOX(r), w, FALSE, FALSE, 0);
    return r;
}

} // namespace

void open_skin_studio(const std::string& token) {
    st = Studio{};
    st.token = token;
    GtkWidget* d = gtk_dialog_new_with_buttons("Skin Studio", nullptr, GTK_DIALOG_MODAL, "_Close", GTK_RESPONSE_CLOSE, nullptr);
    st.view = gtk_drawing_area_new();
    gtk_widget_set_size_request(st.view, 330, 470);
    gtk_widget_add_events(st.view, GDK_BUTTON_PRESS_MASK | GDK_BUTTON1_MOTION_MASK);
    g_signal_connect(st.view, "draw", G_CALLBACK(draw_view), nullptr);
    g_signal_connect(st.view, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton* e, gpointer) -> gboolean { st.dragX = e->x; st.dragY = e->y; return TRUE; }), nullptr);
    g_signal_connect(st.view, "motion-notify-event", G_CALLBACK(+[](GtkWidget* w, GdkEventMotion* e, gpointer) -> gboolean {
        st.yaw += (e->x - st.dragX) * .012;
        st.pitch = CLAMP(st.pitch + (e->y - st.dragY) * .008, -.9, .9);
        st.dragX = e->x; st.dragY = e->y;
        gtk_widget_queue_draw(w);
        return TRUE;
    }), nullptr);

    st.canvas = gtk_drawing_area_new();
    gtk_widget_set_size_request(st.canvas, 64 * Z, 64 * Z);
    gtk_widget_add_events(st.canvas, GDK_BUTTON_PRESS_MASK | GDK_BUTTON1_MOTION_MASK);
    g_signal_connect(st.canvas, "draw", G_CALLBACK(draw_canvas), nullptr);
    g_signal_connect(st.canvas, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton* e, gpointer) -> gboolean {
        if (e->type != GDK_BUTTON_PRESS || e->button != 1 || !st.skin) return TRUE;
        if (st.tool != PICK) push_undo();   // one undo step per stroke
        paint_at(e->x, e->y);
        return TRUE;
    }), nullptr);
    g_signal_connect(st.canvas, "motion-notify-event", G_CALLBACK(+[](GtkWidget*, GdkEventMotion* e, gpointer) -> gboolean {
        if (st.tool == PENCIL || st.tool == ERASER) paint_at(e->x, e->y);
        return TRUE;
    }), nullptr);

    GtkWidget* tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* first = nullptr;
    const char* names[] = {"Pencil", "Eraser", "Fill", "Pick"};
    for (int i = 0; i < 4; ++i) {
        GtkWidget* r = gtk_radio_button_new_with_label_from_widget(first ? GTK_RADIO_BUTTON(first) : nullptr, names[i]);
        if (!first) first = r;
        gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(r), FALSE);
        g_signal_connect(r, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer i) { if (gtk_toggle_button_get_active(b)) st.tool = GPOINTER_TO_INT(i); }), GINT_TO_POINTER(i));
        gtk_box_pack_start(GTK_BOX(tools), r, FALSE, FALSE, 0);
    }
    GdkRGBA cyan{.447, .906, 1, 1};
    st.color = gtk_color_button_new_with_rgba(&cyan);
    gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(st.color), TRUE);
    gtk_box_pack_start(GTK_BOX(tools), st.color, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tools), btn("Undo", G_CALLBACK(on_undo)), FALSE, FALSE, 0);

    st.model = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(st.model), "Classic arms");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(st.model), "Slim arms");
    gtk_combo_box_set_active(GTK_COMBO_BOX(st.model), 0);
    st.overlay = gtk_check_button_new_with_label("Outer layer");
    st.walk = gtk_check_button_new_with_label("Walk");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(st.overlay), TRUE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(st.walk), TRUE);
    st.capeBox = gtk_combo_box_text_new();
    g_signal_connect(st.model, "changed", G_CALLBACK(+[](GtkComboBox*, gpointer) { redraw(); }), nullptr);
    g_signal_connect(st.overlay, "toggled", G_CALLBACK(+[](GtkToggleButton*, gpointer) { redraw(); }), nullptr);
    g_signal_connect(st.capeBox, "changed", G_CALLBACK(+[](GtkComboBox*, gpointer) { show_cape(); }), nullptr);

    GtkWidget* left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(left), st.view, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(left), row({st.model, st.overlay, st.walk}), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(left), row({gtk_label_new("Cape"), st.capeBox, btn("Equip", G_CALLBACK(on_cape))}), FALSE, FALSE, 0);
    GtkWidget* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(scroll), st.canvas);
    gtk_widget_set_size_request(scroll, 64 * Z + 4, 64 * Z + 4);
    GtkWidget* right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_pack_start(GTK_BOX(right), tools, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), scroll, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(right), row({btn("Open PNG...", G_CALLBACK(on_open)), btn("Save PNG...", G_CALLBACK(on_save)),
                                            btn("Reset to default", G_CALLBACK(on_reset)), btn("Upload to Minecraft", G_CALLBACK(on_upload), "suggested-action")}), FALSE, FALSE, 0);
    GtkWidget* cols = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_box_pack_start(GTK_BOX(cols), left, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(cols), right, FALSE, FALSE, 0);
    st.status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(st.status), 0);
    gtk_label_set_line_wrap(GTK_LABEL(st.status), TRUE);
    GtkWidget* box_ = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box_), 12);
    gtk_box_set_spacing(GTK_BOX(box_), 8);
    gtk_box_pack_start(GTK_BOX(box_), cols, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box_), st.status, FALSE, FALSE, 0);

    guint tick = g_timeout_add(33, +[](gpointer) -> gboolean {
        if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(st.walk))) { st.phase += .17; gtk_widget_queue_draw(st.view); }
        return G_SOURCE_CONTINUE;
    }, nullptr);
    gtk_widget_show_all(d);
    load_account();
    gtk_dialog_run(GTK_DIALOG(d));
    g_source_remove(tick);
    gtk_widget_destroy(d);
    for (auto* p : st.undo) g_object_unref(p);
    for (auto& c : st.capeCache) if (c.second) cairo_surface_destroy(c.second);
    if (st.skin) g_object_unref(st.skin);
    st = Studio{};
}
