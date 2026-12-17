// ==============================================================================
// render.cpp - Cairo custom renderers & 60fps choreographed motion
// ==============================================================================

#include "island_app.hpp"

namespace island {

gboolean IslandApp::draw_hover_bar(GtkWidget* widget, cairo_t* cr) {
    int w = std::max(1, gtk_widget_get_allocated_width(widget));
    int h = std::max(1, gtk_widget_get_allocated_height(widget));
    RGB pr = hex_to_rgb(palette_.primary);
    RGB tr = hex_to_rgb(palette_.teal);

    cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.35);
    cairo_rectangle(cr, 0, 0, w, 3);
    cairo_fill(cr);

    if (pomo_running_ && pomo_frac_ > 0.01) {
        RGB ac = pomo_is_break_ ? tr : pr;
        cairo_set_source_rgba(cr, ac.r, ac.g, ac.b, 0.85);
        cairo_rectangle(cr, 0, 0, std::max(2.0, w * pomo_frac_), 3);
        cairo_fill(cr);
    }

    if (show_started_at_ > 0.0 && show_delay_cur_ > 0) {
        double raw = (mono_now() - show_started_at_) / (show_delay_cur_ / 1000.0);
        double frac = std::clamp(raw, 0.0, 1.0);
        double eased = 1.0 - (1.0 - frac) * (1.0 - frac);
        double fill_w = std::max(4.0, w * eased);
        double x0 = (w - fill_w) / 2.0;
        cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 1.0);
        cairo_rectangle(cr, x0, 0, fill_w, h);
        cairo_fill(cr);

        RGB fg = hex_to_rgb(palette_.fg);
        cairo_set_source_rgba(cr, fg.r, fg.g, fg.b, 0.95);
        cairo_rectangle(cr, x0, 0, 2, h);
        cairo_rectangle(cr, std::max(0.0, x0 + fill_w - 2.0), 0, 2, h);
        cairo_fill(cr);
    }
    return FALSE;
}

gboolean IslandApp::draw_header_rail(GtkWidget* widget, cairo_t* cr) {
    int w = std::max(1, gtk_widget_get_allocated_width(widget));
    int h = std::max(1, gtk_widget_get_allocated_height(widget));
    RGB pr = hex_to_rgb(active_palette().primary);

    cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.16);
    cairo_rectangle(cr, 0, h - 1, w, 1);
    cairo_fill(cr);

    if (tab_ind_w_ > 1.0) {
        cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.95);
        cairo_rectangle(cr, tab_ind_x_, 0, tab_ind_w_, h);
        cairo_fill(cr);
    }

    if (hide_started_at_ > 0.0 && hide_delay_cur_ > 0) {
        double elapsed = mono_now() - hide_started_at_;
        double rem = std::clamp(1.0 - elapsed / (hide_delay_cur_ / 1000.0), 0.0, 1.0);
        double bar_w = w * rem;
        double x0 = (w - bar_w) / 2.0;
        RGB tr = hex_to_rgb(palette_.teal);
        cairo_set_source_rgba(cr, tr.r, tr.g, tr.b, 0.85);
        cairo_rectangle(cr, x0, 0, bar_w, h);
        cairo_fill(cr);
    }
    return FALSE;
}

gboolean IslandApp::draw_art_canvas(GtkWidget* widget, cairo_t* cr) {
    int w = std::max(1, gtk_widget_get_allocated_width(widget));
    int h = std::max(1, gtk_widget_get_allocated_height(widget));
    const Palette& pal = active_palette();
    RGB bg = hex_to_rgb(pal.bg_alt);
    cairo_set_source_rgba(cr, bg.r, bg.g, bg.b, 1.0);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_fill(cr);

    if (art_curr_pix_) {
        if (art_prev_pix_ && art_fade_alpha_ < 0.999) {
            double px = (w - gdk_pixbuf_get_width(art_prev_pix_)) / 2.0;
            double py = (h - gdk_pixbuf_get_height(art_prev_pix_)) / 2.0;
            gdk_cairo_set_source_pixbuf(cr, art_prev_pix_, px, py);
            cairo_paint_with_alpha(cr, std::max(0.0, 1.0 - art_fade_alpha_));
        }
        double cx = (w - gdk_pixbuf_get_width(art_curr_pix_)) / 2.0;
        double cy = (h - gdk_pixbuf_get_height(art_curr_pix_)) / 2.0;
        gdk_cairo_set_source_pixbuf(cr, art_curr_pix_, cx, cy);
        cairo_paint_with_alpha(cr, std::clamp(art_fade_alpha_, 0.0, 1.0));
        return FALSE;
    }

    RGB pr = hex_to_rgb(pal.primary);
    cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.18);
    cairo_set_line_width(cr, 1.0);
    for (int step : {16, 28}) {
        cairo_rectangle(cr, step + 0.5, step + 0.5, w - 2 * step - 1, h - 2 * step - 1);
    }
    cairo_stroke(cr);
    cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.75);
    cairo_rectangle(cr, w / 2.0 - 4.0, h / 2.0 - 4.0, 8.0, 8.0);
    cairo_fill(cr);
    return FALSE;
}

