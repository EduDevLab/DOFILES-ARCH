// ==============================================================================
// spotify.cpp - Spotify media actions, lyrics & album art handling
// ==============================================================================

#include "island_app.hpp"

namespace island {

void IslandApp::media_action(const std::string& action) {
    std::string player = media_.player_raw;
    std::thread([this, action, player]() {
        std::string p = player.empty() ? pick_active_player() : player;
        if (!p.empty()) {
            playerctl_cmd({action}, p);
            MediaState st = get_media_state();
            main_idle([this, st]() { apply_polled_data(st, ls_running_); });
        }
    }).detach();
}

void IslandApp::open_spotify() {
    if (!pinned_) set_expanded(false);
    if (hypr::has_bin("hyprctl")) {
        hypr::spawn_detached({"hyprctl", "dispatch", "hl.dsp.workspace.toggle_special(\"spotify\")"});
    } else if (hypr::has_bin("spotify")) {
        hypr::spawn_detached({"spotify"});
    }
}

gboolean IslandApp::on_seek_end() {
    seeking_ = false;
    if (!media_.player_raw.empty() && media_.length > 0.0) {
        double target_sec = gtk_range_get_value(GTK_RANGE(scale_pos_));
        media_.position = target_sec;
        media_.polled_at = mono_now();
        std::string player = media_.player_raw;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f", target_sec);
        std::string pos_s(buf);
        std::thread([player, pos_s]() { playerctl_cmd({"position", pos_s}, player); }).detach();
    }
    if (!hovering_) schedule_hide();
    manual_scroll_until_ = 0.0;
    fs_manual_offset_ = 0.0;
    fs_manual_until_ = 0.0;
    request_lyric_resync();
    return FALSE;
}

gboolean IslandApp::on_fs_seek_end() {
    fs_seeking_ = false;
    if (!media_.player_raw.empty() && media_.length > 0.0) {
        double target_sec = gtk_range_get_value(GTK_RANGE(fs_scale_pos_));
        media_.position = target_sec;
        media_.polled_at = mono_now();
        std::string player = media_.player_raw;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f", target_sec);
        std::string pos_s(buf);
        std::thread([player, pos_s]() { playerctl_cmd({"position", pos_s}, player); }).detach();
    }
    manual_scroll_until_ = 0.0;
    fs_manual_offset_ = 0.0;
    fs_manual_until_ = 0.0;
    sync_lyric_highlight(current_playback_pos());
    request_lyric_resync();
    return FALSE;
}

void IslandApp::toggle_lyrics() {
    lyrics_visible_ = !lyrics_visible_;
    gtk_button_set_label(GTK_BUTTON(btn_lyrics_toggle_),
        (lyrics_visible_ ? t("󰄬 Letras", "󰄬 Lyrics") : t("󰄬 +Letras", "󰄬 +Lyrics")).c_str());
    int full_h = cfg_.lyrics_height;
    double t0 = mono_now();
    bool opening = lyrics_visible_;
    if (opening) {
        gtk_widget_set_size_request(lyrics_scroll_, -1, 6);
        gtk_widget_set_visible(lyrics_wrap_, TRUE);
    }
    main_timeout(16, [this, t0, full_h, opening]() {
        if (lyrics_visible_ != opening) return false;
        double frac = std::min(1.0, (mono_now() - t0) / 0.145);
        double eased = opening ? (1.0 - std::pow(1.0 - frac, 3.0)) : (1.0 - frac * frac);
        int cur_h = std::max(4, static_cast<int>(std::round(full_h * eased)));
        gtk_widget_set_size_request(lyrics_scroll_, -1, cur_h);
        resize_window();
        if (frac >= 1.0) {
            if (opening) {
                gtk_widget_set_size_request(lyrics_scroll_, -1, full_h);
                request_lyric_resync();
            } else {
                gtk_widget_set_visible(lyrics_wrap_, FALSE);
                gtk_widget_set_size_request(lyrics_scroll_, -1, full_h);
            }
            resize_window();
            return false;
        }
        return true;
    });
}

void IslandApp::force_reload_lyrics() {
    if (!media_.active) return;
    gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Letras", "󰄬  Lyrics").c_str());
    set_lyrics_message(t("Cargando...", "Loading..."));
    load_track_assets_async(current_track_key_, media_.artist, media_.title, media_.album, media_.length, "", true);
}

double IslandApp::current_playback_pos() const {
    double pos = media_.position;
    if (media_.active && media_.status == "Playing") {
        pos += std::max(0.0, mono_now() - media_.polled_at);
        if (std::isfinite(media_.length) && media_.length > 0.5) {
            pos = std::min(pos, media_.length);
        }
    }
    return std::max(0.0, pos);
}

void IslandApp::smooth_scroll_to(double target_y) {
    if (mono_now() < manual_scroll_until_) return;
    GtkAdjustment* vadj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(lyrics_scroll_));
    if (!vadj) return;
    double max_y = std::max(0.0, gtk_adjustment_get_upper(vadj) - gtk_adjustment_get_page_size(vadj));
    scroll_target_ = std::clamp(target_y, 0.0, max_y);
    if (scroll_anim_id_) return;

