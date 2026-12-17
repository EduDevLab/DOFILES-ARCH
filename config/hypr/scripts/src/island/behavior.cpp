// ==============================================================================
// behavior.cpp - Expand/collapse, hover cooldowns, pinning, fullscreen & keys
// ==============================================================================

#include "island_app.hpp"

namespace island {

void IslandApp::resize_window() {
    if (expanded_ && gtk_widget_get_visible(win_)) {
        gtk_window_resize(GTK_WINDOW(win_), cfg_.width, 1);
    }
}

void IslandApp::start_resize_follow(int duration_ms) {
    if (resize_follow_id_) { g_source_remove(resize_follow_id_); resize_follow_id_ = 0; }
    double end_at = mono_now() + duration_ms / 1000.0;
    resize_window();
    resize_follow_id_ = main_timeout(16, [this, end_at]() {
        if (expanded_ && gtk_widget_get_visible(win_)) {
            gtk_window_resize(GTK_WINDOW(win_), cfg_.width, 1);
        }
        if (mono_now() >= end_at) {
            resize_follow_id_ = 0;
            return false;
        }
        return true;
    });
}

void IslandApp::set_hover_pending(bool active) {
    for (GtkWidget* w : {hover_strip_, mini_box_}) {
        if (active) add_css_class(w, "hover-pending");
        else remove_css_class(w, "hover-pending");
    }
    if (active && !charge_anim_id_) {
        charge_anim_id_ = main_timeout(16, [this]() {
            if (show_started_at_ <= 0.0 || expanded_) {
                charge_anim_id_ = 0;
                return false;
            }
            gtk_widget_queue_draw(hover_strip_);
            return true;
        });
    } else if (!active) {
        if (charge_anim_id_) { g_source_remove(charge_anim_id_); charge_anim_id_ = 0; }
        show_started_at_ = 0.0;
        gtk_widget_queue_draw(hover_strip_);
    }
}

void IslandApp::cancel_show_timer() {
    if (show_timer_id_) { g_source_remove(show_timer_id_); show_timer_id_ = 0; }
    set_hover_pending(false);
}

void IslandApp::cancel_hide_timer() {
    if (hide_timer_id_) { g_source_remove(hide_timer_id_); hide_timer_id_ = 0; }
    if (drain_anim_id_) { g_source_remove(drain_anim_id_); drain_anim_id_ = 0; }
    if (hide_started_at_ > 0.0) {
        hide_started_at_ = 0.0;
        gtk_widget_queue_draw(rail_canvas_);
    }
}

void IslandApp::schedule_show() {
    if (expanded_ || !cfg_.hover_open || show_timer_id_) return;
    int delay = cfg_.show_delay_ms;
    if (delay <= 0) {
        set_expanded(true);
        return;
    }
    show_started_at_ = mono_now();
    show_delay_cur_ = delay;
    set_hover_pending(true);
    show_timer_id_ = main_timeout(static_cast<guint>(delay), [this]() {
        show_timer_id_ = 0;
        set_hover_pending(false);
        if (hovering_ && !expanded_ && cfg_.hover_open) set_expanded(true);
        return false;
    });
}

void IslandApp::schedule_hide() {
    cancel_hide_timer();
    if (!expanded_ || !cfg_.auto_hide_leave || pinned_ || modal_open_ || seeking_) return;
    int delay = cfg_.hide_delay_ms;
    hide_started_at_ = mono_now();
    hide_delay_cur_ = delay;
    drain_anim_id_ = main_timeout(24, [this]() {
        if (hide_started_at_ <= 0.0 || !expanded_) {
            drain_anim_id_ = 0;
            return false;
        }
        gtk_widget_queue_draw(rail_canvas_);
        return true;
    });
    hide_timer_id_ = main_timeout(static_cast<guint>(delay), [this]() {
        hide_timer_id_ = 0;
        if (expanded_ && !hovering_ && !pinned_ && !modal_open_ && !seeking_) {
            set_expanded(false);
        }
        return false;
    });
}

void IslandApp::set_expanded(bool expand) {
    cancel_show_timer();
    cancel_hide_timer();
    if (resize_follow_id_) { g_source_remove(resize_follow_id_); resize_follow_id_ = 0; }
    uint64_t gen = ++expand_gen_;
    expanded_.store(expand, std::memory_order_relaxed);
    int target_w = cfg_.width;
    int min_w = std::min(330, target_w);

    if (expand) {
        arm_cursor_hide_on_open();
        gtk_widget_set_size_request(outer_, min_w, -1);
        gtk_widget_set_opacity(outer_, 0.35);
        gtk_stack_set_visible_child_name(GTK_STACK(mode_stack_), "expanded");
        gtk_layer_set_keyboard_mode(GTK_WINDOW(win_), GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
        gtk_window_resize(GTK_WINDOW(win_), min_w, 1);
        double t0 = mono_now();
        main_timeout(16, [this, gen, t0, min_w, target_w]() {
            if (gen != expand_gen_ || !expanded_) return false;
            double frac = std::min(1.0, (mono_now() - t0) / 0.155);
            double eased = 1.0 - std::pow(1.0 - frac, 3.0);
            int cur_w = static_cast<int>(std::round(min_w + (target_w - min_w) * eased));
            gtk_widget_set_size_request(outer_, cur_w, -1);
            gtk_widget_set_opacity(outer_, 0.35 + 0.65 * eased);
            gtk_window_resize(GTK_WINDOW(win_), cur_w, 1);
            if (frac >= 1.0) {
                gtk_widget_set_size_request(outer_, target_w, -1);
                gtk_widget_set_opacity(outer_, 1.0);
                resize_window();
                schedule_tab_indicator_sync();
                request_lyric_resync();
                return false;
            }
            return true;
        });
        ensure_eq_loop();
        schedule_tab_indicator_sync();
        if (current_tab() == "sys") refresh_sys_async();
    } else {
        hovering_ = false;
        pinned_ = false;
        if (!fullscreen_) {
            if (cursor_hide_timer_id_) { g_source_remove(cursor_hide_timer_id_); cursor_hide_timer_id_ = 0; }
            set_cursor_hidden(false);
        }
        remove_css_class(btn_pin_, "pinned");
        gtk_layer_set_keyboard_mode(GTK_WINDOW(win_), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        double t0 = mono_now();
        main_timeout(16, [this, gen, t0, min_w, target_w]() {
            if (gen != expand_gen_ || expanded_) return false;
            double frac = std::min(1.0, (mono_now() - t0) / 0.115);
            double eased = frac * frac;
            int cur_w = static_cast<int>(std::round(target_w - (target_w - min_w) * eased));
            gtk_widget_set_size_request(outer_, cur_w, -1);
            gtk_widget_set_opacity(outer_, std::max(0.2, 1.0 - 0.78 * eased));
            gtk_window_resize(GTK_WINDOW(win_), cur_w, 1);
            if (frac >= 1.0) {
                gtk_widget_set_size_request(outer_, target_w, -1);
                gtk_stack_set_visible_child_name(GTK_STACK(mode_stack_), "collapsed");
                gtk_widget_set_opacity(outer_, 1.0);
                gtk_window_resize(GTK_WINDOW(win_), 1, 1);
                gtk_widget_queue_draw(hover_strip_);
                return false;
            }
            return true;
        });
    }
}

gboolean IslandApp::on_enter(GdkEventCrossing* ev) {
    if (ev->mode == GDK_CROSSING_GRAB) return FALSE;
    hovering_ = true;
    cancel_hide_timer();
    if (!expanded_ && cfg_.hover_open) schedule_show();
    return FALSE;
}

gboolean IslandApp::on_motion(GdkEventMotion* ev) {
    if (ev) handle_pointer_motion(ev->x_root, ev->y_root);
    if (!hovering_) {
        hovering_ = true;
        cancel_hide_timer();
        if (!expanded_ && cfg_.hover_open) schedule_show();
    }
    return FALSE;
}

gboolean IslandApp::on_leave(GdkEventCrossing* ev) {
    if (ev->detail == GDK_NOTIFY_INFERIOR || ev->mode == GDK_CROSSING_GRAB) return FALSE;
    hovering_ = false;
    cancel_show_timer();
    if (expanded_ && cfg_.auto_hide_leave && !pinned_ && !modal_open_) schedule_hide();
    return FALSE;
}

void IslandApp::toggle_pin() {
    pinned_ = !pinned_;
    if (pinned_) {
        add_css_class(btn_pin_, "pinned");
        cancel_hide_timer();
    } else {
        remove_css_class(btn_pin_, "pinned");
        if (!hovering_) schedule_hide();
    }
}

void IslandApp::set_cursor_hidden(bool hidden) {
    cursor_hidden_ = hidden;
    auto apply_to = [hidden](GtkWidget* w) {
        if (!w) return;
        GdkWindow* gw = gtk_widget_get_window(w);
        if (!gw) return;
        if (hidden) {
            GdkDisplay* disp = gdk_window_get_display(gw);
            GdkCursor* blank = disp ? gdk_cursor_new_for_display(disp, GDK_BLANK_CURSOR) : nullptr;
            gdk_window_set_cursor(gw, blank);
            if (blank) g_object_unref(blank);
        } else {
            gdk_window_set_cursor(gw, nullptr);
        }
    };
    apply_to(win_);
    apply_to(fs_win_);
    if (hidden && fs_lyrics_canvas_) {
        fs_hover_idx_ = -1;
        if (GdkWindow* lgw = gtk_widget_get_window(fs_lyrics_canvas_)) {
            gdk_window_set_cursor(lgw, nullptr);
        }
    }
}

void IslandApp::arm_cursor_hide_on_open() {
    if (cursor_hide_timer_id_) {
        g_source_remove(cursor_hide_timer_id_);
        cursor_hide_timer_id_ = 0;
    }
    ptr_origin_valid_ = false;
    set_cursor_hidden(true);
    main_idle([this]() {
        if (!quitting_ && (expanded_ || fullscreen_)) {
            set_cursor_hidden(true);
        }
    });
}

void IslandApp::handle_pointer_motion(double rx, double ry) {
    if (!expanded_ && !fullscreen_) return;
    if (!ptr_origin_valid_) {
        ptr_origin_x_ = rx;
        ptr_origin_y_ = ry;
        ptr_origin_valid_ = true;
        return;
    }
    if (cursor_hidden_) {
        if (std::hypot(rx - ptr_origin_x_, ry - ptr_origin_y_) < 7.0) return;
        set_cursor_hidden(false);
    }
    ptr_origin_x_ = rx;
    ptr_origin_y_ = ry;
    if (cursor_hide_timer_id_) {
        g_source_remove(cursor_hide_timer_id_);
        cursor_hide_timer_id_ = 0;
    }
    cursor_hide_timer_id_ = main_timeout(1200, [this]() {
        cursor_hide_timer_id_ = 0;
        if (expanded_ || fullscreen_) {
            ptr_origin_valid_ = false;
            set_cursor_hidden(true);
        }
        return false;
    });
}

void IslandApp::update_monitor_ui(const std::vector<ResolvedMonitor>& mons, GdkMonitor* active_gmon) {
    std::string cur_name = cfg_.monitor;
    const ResolvedMonitor* active_rm = nullptr;
    for (const auto& rm : mons) {
        if (rm.gdk_mon == active_gmon) {
            active_rm = &rm;
            cur_name = rm.name;
            break;
        }
    }
    if (!active_rm && !mons.empty()) {
        for (const auto& rm : mons) {
            if (rm.focused) {
                active_rm = &rm;
                if (cur_name == "auto" || cur_name.empty()) cur_name = rm.name;
                break;
            }
        }
        if (!active_rm) {
            active_rm = &mons.front();
            if (cur_name == "auto" || cur_name.empty()) cur_name = active_rm->name;
        }
    }

    if (fs_top_bar_) {
        int pt = active_rm ? active_rm->pad_top : 0;
        int pr = active_rm ? active_rm->pad_right : 0;
        int pl = active_rm ? active_rm->pad_left : 0;
        gtk_widget_set_margin_top(fs_top_bar_, pt);
        gtk_widget_set_margin_start(fs_top_bar_, pl);
        gtk_widget_set_margin_end(fs_top_bar_, pr);
    }

    if (btn_mon_) {
        std::string tip = (mons.size() > 1)
            ? t("Mover isla de monitor (M) · Actual: " + cur_name,
                "Move island to next monitor (M) · Current: " + cur_name)
            : t("Monitor activo: " + cur_name, "Active monitor: " + cur_name);
        gtk_widget_set_tooltip_text(btn_mon_, tip.c_str());
    }
    if (fs_btn_mon_) {
        std::string lbl = "󰍹 " + (cur_name.empty() ? std::string("Monitor") : cur_name);
        gtk_button_set_label(GTK_BUTTON(fs_btn_mon_), lbl.c_str());
        std::string tip = (mons.size() > 1)
            ? t("Mover a otro monitor (M)", "Move to next monitor (M)")
            : t("Monitor actual: " + cur_name, "Current monitor: " + cur_name);
        gtk_widget_set_tooltip_text(fs_btn_mon_, tip.c_str());
    }
}

void IslandApp::apply_configured_monitor() {
    auto mons = resolve_gdk_monitors();
    const ResolvedMonitor* matched = nullptr;
    if (!cfg_.monitor.empty() && cfg_.monitor != "auto") {
        auto to_low = [](std::string s) {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        };
        std::string want = to_low(cfg_.monitor);
        for (const auto& rm : mons) {
            if (to_low(rm.name) == want) {
                matched = &rm;
                break;
            }
        }
    }

    GdkMonitor* target_gmon = matched ? matched->gdk_mon : nullptr;
    if (win_ && gtk_layer_get_monitor(GTK_WINDOW(win_)) != target_gmon) {
        gtk_layer_set_monitor(GTK_WINDOW(win_), target_gmon);
    }
    if (fs_win_ && gtk_layer_get_monitor(GTK_WINDOW(fs_win_)) != target_gmon) {
        gtk_layer_set_monitor(GTK_WINDOW(fs_win_), target_gmon);
    }

    GdkMonitor* eff_gmon = target_gmon;
    if (!eff_gmon) {
        GtkWidget* ref_w = fullscreen_ ? fs_win_ : win_;
        if (ref_w) {
            if (GdkWindow* gw = gtk_widget_get_window(ref_w)) {
                if (GdkDisplay* disp = gdk_window_get_display(gw)) {
                    eff_gmon = gdk_display_get_monitor_at_window(disp, gw);
                }
            }
        }
    }
    update_monitor_ui(mons, eff_gmon);

    main_idle([this]() {
        if (quitting_) return;
        if (expanded_ && gtk_widget_get_visible(win_)) {
            resize_window();
            schedule_tab_indicator_sync();
        } else if (!expanded_ && gtk_widget_get_visible(win_)) {
            gtk_window_resize(GTK_WINDOW(win_), 1, 1);
        }
        if (fullscreen_ && fs_bg_canvas_) {
            gtk_widget_queue_draw(fs_bg_canvas_);
        }
    });
}

void IslandApp::set_target_monitor(const std::string& mon_name, bool persist) {
    cancel_hide_timer();
    hovering_ = false;
    cfg_.monitor = mon_name.empty() ? "auto" : mon_name;
    if (persist) {
        save_island_config(cfg_);
    }
    apply_configured_monitor();
    if (expanded_ && !fullscreen_ && cfg_.auto_hide_leave && !pinned_ && !modal_open_) {
        schedule_hide();
    }
}

void IslandApp::cycle_monitor(int step) {
    auto mons = resolve_gdk_monitors();
    if (mons.size() <= 1) {
        update_monitor_ui(mons, mons.empty() ? nullptr : mons.front().gdk_mon);
        return;
    }

    GtkWidget* active_w = fullscreen_ ? fs_win_ : win_;
    GdkMonitor* cur_gmon = active_w ? gtk_layer_get_monitor(GTK_WINDOW(active_w)) : nullptr;
    if (!cur_gmon && active_w) {
        if (GdkWindow* gw = gtk_widget_get_window(active_w)) {
            if (GdkDisplay* disp = gdk_window_get_display(gw)) {
                cur_gmon = gdk_display_get_monitor_at_window(disp, gw);
            }
        }
    }

    int cur_idx = -1;
    if (cur_gmon) {
        for (size_t i = 0; i < mons.size(); ++i) {
            if (mons[i].gdk_mon == cur_gmon) {
                cur_idx = static_cast<int>(i);
                break;
            }
        }
    }
    if (cur_idx < 0 && !cfg_.monitor.empty() && cfg_.monitor != "auto") {
        for (size_t i = 0; i < mons.size(); ++i) {
            if (mons[i].name == cfg_.monitor) {
                cur_idx = static_cast<int>(i);
                break;
            }
        }
    }
    if (cur_idx < 0) {
        for (size_t i = 0; i < mons.size(); ++i) {
            if (mons[i].focused) {
                cur_idx = static_cast<int>(i);
                break;
            }
        }
    }
    if (cur_idx < 0) cur_idx = 0;

    int n = static_cast<int>(mons.size());
    int next_idx = ((cur_idx + step) % n + n) % n;
    set_target_monitor(mons[next_idx].name, true);
}

void IslandApp::set_fullscreen(bool enable, std::optional<bool> from_expanded) {
    if (enable == fullscreen_.load(std::memory_order_relaxed)) return;
    cancel_show_timer();
    cancel_hide_timer();
    if (resize_follow_id_) { g_source_remove(resize_follow_id_); resize_follow_id_ = 0; }
    ++expand_gen_;

    if (enable) {
        fs_return_expanded_ = from_expanded.value_or(expanded_.load(std::memory_order_relaxed));
        fullscreen_.store(true, std::memory_order_relaxed);
        hovering_ = false;
        fs_intro_started_ = mono_now();
        fs_manual_offset_ = 0.0;
        fs_manual_until_ = 0.0;
        fs_scroll_inited_ = false;
        gtk_widget_hide(win_);
        if (fs_lbl_clock_) {
            gtk_label_set_text(GTK_LABEL(fs_lbl_clock_), local_clock_hhmm().c_str());
        }
        gtk_widget_show(fs_win_);
        arm_cursor_hide_on_open();
        if (fs_bg_canvas_) gtk_widget_queue_draw(fs_bg_canvas_);
        if (fs_art_canvas_) gtk_widget_queue_draw(fs_art_canvas_);
        if (fs_lyrics_canvas_) gtk_widget_queue_draw(fs_lyrics_canvas_);
        ensure_eq_loop();
        ensure_fs_anim_loop();
        sync_lyric_highlight(current_playback_pos());
    } else {
        fullscreen_.store(false, std::memory_order_relaxed);
        fs_seeking_ = false;
        fs_hover_idx_ = -1;
        gtk_widget_hide(fs_win_);
        gtk_widget_show(win_);
        if (fs_return_expanded_) {
            set_expanded(true);
            if (!pinned_ && !hovering_) schedule_hide();
        } else {
            expanded_.store(false, std::memory_order_relaxed);
            hovering_ = false;
            pinned_ = false;
            if (cursor_hide_timer_id_) { g_source_remove(cursor_hide_timer_id_); cursor_hide_timer_id_ = 0; }
            set_cursor_hidden(false);
            remove_css_class(btn_pin_, "pinned");
            gtk_widget_set_size_request(outer_, cfg_.width, -1);
            gtk_widget_set_opacity(outer_, 1.0);
            gtk_stack_set_visible_child_name(GTK_STACK(mode_stack_), "collapsed");
            gtk_layer_set_keyboard_mode(GTK_WINDOW(win_), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
            gtk_window_resize(GTK_WINDOW(win_), 1, 1);
            gtk_widget_queue_draw(hover_strip_);
        }
    }
}

gboolean IslandApp::on_fs_key_press(GdkEventKey* ev) {
    if (ev->keyval == GDK_KEY_Escape || ev->keyval == GDK_KEY_q || ev->keyval == GDK_KEY_Q) {
        fs_return_expanded_ = false;
        set_fullscreen(false);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_f || ev->keyval == GDK_KEY_F || ev->keyval == GDK_KEY_F11) {
        set_fullscreen(false);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_m || ev->keyval == GDK_KEY_M) {
        cycle_monitor(1);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_space || ev->keyval == GDK_KEY_k || ev->keyval == GDK_KEY_K) {
        media_action("play-pause");
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_n || ev->keyval == GDK_KEY_N || ev->keyval == GDK_KEY_bracketright) {
        media_action("next");
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_p || ev->keyval == GDK_KEY_P || ev->keyval == GDK_KEY_bracketleft) {
        media_action("previous");
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Left) {
        if (ev->state & GDK_SHIFT_MASK) {
            media_action("previous");
        } else if (media_.active && media_.length > 0.5) {
            seek_to(std::max(0.0, current_playback_pos() - 5.0));
        }
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Right) {
        if (ev->state & GDK_SHIFT_MASK) {
            media_action("next");
        } else if (media_.active && media_.length > 0.5) {
            seek_to(std::min(media_.length, current_playback_pos() + 5.0));
        }
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Up && hypr::has_bin("wpctl")) {
        hypr::spawn_detached({"wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", "5%+"});
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Down && hypr::has_bin("wpctl")) {
        hypr::spawn_detached({"wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", "5%-"});
        return TRUE;
    }
    return FALSE;
}

void IslandApp::update_outer_theme_class() {
    if (current_tab() == "spotify" && spotify_palette_.has_value()) {
        add_css_class(outer_, "island-spotify-active");
    } else {
        remove_css_class(outer_, "island-spotify-active");
    }
}

void IslandApp::switch_tab(const std::string& tab_name, bool resize, bool auto_scan) {
    gtk_stack_set_visible_child_name(GTK_STACK(stack_), tab_name.c_str());
    for (const auto& [btn, name] : std::array<std::pair<GtkWidget*, const char*>, 4>{{
        {btn_tab_spotify_, "spotify"},
        {btn_tab_pomo_, "pomodoro"},
        {btn_tab_ls_, "localsend"},
        {btn_tab_sys_, "sys"},
    }}) {
        if (tab_name == name) add_css_class(btn, "active");
        else remove_css_class(btn, "active");
    }
    update_outer_theme_class();
    schedule_tab_indicator_sync();
    ensure_eq_loop();
    if (auto_scan && tab_name == "localsend" && ls_peers_.empty() && !ls_scanning_) {
        ls_scan_devices();
    }
    if (tab_name == "spotify") {
        request_lyric_resync();
    } else if (tab_name == "sys" && auto_scan) {
        refresh_sys_async();
    }
    if (resize) start_resize_follow(190);
}

gboolean IslandApp::on_key_press(GdkEventKey* ev) {
    if (ev->keyval == GDK_KEY_Escape) {
        set_expanded(false);
        return TRUE;
    }
    if (gtk_widget_has_focus(entry_ls_text_)) return FALSE;
    if (ev->keyval == GDK_KEY_q || ev->keyval == GDK_KEY_Q) {
        set_expanded(false);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_f || ev->keyval == GDK_KEY_F || ev->keyval == GDK_KEY_F11) {
        set_fullscreen(true, true);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_m || ev->keyval == GDK_KEY_M) {
        cycle_monitor(1);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_space && current_tab() == "spotify") {
        media_action("play-pause");
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_Tab || ev->keyval == GDK_KEY_ISO_Left_Tab) {
        static const std::array<std::string, 4> order{"spotify", "pomodoro", "localsend", "sys"};
        std::string cur = current_tab();
        int idx = 0;
        for (int i = 0; i < 4; ++i) if (order[i] == cur) idx = i;
        int step = (ev->state & GDK_SHIFT_MASK) ? -1 : 1;
        switch_tab(order[(idx + step + 4) % 4]);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_1) { switch_tab("spotify"); return TRUE; }
    if (ev->keyval == GDK_KEY_2) { switch_tab("pomodoro"); return TRUE; }
    if (ev->keyval == GDK_KEY_3) { switch_tab("localsend"); return TRUE; }
    if (ev->keyval == GDK_KEY_4) { switch_tab("sys"); return TRUE; }
    return FALSE;
}

} // namespace island