gboolean IslandApp::draw_eq_canvas(GtkWidget* widget, cairo_t* cr) {
    int w = std::max(1, gtk_widget_get_allocated_width(widget));
    int h = std::max(1, gtk_widget_get_allocated_height(widget));
    RGB pr = hex_to_rgb(active_palette().primary);
    constexpr int n_bars = 12;
    constexpr int bar_w = 3;
    constexpr int gap = 1;
    int total_w = n_bars * bar_w + (n_bars - 1) * gap;
    int x_start = std::max(0, (w - total_w) / 2);

    for (int i = 0; i < n_bars; ++i) {
        double lvl = eq_levels_[i];
        int bx = x_start + i * (bar_w + gap);
        int bh = std::max(2, static_cast<int>(std::round(lvl * (h - 2))));
        int by = h - bh;
        double alpha = (media_.status == "Playing") ? 0.92 : 0.28;
        cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, alpha);
        cairo_rectangle(cr, bx, by, bar_w, bh);
        cairo_fill(cr);

        double pk = eq_peaks_[i];
        if (pk > lvl + 0.06) {
            int py = std::max(0, h - static_cast<int>(std::round(pk * (h - 2))) - 2);
            cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.55);
            cairo_rectangle(cr, bx, py, bar_w, 1);
            cairo_fill(cr);
        }
    }
    return FALSE;
}

gboolean IslandApp::draw_pomo_rail(GtkWidget* widget, cairo_t* cr) {
    int w = std::max(1, gtk_widget_get_allocated_width(widget));
    int h = std::max(1, gtk_widget_get_allocated_height(widget));
    RGB pr = hex_to_rgb(pomo_is_break_ ? palette_.teal : palette_.primary);
    constexpr int n_seg = 24;
    constexpr int gap = 2;
    double seg_w = std::max(2.0, (w - (n_seg - 1) * gap) / static_cast<double>(n_seg));
    int active_n = static_cast<int>(pomo_frac_ * n_seg);
    double sub_frac = (pomo_frac_ * n_seg) - active_n;

    for (int i = 0; i < n_seg; ++i) {
        double sx = i * (seg_w + gap);
        if (i < active_n) {
            cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.92);
        } else if (i == active_n && pomo_running_) {
            cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.45 + 0.50 * sub_frac);
        } else {
            cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.14);
        }
        cairo_rectangle(cr, sx, 0, seg_w, h);
        cairo_fill(cr);
    }
    return FALSE;
}

gboolean IslandApp::draw_mini_meter(GtkWidget* widget, cairo_t* cr, int kind) {
    int w = std::max(1, gtk_widget_get_allocated_width(widget));
    int h = std::max(1, gtk_widget_get_allocated_height(widget));
    int pct = (kind == 0) ? sys_tel_.cpu_pct : ((kind == 1) ? sys_tel_.mem_pct : std::max(0, sys_tel_.bat_pct));
    std::string col = (kind != 2 && pct >= 85) ? palette_.error : palette_.primary;
    if (kind == 2 && pct > 0 && pct <= 20 && !sys_tel_.bat_charging) col = palette_.error;
    RGB pr = hex_to_rgb(col);
    constexpr int n_seg = 10;
    constexpr int gap = 2;
    double seg_w = std::max(2.0, (w - (n_seg - 1) * gap) / static_cast<double>(n_seg));
    int lit = static_cast<int>(std::round((pct / 100.0) * n_seg));
    for (int i = 0; i < n_seg; ++i) {
        double sx = i * (seg_w + gap);
        cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, i < lit ? 0.90 : 0.16);
        cairo_rectangle(cr, sx, 0, seg_w, h);
        cairo_fill(cr);
    }
    return FALSE;
}

gboolean IslandApp::draw_fs_backdrop(GtkWidget* widget, cairo_t* cr) {
    int w = std::max(1, gtk_widget_get_allocated_width(widget));
    int h = std::max(1, gtk_widget_get_allocated_height(widget));
    const Palette& pal = fs_palette();
    RGB bg = hex_to_rgb(pal.bg);
    RGB pr = hex_to_rgb(pal.primary);
    RGB sc = hex_to_rgb(pal.secondary);

    // Pure opaque deep obsidian canvas subtly tinted by the active song palette (zero window bleed)
    cairo_set_source_rgba(cr, bg.r * 0.68, bg.g * 0.68, bg.b * 0.68, 1.0);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_fill(cr);

    // Soft ambient gallery aura centered directly behind the 340px album cover
    double cx = w * 0.50 - 332.0;
    double cy = h * 0.43;
    double radius = std::min(w, h) * 0.68;
    cairo_pattern_t* aura = cairo_pattern_create_radial(cx, cy, 18.0, cx, cy, std::max(120.0, radius));
    double peak_a = media_.active ? 0.165 : 0.055;
    cairo_pattern_add_color_stop_rgba(aura, 0.0, pr.r, pr.g, pr.b, peak_a);
    cairo_pattern_add_color_stop_rgba(aura, 0.45, sc.r, sc.g, sc.b, peak_a * 0.42);
    cairo_pattern_add_color_stop_rgba(aura, 1.0, 0.0, 0.0, 0.0, 0.0);
    cairo_set_source(cr, aura);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_fill(cr);
    cairo_pattern_destroy(aura);

    // Subtle secondary ambient glow behind the active verse stage on the right
    if (media_.active && !synced_lines_.empty()) {
        double rcx = w * 0.50 + 212.0;
        double rcy = h * 0.45;
        double rrad = std::min(w, h) * 0.46;
        cairo_pattern_t* laura = cairo_pattern_create_radial(rcx, rcy, 12.0, rcx, rcy, std::max(80.0, rrad));
        cairo_pattern_add_color_stop_rgba(laura, 0.0, pr.r, pr.g, pr.b, 0.055);
        cairo_pattern_add_color_stop_rgba(laura, 1.0, 0.0, 0.0, 0.0, 0.0);
        cairo_set_source(cr, laura);
        cairo_rectangle(cr, 0, 0, w, h);
        cairo_fill(cr);
        cairo_pattern_destroy(laura);
    }

    // Delicate 1px vertical architectural divider centered between Song (left) and Lyrics (right)
    double div_x = std::round(w * 0.50 - 117.0) + 0.5;
    cairo_pattern_t* div_pat = cairo_pattern_create_linear(0, h * 0.18, 0, h * 0.82);
    cairo_pattern_add_color_stop_rgba(div_pat, 0.0, pr.r, pr.g, pr.b, 0.0);
    cairo_pattern_add_color_stop_rgba(div_pat, 0.5, pr.r, pr.g, pr.b, 0.16);
    cairo_pattern_add_color_stop_rgba(div_pat, 1.0, pr.r, pr.g, pr.b, 0.0);
    cairo_set_source(cr, div_pat);
    cairo_rectangle(cr, div_x, h * 0.18, 1.0, h * 0.64);
    cairo_fill(cr);
    cairo_pattern_destroy(div_pat);

    return FALSE;
}