    scroll_anim_id_ = main_timeout(16, [this]() {
        GtkAdjustment* adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(lyrics_scroll_));
        if (!adj) { scroll_anim_id_ = 0; return false; }
        double cur = gtk_adjustment_get_value(adj);
        double diff = scroll_target_ - cur;
        if (std::abs(diff) < 1.2) {
            gtk_adjustment_set_value(adj, scroll_target_);
            scroll_anim_id_ = 0;
            return false;
        }
        gtk_adjustment_set_value(adj, cur + diff * 0.28);
        return true;
    });
}

void IslandApp::request_lyric_resync() {
    if (!synced_lines_.empty() && !lyric_widgets_.empty()) {
        lyric_scroll_pending_ = true;
        main_idle([this]() { try_scroll_to_active_lyric(); });
    }
}

void IslandApp::try_scroll_to_active_lyric() {
    if (!lyric_scroll_pending_ || !expanded_ || !lyrics_visible_ || current_tab() != "spotify") return;
    if (active_lyric_idx_ < 0 || active_lyric_idx_ >= static_cast<int>(lyric_widgets_.size())) return;
    GtkWidget* btn = lyric_widgets_[active_lyric_idx_].first;
    if (!gtk_widget_get_realized(btn) || !gtk_widget_get_realized(lyrics_vbox_)) return;
    GtkAdjustment* vadj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(lyrics_scroll_));
    if (!vadj || gtk_adjustment_get_page_size(vadj) <= 10.0) return;

    int btn_h = gtk_widget_get_allocated_height(btn);
    gint cx = 0, cy = 0;
    if (btn_h <= 4 || !gtk_widget_translate_coordinates(btn, lyrics_vbox_, 0, 0, &cx, &cy)) return;
    if (active_lyric_idx_ > 0 && (cy <= 0 || gtk_adjustment_get_upper(vadj) <= gtk_adjustment_get_page_size(vadj))) {
        return;
    }
    double target = cy - (gtk_adjustment_get_page_size(vadj) / 2.0) + (btn_h / 2.0);
    smooth_scroll_to(target);
    lyric_scroll_pending_ = false;
}

void IslandApp::clear_container(GtkWidget* container) {
    GList* children = gtk_container_get_children(GTK_CONTAINER(container));
    for (GList* l = children; l != nullptr; l = l->next) {
        gtk_widget_destroy(GTK_WIDGET(l->data));
    }
    g_list_free(children);
}

void IslandApp::clear_lyrics_box() {
    clear_container(lyrics_vbox_);
    lyric_widgets_.clear();
    fs_lyric_hits_.clear();
    fs_line_focus_.clear();
    fs_line_hover_.clear();
    fs_hover_idx_ = -1;
    fs_scroll_inited_ = false;
    fs_manual_offset_ = 0.0;
    fs_manual_until_ = 0.0;
    fs_plain_text_.clear();
    fs_plain_scroll_y_ = 0.0;
    fs_plain_max_scroll_ = 0.0;
    fs_is_instrumental_ = false;
    active_lyric_idx_ = -1;
    lyric_scroll_pending_ = false;
    lyrics_source_.clear();
}

