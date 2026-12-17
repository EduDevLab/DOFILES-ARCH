// ==============================================================================
// app.cpp - IslandApp lifecycle, signals & core controller
// ==============================================================================

#include "island_app.hpp"

namespace island {

IslandApp::IslandApp(bool start_expanded, std::string tab_override, bool start_fullscreen)
    : cfg_(load_island_config()),
      lang_(load_lang()),
      palette_(load_palette()),
      expanded_(start_expanded && !start_fullscreen),
      sys_tel_(read_sys_telemetry_fast()) {
    lyrics_visible_ = cfg_.show_lyrics;
    media_.polled_at = mono_now();

    win_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win_), "Hyprland Dynamic Island");
    gtk_window_set_decorated(GTK_WINDOW(win_), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(win_), FALSE);
    gtk_widget_set_app_paintable(win_, TRUE);
    if (GdkScreen* screen = gtk_widget_get_screen(win_)) {
        if (GdkVisual* vis = gdk_screen_get_rgba_visual(screen)) {
            gtk_widget_set_visual(win_, vis);
        }
    }
    apply_css();

    gtk_widget_add_events(win_, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_POINTER_MOTION_MASK);
    g_signal_connect(win_, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer d) {
        static_cast<IslandApp*>(d)->quit();
    }), this);
    g_signal_connect(win_, "key-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventKey* ev, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->on_key_press(ev);
    }), this);
    g_signal_connect(win_, "enter-notify-event", G_CALLBACK(+[](GtkWidget*, GdkEventCrossing* ev, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->on_enter(ev);
    }), this);
    g_signal_connect(win_, "leave-notify-event", G_CALLBACK(+[](GtkWidget*, GdkEventCrossing* ev, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->on_leave(ev);
    }), this);
    g_signal_connect(win_, "motion-notify-event", G_CALLBACK(+[](GtkWidget*, GdkEventMotion* ev, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->on_motion(ev);
    }), this);

    // Wayland Layer-Shell OVERLAY
    gtk_layer_init_for_window(GTK_WINDOW(win_));
    gtk_layer_set_layer(GTK_WINDOW(win_), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(GTK_WINDOW(win_), "hypr-island");
    gtk_layer_set_anchor(GTK_WINDOW(win_), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_margin(GTK_WINDOW(win_), GTK_LAYER_SHELL_EDGE_TOP, cfg_.margin_top);

    mode_stack_ = gtk_stack_new();
    gtk_stack_set_vhomogeneous(GTK_STACK(mode_stack_), FALSE);
    gtk_stack_set_hhomogeneous(GTK_STACK(mode_stack_), FALSE);
    gtk_stack_set_transition_type(GTK_STACK(mode_stack_), GTK_STACK_TRANSITION_TYPE_NONE);
    gtk_container_add(GTK_CONTAINER(win_), mode_stack_);

    collapsed_view_ = build_collapsed_view();
    expanded_view_  = build_expanded_view();
    gtk_stack_add_named(GTK_STACK(mode_stack_), collapsed_view_, "collapsed");
    gtk_stack_add_named(GTK_STACK(mode_stack_), expanded_view_, "expanded");

    std::string init_tab = tab_override.empty() ? cfg_.default_tab : tab_override;
    if (init_tab == "media") init_tab = "spotify";
    if (init_tab != "spotify" && init_tab != "pomodoro" && init_tab != "localsend" && init_tab != "sys") {
        init_tab = "spotify";
    }
    switch_tab(init_tab, false, false);

    gtk_widget_show_all(collapsed_view_);
    gtk_widget_show_all(expanded_view_);
    gtk_widget_set_visible(lyrics_wrap_, lyrics_visible_ ? TRUE : FALSE);
    gtk_widget_show(mode_stack_);
    gtk_stack_set_visible_child_name(GTK_STACK(mode_stack_), (start_expanded && !start_fullscreen) ? "expanded" : "collapsed");
    gtk_layer_set_keyboard_mode(
        GTK_WINDOW(win_),
        (start_expanded && !start_fullscreen) ? GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE
    );
    build_fullscreen_window();
    apply_configured_monitor();
    if (GdkDisplay* disp = gdk_display_get_default()) {
        mon_added_sig_ = g_signal_connect(disp, "monitor-added", G_CALLBACK(+[](GdkDisplay*, GdkMonitor*, gpointer d) {
            auto* self = static_cast<IslandApp*>(d);
            main_idle([self]() {
                if (!self->quitting_) self->apply_configured_monitor();
            });
        }), this);
        mon_removed_sig_ = g_signal_connect(disp, "monitor-removed", G_CALLBACK(+[](GdkDisplay*, GdkMonitor*, gpointer d) {
            auto* self = static_cast<IslandApp*>(d);
            main_idle([self]() {
                if (!self->quitting_) self->apply_configured_monitor();
            });
        }), this);
    }
    gtk_widget_show(win_);
    apply_language();
    schedule_tab_indicator_sync();
    if (start_expanded && !start_fullscreen) {
        arm_cursor_hide_on_open();
    }
    if (start_fullscreen) {
        set_fullscreen(true, false);
    }

    if (!start_fullscreen && start_expanded && init_tab == "localsend") {
        main_idle([this]() { ls_scan_devices(); });
    } else if (start_expanded && init_tab == "sys") {
        refresh_sys_async();
    }

    // Background workers
    std::thread([this]() { poll_worker(); }).detach();
    std::thread([this]() { hypr_ipc_worker(); }).detach();
    mcast_listener_ = std::make_unique<localsend::MulticastListener>(
        [this](const localsend::Peer& p) {
            main_idle([this, p]() { on_ls_peer_found(p); });
        },
        stop_flag_
    );
    mcast_listener_->start();

    // Smooth 150ms UI tick (zero subprocesses)
    ui_tick_id_ = main_timeout(150, [this]() { return ui_tick(); });
}

IslandApp::~IslandApp() {
    g_clear_object(&art_prev_pix_);
    g_clear_object(&art_curr_pix_);
    g_clear_object(&fs_art_prev_pix_);
    g_clear_object(&fs_art_curr_pix_);
    g_clear_object(&css_provider_);
}

bool IslandApp::handle_toggle_signal() {
    std::string req_tab;
    std::string req_mon;
    bool req_fs = false;
    std::error_code ec;
    if (fs::is_regular_file(cmd_file_path(), ec)) {
        std::string raw = hypr::trim(hypr::read_file_fast(cmd_file_path()));
        fs::remove(cmd_file_path(), ec);
        if (raw == "fullscreen") {
            req_fs = true;
        } else if (raw.rfind("monitor:", 0) == 0) {
            req_mon = hypr::trim(std::string_view(raw).substr(8));
        } else if (raw == "spotify" || raw == "pomodoro" || raw == "localsend" || raw == "sys") {
            req_tab = raw;
        }
    }
    if (!req_mon.empty()) {
        if (req_mon == "next") cycle_monitor(1);
        else if (req_mon == "prev") cycle_monitor(-1);
        else set_target_monitor(req_mon, true);
        return true;
    }
    if (req_fs) {
        set_fullscreen(!fullscreen_);
        return true;
    }
    if (fullscreen_) {
        if (!req_tab.empty()) {
            switch_tab(req_tab, false);
            fs_return_expanded_ = true;
        }
        set_fullscreen(false);
        return true;
    }
    if (!req_tab.empty()) {
        if (expanded_ && current_tab() == req_tab) {
            set_expanded(false);
        } else {
            switch_tab(req_tab, false);
            set_expanded(true);
        }
    } else {
        set_expanded(!expanded_);
    }
    return true;
}

bool IslandApp::handle_reload_signal() {
    cfg_ = load_island_config();
    lang_ = load_lang();
    palette_ = load_palette();
    apply_css();
    apply_language();
    gtk_widget_set_size_request(outer_, cfg_.width, -1);
    gtk_widget_set_size_request(lyrics_scroll_, -1, cfg_.lyrics_height);
    gtk_stack_set_visible_child_name(GTK_STACK(collapsed_stack_), cfg_.collapsed_style.c_str());
    gtk_layer_set_margin(GTK_WINDOW(win_), GTK_LAYER_SHELL_EDGE_TOP, cfg_.margin_top);
    lyrics_visible_ = cfg_.show_lyrics;
    gtk_widget_set_visible(lyrics_wrap_, lyrics_visible_ ? TRUE : FALSE);
    apply_configured_monitor();
    schedule_tab_indicator_sync();
    resize_window();
    if (fs_bg_canvas_) gtk_widget_queue_draw(fs_bg_canvas_);
    if (fs_art_canvas_) gtk_widget_queue_draw(fs_art_canvas_);
    if (fs_lyrics_canvas_) gtk_widget_queue_draw(fs_lyrics_canvas_);
    if (fs_eq_canvas_) gtk_widget_queue_draw(fs_eq_canvas_);
    return true;
}

void IslandApp::quit() {
    if (quitting_.exchange(true)) return;
    stop_flag_.store(true, std::memory_order_relaxed);
    stop_caffeine();
    if (ui_tick_id_) { g_source_remove(ui_tick_id_); ui_tick_id_ = 0; }
    cancel_show_timer();
    cancel_hide_timer();
    if (resize_follow_id_) { g_source_remove(resize_follow_id_); resize_follow_id_ = 0; }
    if (tab_anim_id_) { g_source_remove(tab_anim_id_); tab_anim_id_ = 0; }
    if (eq_anim_id_) { g_source_remove(eq_anim_id_); eq_anim_id_ = 0; }
    if (fs_anim_id_) { g_source_remove(fs_anim_id_); fs_anim_id_ = 0; }
    if (art_fade_id_) { g_source_remove(art_fade_id_); art_fade_id_ = 0; }
    if (fs_art_fade_id_) { g_source_remove(fs_art_fade_id_); fs_art_fade_id_ = 0; }
    if (scroll_anim_id_) { g_source_remove(scroll_anim_id_); scroll_anim_id_ = 0; }
    if (vol_debounce_id_) { g_source_remove(vol_debounce_id_); vol_debounce_id_ = 0; }
    if (bright_debounce_id_) { g_source_remove(bright_debounce_id_); bright_debounce_id_ = 0; }
    if (cursor_hide_timer_id_) { g_source_remove(cursor_hide_timer_id_); cursor_hide_timer_id_ = 0; }
    if (GdkDisplay* disp = gdk_display_get_default()) {
        if (mon_added_sig_) { g_signal_handler_disconnect(disp, mon_added_sig_); mon_added_sig_ = 0; }
        if (mon_removed_sig_) { g_signal_handler_disconnect(disp, mon_removed_sig_); mon_removed_sig_ = 0; }
    }
    std::error_code ec;
    fs::remove(pid_file_path(), ec);
    if (gtk_main_level() > 0) gtk_main_quit();
}

} // namespace island