gboolean IslandApp::draw_fs_art_canvas(GtkWidget* widget, cairo_t* cr) {
    int w = std::max(1, gtk_widget_get_allocated_width(widget));
    int h = std::max(1, gtk_widget_get_allocated_height(widget));
    const Palette& pal = fs_palette();
    RGB bg_alt = hex_to_rgb(pal.bg_alt);
    RGB pr = hex_to_rgb(pal.primary);

    // Gallery mat & 1px architectural hairline frame
    cairo_set_source_rgba(cr, bg_alt.r * 0.85, bg_alt.g * 0.85, bg_alt.b * 0.85, 0.94);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_fill(cr);

    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.36);
    cairo_rectangle(cr, 0.5, 0.5, w - 1.0, h - 1.0);
    cairo_stroke(cr);

    constexpr double inset = 6.0;
    double inner_w = std::max(4.0, w - 2.0 * inset);
    double inner_h = std::max(4.0, h - 2.0 * inset);

    auto paint_cover = [&](GdkPixbuf* pix, double alpha) {
        int pw = std::max(1, gdk_pixbuf_get_width(pix));
        int ph = std::max(1, gdk_pixbuf_get_height(pix));
        double sc = std::max(inner_w / static_cast<double>(pw), inner_h / static_cast<double>(ph));
        double dw = pw * sc;
        double dh = ph * sc;
        double ox = inset + (inner_w - dw) * 0.5;
        double oy = inset + (inner_h - dh) * 0.5;
        cairo_save(cr);
        cairo_rectangle(cr, inset, inset, inner_w, inner_h);
        cairo_clip(cr);
        cairo_translate(cr, ox, oy);
        cairo_scale(cr, sc, sc);
        gdk_cairo_set_source_pixbuf(cr, pix, 0.0, 0.0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
        cairo_paint_with_alpha(cr, std::clamp(alpha, 0.0, 1.0));
        cairo_restore(cr);
    };

    if (fs_art_curr_pix_) {
        if (fs_art_prev_pix_ && fs_art_fade_alpha_ < 0.999) {
            paint_cover(fs_art_prev_pix_, 1.0 - fs_art_fade_alpha_);
        }
        paint_cover(fs_art_curr_pix_, fs_art_fade_alpha_);
        cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.16);
        cairo_rectangle(cr, inset + 0.5, inset + 0.5, inner_w - 1.0, inner_h - 1.0);
        cairo_stroke(cr);
        return FALSE;
    }

    // Minimalist geometric vinyl-sleeve wireframe when no cover art is active
    cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.14);
    for (double f : {0.16, 0.30, 0.42}) {
        double pad = std::round(w * f) + 0.5;
        double span = std::max(2.0, w - 2.0 * pad);
        cairo_rectangle(cr, pad, pad, span, span);
    }
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.68);
    cairo_rectangle(cr, w * 0.5 - 6.0, h * 0.5 - 6.0, 12.0, 12.0);
    cairo_fill(cr);
    return FALSE;
}

gboolean IslandApp::draw_fs_eq_canvas(GtkWidget* widget, cairo_t* cr) {
    int w = std::max(1, gtk_widget_get_allocated_width(widget));
    int h = std::max(1, gtk_widget_get_allocated_height(widget));
    RGB pr = hex_to_rgb(fs_palette().primary);
    constexpr int n_bars = 12;
    constexpr int bar_w = 2;
    constexpr int gap = 6;
    int total_w = n_bars * bar_w + (n_bars - 1) * gap;
    int x_start = std::max(0, w - total_w);
    bool playing = media_.active && media_.status == "Playing";

    for (int i = 0; i < n_bars; ++i) {
        double lvl = playing ? eq_levels_[i] : 0.0;
        int bx = x_start + i * (bar_w + gap);
        int bh = playing ? std::max(2, static_cast<int>(std::round(lvl * h))) : 1;
        int by = (h - bh) / 2;
        cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, playing ? (0.32 + 0.40 * lvl) : 0.18);
        cairo_rectangle(cr, bx, by, bar_w, bh);
        cairo_fill(cr);
    }
    return FALSE;
}