void IslandApp::set_lyrics_message(const std::string& msg) {
    clear_lyrics_box();
    fs_status_msg_ = msg;
    fs_intro_started_ = mono_now();
    GtkWidget* lbl = gtk_label_new(msg.c_str());
    gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
    gtk_label_set_justify(GTK_LABEL(lbl), GTK_JUSTIFY_CENTER);
    add_css_class(lbl, "lyric-next");
    gtk_box_pack_start(GTK_BOX(lyrics_vbox_), lbl, TRUE, TRUE, 18);
    gtk_widget_show_all(lyrics_vbox_);
    if (fs_lyrics_canvas_) gtk_widget_queue_draw(fs_lyrics_canvas_);
}

void IslandApp::seek_to(double seconds) {
    if (media_.player_raw.empty()) return;
    media_.position = seconds;
    media_.polled_at = mono_now();
    manual_scroll_until_ = 0.0;
    fs_manual_offset_ = 0.0;
    fs_manual_until_ = 0.0;
    sync_lyric_highlight(seconds);
    request_lyric_resync();
    if (fs_lyrics_canvas_) gtk_widget_queue_draw(fs_lyrics_canvas_);
    std::string player = media_.player_raw;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f", seconds);
    std::string pos_s(buf);
    std::thread([player, pos_s]() { playerctl_cmd({"position", pos_s}, player); }).detach();
}

void IslandApp::sync_lyric_highlight(double pos) {
    if (synced_lines_.empty() || lyric_widgets_.empty()) return;
    int idx = -1;
    for (size_t i = 0; i < synced_lines_.size(); ++i) {
        if (synced_lines_[i].first <= pos + 0.25) idx = static_cast<int>(i);
        else break;
    }
    if (idx != active_lyric_idx_) {
        active_lyric_idx_ = idx;
        for (size_t i = 0; i < lyric_widgets_.size(); ++i) {
            GtkWidget* btn = lyric_widgets_[i].first;
            GtkWidget* lbl = lyric_widgets_[i].second;
            remove_css_class(btn, "active");
            remove_css_class(lbl, "lyric-past");
            remove_css_class(lbl, "lyric-active");
            remove_css_class(lbl, "lyric-next");
            if (static_cast<int>(i) < idx) {
                add_css_class(lbl, "lyric-past");
            } else if (static_cast<int>(i) == idx) {
                add_css_class(btn, "active");
                add_css_class(lbl, "lyric-active");
            } else {
                add_css_class(lbl, "lyric-next");
            }
        }
        lyric_scroll_pending_ = true;
        if (fs_lyrics_canvas_) gtk_widget_queue_draw(fs_lyrics_canvas_);
    }
    if (lyric_scroll_pending_) try_scroll_to_active_lyric();
}