gboolean IslandApp::draw_fs_lyrics_canvas(GtkWidget* widget, cairo_t* cr) {
    int w = std::max(1, gtk_widget_get_allocated_width(widget));
    int h = std::max(1, gtk_widget_get_allocated_height(widget));
    const Palette& pal = fs_palette();
    RGB pr = hex_to_rgb(pal.primary);
    RGB fg{0.955, 0.968, 0.985};
    RGB dim{0.62 + 0.12 * pr.r, 0.66 + 0.12 * pr.g, 0.72 + 0.12 * pr.b};

    fs_lyric_hits_.clear();
    double now = mono_now();
    double intro_raw = std::clamp((now - fs_intro_started_) / 0.50, 0.0, 1.0);
    double intro_ease = 1.0 - std::pow(1.0 - intro_raw, 4.0);

    cairo_push_group(cr);

    if (!synced_lines_.empty()) {
        size_t n = synced_lines_.size();
        if (fs_line_focus_.size() != n) fs_line_focus_.assign(n, 0.0);
        if (fs_line_hover_.size() != n) fs_line_hover_.assign(n, 0.0);

        PangoLayout* layout = pango_cairo_create_layout(cr);
        PangoFontDescription* fdesc = pango_font_description_new();
        pango_font_description_set_family(fdesc, "Adwaita Sans, Open Sans, Noto Sans, Cantarell, Sans");
        pango_font_description_set_size(fdesc, 17 * PANGO_SCALE);
        int wrap_px = std::max(180, static_cast<int>((w - 64.0) / 1.18));
        pango_layout_set_width(layout, wrap_px * PANGO_SCALE);
        pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_spacing(layout, 4 * PANGO_SCALE);

        std::vector<double> line_y(n, 0.0);
        std::vector<double> line_rh(n, 0.0);
        double cur_y = 0.0;
        for (size_t i = 0; i < n; ++i) {
            double f = fs_line_focus_[i];
            double sc = 1.0 + 0.17 * f;
            pango_font_description_set_weight(fdesc, f > 0.40 ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_MEDIUM);
            pango_layout_set_font_description(layout, fdesc);
            pango_layout_set_text(layout, synced_lines_[i].second.c_str(), -1);
            int lw = 0, lh = 0;
            pango_layout_get_pixel_size(layout, &lw, &lh);
            double rh = std::max(20.0, static_cast<double>(lh) * sc);
            line_y[i] = cur_y;
            line_rh[i] = rh;
            cur_y += rh + (22.0 + 12.0 * f);
        }

        int anchor_idx = std::clamp(active_lyric_idx_, 0, static_cast<int>(n) - 1);
        fs_target_scroll_y_ = line_y[anchor_idx] + line_rh[anchor_idx] * 0.5;
        if (!fs_scroll_inited_) {
            fs_scroll_y_ = fs_target_scroll_y_;
            fs_scroll_inited_ = true;
        }

        double focal_y = h * 0.43;
        double pos = current_playback_pos();

        // Rhythmic intro dots while waiting for the opening vocal verse
        if (active_lyric_idx_ < 0 && synced_lines_[0].first > 0.8) {
            double dots_y = focal_y + (line_y[0] - 32.0 - fs_scroll_y_);
            for (int k = 0; k < 3; ++k) {
                double pulse = 0.5 + 0.5 * std::sin(now * 3.8 - k * 0.85);
                cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, (0.22 + 0.65 * pulse) * intro_ease);
                cairo_rectangle(cr, 24.0 + k * 12.0, dots_y, 5.0, 5.0);
                cairo_fill(cr);
            }
        }

        for (size_t i = 0; i < n; ++i) {
            double f = fs_line_focus_[i];
            double hv = fs_line_hover_[i];
            double sc = 1.0 + 0.17 * f + 0.025 * hv * (1.0 - f);

            double dist_idx = std::min(7.0, std::abs(static_cast<double>(static_cast<int>(i) - anchor_idx)));
            double l_intro = std::clamp((intro_raw - dist_idx * 0.045) / 0.70, 0.0, 1.0);
            double l_ease = 1.0 - std::pow(1.0 - l_intro, 3.0);
            double intro_dy = (1.0 - l_ease) * 20.0;

            double sy = focal_y + (line_y[i] - fs_scroll_y_) + intro_dy;
            double rh = line_rh[i];
            if (sy + rh < -28.0 || sy > h + 28.0) continue;

            fs_lyric_hits_.push_back({sy - 8.0, sy + rh + 8.0, synced_lines_[i].first, static_cast<int>(i)});

            double sx = 24.0 + 14.0 * f + 4.0 * hv * (1.0 - f);
            double dy_norm = std::abs((sy + rh * 0.5) - focal_y) / (h * 0.54);
            double dist_fade = std::clamp(1.0 - 0.62 * dy_norm * dy_norm, 0.12, 1.0);

            pango_font_description_set_weight(fdesc, f > 0.40 ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_MEDIUM);
            pango_layout_set_font_description(layout, fdesc);
            pango_layout_set_text(layout, synced_lines_[i].second.c_str(), -1);

            // 1. Animated left vertical indicator bar
            if (f > 0.015) {
                double bh = std::max(3.0, rh * (0.26 + 0.74 * f));
                double by = sy + (rh - bh) * 0.5;
                cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.18 * f * l_ease);
                cairo_rectangle(cr, 4.5, by - 2.0, 5.5, bh + 4.0);
                cairo_fill(cr);
                cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.96 * f * l_ease);
                cairo_rectangle(cr, 6.0, by, 2.5, bh);
                cairo_fill(cr);
            }

            // 2. Base verse typography
            double tr = fg.r, tg = fg.g, tb = fg.b;
            double ta = 0.62;
            if (static_cast<int>(i) < active_lyric_idx_) {
                double mix = std::clamp(std::max(f, hv * 0.80), 0.0, 1.0);
                tr = dim.r + (fg.r - dim.r) * mix;
                tg = dim.g + (fg.g - dim.g) * mix;
                tb = dim.b + (fg.b - dim.b) * mix;
                ta = (0.38 + 0.50 * f + 0.36 * hv) * dist_fade * l_ease;
            } else if (static_cast<int>(i) == active_lyric_idx_) {
                ta = (0.50 + 0.34 * f) * l_ease;
            } else {
                ta = (0.62 + 0.30 * f + 0.28 * hv) * dist_fade * l_ease;
            }

            cairo_save(cr);
            cairo_translate(cr, sx, sy);
            cairo_scale(cr, sc, sc);
            cairo_set_source_rgba(cr, tr, tg, tb, std::clamp(ta, 0.0, 1.0));
            pango_cairo_show_layout(cr, layout);
            cairo_restore(cr);

            // 3. Live karaoke gradient sweep across active verse (smoothly cooling on outgoing verse)
            if (f > 0.035) {
                double vprog = 1.0;
                if (static_cast<int>(i) == active_lyric_idx_) {
                    double t0 = synced_lines_[i].first;
                    double t1 = (i + 1 < n) ? synced_lines_[i + 1].first
                                            : (media_.length > t0 ? media_.length : t0 + 5.0);
                    double span = std::clamp(t1 - t0, 0.65, 9.0);
                    vprog = std::clamp((pos - t0) / span, 0.0, 1.0);
                } else if (static_cast<int>(i) > active_lyric_idx_) {
                    vprog = 0.0;
                }

                if (vprog > 0.002) {
                    int n_sub = std::max(1, pango_layout_get_line_count(layout));
                    PangoLayoutIter* iter = pango_layout_get_iter(layout);
                    for (int k = 0; k < n_sub; ++k) {
                        PangoRectangle ink_r{}, log_r{};
                        pango_layout_iter_get_line_extents(iter, &ink_r, &log_r);
                        double lx = static_cast<double>(log_r.x) / PANGO_SCALE;
                        double ly = static_cast<double>(log_r.y) / PANGO_SCALE;
                        double lw = std::max(1.0, static_cast<double>(log_r.width) / PANGO_SCALE);
                        double lh = static_cast<double>(log_r.height) / PANGO_SCALE;
                        double sub_p = std::clamp(vprog * n_sub - static_cast<double>(k), 0.0, 1.0);

                        if (sub_p > 0.002) {
                            cairo_save(cr);
                            cairo_translate(cr, sx, sy);
                            cairo_scale(cr, sc, sc);
                            cairo_rectangle(cr, lx - 2.0, ly - 4.0, lw * sub_p + 18.0, lh + 8.0);
                            cairo_clip(cr);

                            // Soft ambient glow behind sung syllables
                            cairo_save(cr);
                            cairo_translate(cr, 0.6, 0.8);
                            cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.16 * f * l_ease);
                            pango_cairo_show_layout(cr, layout);
                            cairo_restore(cr);

                            if (sub_p >= 0.995) {
                                cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.98 * f * l_ease);
                            } else {
                                double edge = lx + lw * sub_p;
                                cairo_pattern_t* sweep = cairo_pattern_create_linear(edge - 14.0, 0.0, edge + 14.0, 0.0);
                                cairo_pattern_add_color_stop_rgba(sweep, 0.0, pr.r, pr.g, pr.b, 0.98 * f * l_ease);
                                cairo_pattern_add_color_stop_rgba(sweep, 1.0, pr.r, pr.g, pr.b, 0.0);
                                cairo_set_source(cr, sweep);
                                pango_cairo_show_layout(cr, layout);
                                cairo_pattern_destroy(sweep);
                                cairo_restore(cr);
                                if (!pango_layout_iter_next_line(iter)) break;
                                continue;
                            }
                            pango_cairo_show_layout(cr, layout);
                            cairo_restore(cr);
                        }
                        if (!pango_layout_iter_next_line(iter)) break;
                    }
                    pango_layout_iter_free(iter);
                }
            }

            // 4. Subtle hover timestamp preview for click-to-seek
            if (hv > 0.12 && static_cast<int>(i) != active_lyric_idx_) {
                PangoLayout* tlay = pango_cairo_create_layout(cr);
                PangoFontDescription* tf = pango_font_description_from_string("JetBrainsMono Nerd Font 9.5");
                pango_layout_set_font_description(tlay, tf);
                std::string ts_str = format_mmss(synced_lines_[i].first);
                pango_layout_set_text(tlay, ts_str.c_str(), -1);
                int tw = 0, th = 0;
                pango_layout_get_pixel_size(tlay, &tw, &th);
                cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, 0.68 * hv * l_ease);
                cairo_move_to(cr, w - tw - 6.0, sy + (rh - th) * 0.5);
                pango_cairo_show_layout(cr, tlay);
                pango_font_description_free(tf);
                g_object_unref(tlay);
            }
        }

        pango_font_description_free(fdesc);
        g_object_unref(layout);
    } else if (!fs_plain_text_.empty()) {
        PangoLayout* layout = pango_cairo_create_layout(cr);
        PangoFontDescription* fdesc = pango_font_description_new();
        pango_font_description_set_family(fdesc, "Adwaita Sans, Open Sans, Noto Sans, Cantarell, Sans");
        pango_font_description_set_size(fdesc, 16 * PANGO_SCALE);
        pango_layout_set_font_description(layout, fdesc);
        pango_layout_set_width(layout, std::max(180, w - 48) * PANGO_SCALE);
        pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_spacing(layout, 8 * PANGO_SCALE);
        pango_layout_set_text(layout, fs_plain_text_.c_str(), -1);

        int lw = 0, lh = 0;
        pango_layout_get_pixel_size(layout, &lw, &lh);
        fs_plain_max_scroll_ = std::max(0.0, static_cast<double>(lh) - (h - 110.0));
        fs_plain_scroll_y_ = std::clamp(fs_plain_scroll_y_, 0.0, fs_plain_max_scroll_);

        cairo_set_source_rgba(cr, fg.r, fg.g, fg.b, 0.80 * intro_ease);
        cairo_move_to(cr, 24.0, 52.0 - fs_plain_scroll_y_ + (1.0 - intro_ease) * 18.0);
        pango_cairo_show_layout(cr, layout);

        pango_font_description_free(fdesc);
        g_object_unref(layout);
    } else {
        double mid_y = h * 0.46 + (1.0 - intro_ease) * 14.0;
        for (int k = 0; k < 3; ++k) {
            double pulse = (media_.active && media_.status == "Playing")
                ? (0.5 + 0.5 * std::sin(now * 2.8 - k * 0.8))
                : 0.25;
            cairo_set_source_rgba(cr, pr.r, pr.g, pr.b, (0.18 + 0.45 * pulse) * intro_ease);
            cairo_rectangle(cr, 24.0 + k * 12.0, mid_y - 20.0, 5.0, 5.0);
            cairo_fill(cr);
        }

        PangoLayout* layout = pango_cairo_create_layout(cr);
        PangoFontDescription* fdesc = pango_font_description_new();
        pango_font_description_set_family(fdesc, "Adwaita Sans, Open Sans, Noto Sans, Cantarell, Sans");
        pango_font_description_set_size(fdesc, 16 * PANGO_SCALE);
        pango_layout_set_font_description(layout, fdesc);
        pango_layout_set_text(layout, fs_status_msg_.c_str(), -1);
        cairo_set_source_rgba(cr, dim.r, dim.g, dim.b, 0.56 * intro_ease);
        cairo_move_to(cr, 24.0, mid_y);
        pango_cairo_show_layout(cr, layout);
        pango_font_description_free(fdesc);
        g_object_unref(layout);
    }

    cairo_pop_group_to_source(cr);
    cairo_pattern_t* fade = cairo_pattern_create_linear(0.0, 0.0, 0.0, h);
    cairo_pattern_add_color_stop_rgba(fade, 0.00, 0.0, 0.0, 0.0, 0.0);
    cairo_pattern_add_color_stop_rgba(fade, 0.12, 0.0, 0.0, 0.0, 1.0);
    cairo_pattern_add_color_stop_rgba(fade, 0.86, 0.0, 0.0, 0.0, 1.0);
    cairo_pattern_add_color_stop_rgba(fade, 1.00, 0.0, 0.0, 0.0, 0.0);
    cairo_mask(cr, fade);
    cairo_pattern_destroy(fade);

    return FALSE;
}

void IslandApp::ensure_fs_anim_loop() {
    if (fullscreen_ && !fs_anim_id_) {
        fs_anim_id_ = main_timeout(16, [this]() { return step_fs_anim(); });
    }
}

bool IslandApp::step_fs_anim() {
    if (!fullscreen_) {
        fs_anim_id_ = 0;
        return false;
    }
    double pos = current_playback_pos();
    if (media_.active) {
        sync_lyric_highlight(pos);
    }

    size_t n = synced_lines_.size();
    if (fs_line_focus_.size() != n) fs_line_focus_.assign(n, 0.0);
    if (fs_line_hover_.size() != n) fs_line_hover_.assign(n, 0.0);

    for (size_t i = 0; i < n; ++i) {
        double tf = (static_cast<int>(i) == active_lyric_idx_) ? 1.0 : 0.0;
        fs_line_focus_[i] += (tf - fs_line_focus_[i]) * 0.18;
        if (std::abs(tf - fs_line_focus_[i]) < 0.002) fs_line_focus_[i] = tf;

        double th = (static_cast<int>(i) == fs_hover_idx_) ? 1.0 : 0.0;
        fs_line_hover_[i] += (th - fs_line_hover_[i]) * 0.25;
        if (std::abs(th - fs_line_hover_[i]) < 0.002) fs_line_hover_[i] = th;
    }

    if (mono_now() >= fs_manual_until_ && std::abs(fs_manual_offset_) > 0.25) {
        fs_manual_offset_ *= 0.88;
        if (std::abs(fs_manual_offset_) <= 0.25) fs_manual_offset_ = 0.0;
    }

    if (fs_scroll_inited_) {
        double goal = fs_target_scroll_y_ + fs_manual_offset_;
        fs_scroll_y_ += (goal - fs_scroll_y_) * 0.15;
    }

    if (fs_lyrics_canvas_) gtk_widget_queue_draw(fs_lyrics_canvas_);
    return true;
}