void IslandApp::apply_lyrics_result(const std::string& track_key, const LyricsData& data) {
    if (track_key != current_track_key_) return;
    clear_lyrics_box();
    synced_lines_ = data.synced;
    fs_intro_started_ = mono_now();

    if (data.instrumental) {
        fs_is_instrumental_ = true;
        gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), "󰎈  Instrumental");
        set_lyrics_message(t("Pista instrumental", "Instrumental track"));
        return;
    }

    if (!synced_lines_.empty()) {
        lyrics_source_ = data.source;
        fs_line_focus_.assign(synced_lines_.size(), 0.0);
        fs_line_hover_.assign(synced_lines_.size(), 0.0);
        fs_scroll_inited_ = false;
        gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Letras", "󰄬  Lyrics").c_str());

        GtkWidget* top_sp = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_size_request(top_sp, -1, 24);
        gtk_box_pack_start(GTK_BOX(lyrics_vbox_), top_sp, FALSE, FALSE, 0);

        for (const auto& [ts, line_txt] : synced_lines_) {
            GtkWidget* btn = gtk_button_new();
            add_css_class(btn, "lyric-btn");
            GtkWidget* lbl = gtk_label_new(line_txt.c_str());
            gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
            gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
            gtk_label_set_max_width_chars(GTK_LABEL(lbl), 52);
            add_css_class(lbl, "lyric-next");
            gtk_container_add(GTK_CONTAINER(btn), lbl);
            double seek_ts = ts;
            connect_clicked(btn, [this, seek_ts](GtkButton*) { seek_to(seek_ts); });
            gtk_box_pack_start(GTK_BOX(lyrics_vbox_), btn, FALSE, FALSE, 0);
            lyric_widgets_.emplace_back(btn, lbl);
        }

        GtkWidget* bot_sp = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_size_request(bot_sp, -1, 36);
        gtk_box_pack_start(GTK_BOX(lyrics_vbox_), bot_sp, FALSE, FALSE, 0);
        gtk_widget_show_all(lyrics_vbox_);

        sync_lyric_highlight(current_playback_pos());
        if (active_lyric_idx_ >= 0 && active_lyric_idx_ < static_cast<int>(fs_line_focus_.size())) {
            fs_line_focus_[active_lyric_idx_] = 1.0;
        }
        request_lyric_resync();
        if (fs_bg_canvas_) gtk_widget_queue_draw(fs_bg_canvas_);
        if (fs_lyrics_canvas_) gtk_widget_queue_draw(fs_lyrics_canvas_);
        return;
    }

    if (!data.plain.empty()) {
        fs_plain_text_ = data.plain;
        gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Letras", "󰄬  Lyrics").c_str());
        GtkWidget* lbl = gtk_label_new(data.plain.c_str());
        gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
        gtk_label_set_max_width_chars(GTK_LABEL(lbl), 54);
        add_css_class(lbl, "lyric-next");
        gtk_box_pack_start(GTK_BOX(lyrics_vbox_), lbl, FALSE, FALSE, 6);
        gtk_widget_show_all(lyrics_vbox_);
        if (fs_lyrics_canvas_) gtk_widget_queue_draw(fs_lyrics_canvas_);
        return;
    }

    gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Letras", "󰄬  Lyrics").c_str());
    if (data.error == "ssl" || data.error == "network") {
        set_lyrics_message(t("Sin conexión", "No connection"));
    } else {
        set_lyrics_message(t("Sin letras disponibles", "No lyrics available"));
    }
}

void IslandApp::apply_art_path(const std::string& art_url, const std::string& path) {
    if (art_url != current_art_url_) return;
    std::error_code ec;
    if (!path.empty() && fs::is_regular_file(path, ec)) {
        GdkPixbuf* pix = gdk_pixbuf_new_from_file_at_scale(path.c_str(), 84, 84, TRUE, nullptr);
        GdkPixbuf* fs_pix = gdk_pixbuf_new_from_file_at_scale(path.c_str(), 520, 520, TRUE, nullptr);
        if (pix) {
            start_art_crossfade(pix);
            start_fs_art_crossfade(fs_pix ? fs_pix : pix);
            spotify_palette_ = extract_art_palette(pix, palette_);
            g_object_unref(pix);
            if (fs_pix) g_object_unref(fs_pix);
            apply_css();
            update_outer_theme_class();
            gtk_widget_queue_draw(rail_canvas_);
            if (fs_bg_canvas_) gtk_widget_queue_draw(fs_bg_canvas_);
            if (fs_eq_canvas_) gtk_widget_queue_draw(fs_eq_canvas_);
            return;
        }
        if (fs_pix) g_object_unref(fs_pix);
    }
    start_art_crossfade(nullptr);
    start_fs_art_crossfade(nullptr);
    spotify_palette_.reset();
    apply_css();
    update_outer_theme_class();
    gtk_widget_queue_draw(rail_canvas_);
    if (fs_bg_canvas_) gtk_widget_queue_draw(fs_bg_canvas_);
    if (fs_eq_canvas_) gtk_widget_queue_draw(fs_eq_canvas_);
}

void IslandApp::load_track_assets_async(std::string track_key, std::string artist, std::string title,
                             std::string album, double duration, std::string art_url, bool force_lyrics) {
    std::thread([this, track_key, artist, title, album, duration, art_url, force_lyrics]() {
        if (!art_url.empty()) {
            std::string art_path = fetch_art_file(art_url);
            main_idle([this, art_url, art_path]() { apply_art_path(art_url, art_path); });
        }
        LyricsData lyr = fetch_lyrics(artist, title, album, duration, force_lyrics);
        main_idle([this, track_key, lyr = std::move(lyr)]() { apply_lyrics_result(track_key, lyr); });
    }).detach();
}

} // namespace island