gboolean IslandApp::on_fs_lyrics_motion(GtkWidget* widget, GdkEventMotion* ev) {
    if (ev) handle_pointer_motion(ev->x_root, ev->y_root);
    if (cursor_hidden_) return FALSE;
    int hit = -1;
    for (const auto& h : fs_lyric_hits_) {
        if (ev->y >= h.y0 && ev->y <= h.y1) {
            hit = h.idx;
            break;
        }
    }
    if (hit != fs_hover_idx_) {
        fs_hover_idx_ = hit;
        if (GdkWindow* gw = gtk_widget_get_window(widget)) {
            GdkDisplay* disp = gdk_window_get_display(gw);
            GdkCursor* cur = hit >= 0 ? gdk_cursor_new_from_name(disp, "pointer") : nullptr;
            gdk_window_set_cursor(gw, cur);
            if (cur) g_object_unref(cur);
        }
    }
    return FALSE;
}

gboolean IslandApp::on_fs_lyrics_leave(GtkWidget* widget) {
    fs_hover_idx_ = -1;
    if (GdkWindow* gw = gtk_widget_get_window(widget)) {
        gdk_window_set_cursor(gw, nullptr);
    }
    return FALSE;
}

gboolean IslandApp::on_fs_lyrics_press(GdkEventButton* ev) {
    if (!ev || ev->button != 1) return FALSE;
    for (const auto& h : fs_lyric_hits_) {
        if (ev->y >= h.y0 && ev->y <= h.y1) {
            fs_manual_offset_ = 0.0;
            fs_manual_until_ = 0.0;
            seek_to(h.ts);
            return TRUE;
        }
    }
    return FALSE;
}

gboolean IslandApp::on_fs_lyrics_scroll(GdkEventScroll* ev) {
    if (!ev) return FALSE;
    double delta = 0.0;
    if (ev->direction == GDK_SCROLL_UP) delta = -52.0;
    else if (ev->direction == GDK_SCROLL_DOWN) delta = 52.0;
    else if (ev->direction == GDK_SCROLL_SMOOTH) {
        gdouble dx = 0.0, dy = 0.0;
        if (gdk_event_get_scroll_deltas(reinterpret_cast<const GdkEvent*>(ev), &dx, &dy)) {
            delta = dy * 42.0;
        }
    }
    if (std::abs(delta) > 0.1) {
        if (!synced_lines_.empty()) {
            fs_manual_offset_ = std::clamp(fs_manual_offset_ + delta, -1200.0, 1200.0);
            fs_manual_until_ = mono_now() + 3.4;
        } else if (!fs_plain_text_.empty()) {
            fs_plain_scroll_y_ = std::clamp(fs_plain_scroll_y_ + delta, 0.0, fs_plain_max_scroll_);
        }
        if (fs_lyrics_canvas_) gtk_widget_queue_draw(fs_lyrics_canvas_);
    }
    return TRUE;
}

void IslandApp::schedule_tab_indicator_sync() {
    main_idle([this]() { sync_tab_indicator_target(); });
}

void IslandApp::sync_tab_indicator_target() {
    std::string tab = current_tab();
    GtkWidget* btn = btn_tab_spotify_;
    if (tab == "pomodoro") btn = btn_tab_pomo_;
    else if (tab == "localsend") btn = btn_tab_ls_;
    else if (tab == "sys") btn = btn_tab_sys_;

    GtkAllocation alloc{};
    gtk_widget_get_allocation(btn, &alloc);
    if (alloc.width <= 2) return;
    gint wx = 0, wy = 0;
    double tx = gtk_widget_translate_coordinates(btn, outer_, 0, 0, &wx, &wy) ? static_cast<double>(wx) : static_cast<double>(alloc.x);
    double tw = static_cast<double>(alloc.width);
    tab_target_x_ = tx;
    tab_target_w_ = tw;
    if (tab_ind_w_ <= 2.0 || !expanded_) {
        tab_ind_x_ = tx;
        tab_ind_w_ = tw;
        gtk_widget_queue_draw(rail_canvas_);
        return;
    }
    if (!tab_anim_id_) {
        tab_anim_id_ = main_timeout(16, [this]() {
            double dx = tab_target_x_ - tab_ind_x_;
            double dw = tab_target_w_ - tab_ind_w_;
            if (std::abs(dx) < 0.6 && std::abs(dw) < 0.6) {
                tab_ind_x_ = tab_target_x_;
                tab_ind_w_ = tab_target_w_;
                gtk_widget_queue_draw(rail_canvas_);
                tab_anim_id_ = 0;
                return false;
            }
            tab_ind_x_ += dx * 0.34;
            tab_ind_w_ += dw * 0.34;
            gtk_widget_queue_draw(rail_canvas_);
            return true;
        });
    }
}

void IslandApp::ensure_eq_loop() {
    bool vis = (expanded_ && current_tab() == "spotify") || fullscreen_;
    bool should_run = vis && media_.active && media_.status == "Playing";
    if (should_run && !eq_anim_id_) {
        eq_anim_id_ = main_timeout(42, [this]() { return step_eq_anim(); });
    }
}

bool IslandApp::step_eq_anim() {
    bool vis = (expanded_ && current_tab() == "spotify") || fullscreen_;
    bool playing = vis && media_.active && media_.status == "Playing";
    if (playing) {
        eq_phase_ += 0.36;
        double t = eq_phase_;
        for (size_t i = 0; i < eq_levels_.size(); ++i) {
            double w1 = std::sin(t * (1.15 + i * 0.17) + i * 0.7);
            double w2 = std::cos(t * (1.85 - i * 0.09) + i * 1.3);
            double beat = 0.55 + 0.45 * std::abs(std::sin(t * 0.62));
            double center_bias = 1.0 - std::abs(static_cast<double>(i) - 5.5) * 0.07;
            double raw = ((w1 * 0.55 + w2 * 0.45) * 0.5 + 0.5) * beat * center_bias;
            double target = std::clamp(raw * 1.15, 0.14, 1.0);
            double nl = eq_levels_[i] + (target - eq_levels_[i]) * 0.52;
            eq_levels_[i] = nl;
            if (nl > eq_peaks_[i]) eq_peaks_[i] = nl;
            else eq_peaks_[i] = std::max(0.0, eq_peaks_[i] - 0.035);
        }
        if (expanded_ && eq_canvas_) gtk_widget_queue_draw(eq_canvas_);
        if (fullscreen_ && fs_eq_canvas_) gtk_widget_queue_draw(fs_eq_canvas_);
        return true;
    }
    bool alive = false;
    for (size_t i = 0; i < eq_levels_.size(); ++i) {
        double nl = eq_levels_[i] * 0.68;
        double npk = eq_peaks_[i] * 0.65;
        if (nl > 0.03 || npk > 0.03) {
            eq_levels_[i] = nl;
            eq_peaks_[i] = npk;
            alive = true;
        } else {
            eq_levels_[i] = 0.0;
            eq_peaks_[i] = 0.0;
        }
    }
    if (expanded_ && eq_canvas_) gtk_widget_queue_draw(eq_canvas_);
    if (fullscreen_ && fs_eq_canvas_) gtk_widget_queue_draw(fs_eq_canvas_);
    if (!alive) {
        eq_anim_id_ = 0;
        return false;
    }
    return true;
}

void IslandApp::start_art_crossfade(GdkPixbuf* new_pix) {
    if (art_fade_id_) { g_source_remove(art_fade_id_); art_fade_id_ = 0; }
    if (!art_curr_pix_ || !new_pix) {
        g_clear_object(&art_prev_pix_);
        g_clear_object(&art_curr_pix_);
        if (new_pix) art_curr_pix_ = static_cast<GdkPixbuf*>(g_object_ref(new_pix));
        art_fade_alpha_ = 1.0;
        gtk_widget_queue_draw(art_canvas_);
        return;
    }
    g_clear_object(&art_prev_pix_);
    art_prev_pix_ = art_curr_pix_; // transfer ref
    art_curr_pix_ = static_cast<GdkPixbuf*>(g_object_ref(new_pix));
    art_fade_alpha_ = 0.08;
    art_fade_id_ = main_timeout(18, [this]() {
        art_fade_alpha_ = std::min(1.0, art_fade_alpha_ + 0.14);
        gtk_widget_queue_draw(art_canvas_);
        if (art_fade_alpha_ >= 1.0) {
            g_clear_object(&art_prev_pix_);
            art_fade_id_ = 0;
            return false;
        }
        return true;
    });
}

void IslandApp::start_fs_art_crossfade(GdkPixbuf* new_pix) {
    if (fs_art_fade_id_) { g_source_remove(fs_art_fade_id_); fs_art_fade_id_ = 0; }
    auto queue_fs_art = [this]() {
        if (fs_art_canvas_) gtk_widget_queue_draw(fs_art_canvas_);
    };
    if (!fs_art_curr_pix_ || !new_pix) {
        g_clear_object(&fs_art_prev_pix_);
        g_clear_object(&fs_art_curr_pix_);
        if (new_pix) fs_art_curr_pix_ = static_cast<GdkPixbuf*>(g_object_ref(new_pix));
        fs_art_fade_alpha_ = 1.0;
        queue_fs_art();
        return;
    }
    g_clear_object(&fs_art_prev_pix_);
    fs_art_prev_pix_ = fs_art_curr_pix_;
    fs_art_curr_pix_ = static_cast<GdkPixbuf*>(g_object_ref(new_pix));
    fs_art_fade_alpha_ = 0.06;
    fs_art_fade_id_ = main_timeout(18, [this, queue_fs_art]() {
        fs_art_fade_alpha_ = std::min(1.0, fs_art_fade_alpha_ + 0.10);
        queue_fs_art();
        if (fs_art_fade_alpha_ >= 1.0) {
            g_clear_object(&fs_art_prev_pix_);
            fs_art_fade_id_ = 0;
            return false;
        }
        return true;
    });
}

} // namespace island
