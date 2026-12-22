// ==============================================================================
// ui.cpp - Language, CSS theme & widget/view construction
// ==============================================================================

#include "island_app.hpp"

namespace island {

void IslandApp::apply_language() {
    gtk_button_set_label(GTK_BUTTON(btn_lyrics_toggle_),
        (lyrics_visible_ ? t("󰄬 Letras", "󰄬 Lyrics") : t("󰄬 +Letras", "󰄬 +Lyrics")).c_str());
    gtk_button_set_label(GTK_BUTTON(btn_pomo_skip_), t("󰒭 Saltar", "󰒭 Skip").c_str());
    gtk_button_set_label(GTK_BUTTON(btn_ls_scan_), t("󰑐 Escanear", "󰑐 Scan").c_str());
    gtk_label_set_text(GTK_LABEL(lbl_ls_drop_), t("󰑊  ARRASTRA ARCHIVOS PARA ENVIAR DIRECTO", "󰑊  DROP FILES TO SEND DIRECTLY").c_str());
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry_ls_text_),
        t("Texto o #IP (ej. #45) + Enter...", "Text or #IP (e.g. #45) + Enter...").c_str());
    gtk_button_set_label(GTK_BUTTON(btn_ls_pick_), t("󰈔 Archivo", "󰈔 File").c_str());
    gtk_button_set_label(GTK_BUTTON(btn_ls_clip_), t("󰅌 Clip", "󰅌 Clip").c_str());
    gtk_button_set_label(GTK_BUTTON(btn_ls_open_), t("󰑊 App", "󰑊 App").c_str());
    if (btn_pwr_saver_) gtk_button_set_label(GTK_BUTTON(btn_pwr_saver_), t("󰌪 Ahorro", "󰌪 Saver").c_str());
    if (btn_pwr_balanced_) gtk_button_set_label(GTK_BUTTON(btn_pwr_balanced_), t("󰾅 Medio", "󰾅 Balanced").c_str());
    if (btn_pwr_perf_) gtk_button_set_label(GTK_BUTTON(btn_pwr_perf_), t("󰓅 Máximo", "󰓅 Max").c_str());
    gtk_button_set_label(GTK_BUTTON(btn_sys_picker_), t("󰈊 Color", "󰈊 Color").c_str());
    gtk_button_set_label(GTK_BUTTON(btn_sys_shot_), t("󰄀 Captura", "󰄀 Shot").c_str());
    gtk_button_set_label(GTK_BUTTON(btn_sys_caffeine_), t("󰅶 Café", "󰅶 Awake").c_str());
    gtk_button_set_label(GTK_BUTTON(btn_sys_settings_), t("󰒓 Ajustes", "󰒓 Settings").c_str());
    gtk_label_set_text(GTK_LABEL(lbl_clip_hdr_), t("󰅌  Portapapeles reciente", "󰅌  Recent clipboard").c_str());
    render_ls_peers();
    render_clip_items();
    gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Letras", "󰄬  Lyrics").c_str());
    if (btn_fs_) {
        gtk_widget_set_tooltip_text(btn_fs_,
            t("Modo pantalla completa (F)", "Fullscreen song mode (F)").c_str());
    }
    if (btn_spotify_fs_) {
        gtk_button_set_label(GTK_BUTTON(btn_spotify_fs_), t("󰊓 Completa", "󰊓 Fullscreen").c_str());
        gtk_widget_set_tooltip_text(btn_spotify_fs_,
            t("Abrir canción y letras animadas en pantalla completa (F)", "Open song & animated lyrics in fullscreen (F)").c_str());
    }
    if (fs_btn_exit_) {
        gtk_button_set_label(GTK_BUTTON(fs_btn_exit_), t("󰊔 Salir", "󰊔 Exit").c_str());
        gtk_widget_set_tooltip_text(fs_btn_exit_,
            t("Salir de pantalla completa (Esc / F)", "Exit fullscreen (Esc / F)").c_str());
    }
    apply_configured_monitor();
    if (!media_.active && fs_lbl_title_ && fs_lbl_artist_) {
        gtk_label_set_text(GTK_LABEL(fs_lbl_title_), t("Sin reproducción", "Nothing playing").c_str());
        gtk_label_set_text(GTK_LABEL(fs_lbl_artist_),
            t("Reproduce una canción en Spotify", "Play a track in Spotify").c_str());
    }
}

void IslandApp::apply_css() {
    const Palette& p = palette_;
    const Palette& sp = spotify_palette_.value_or(palette_);
    std::ostringstream css;
    css << "* { font-family: \"JetBrainsMono Nerd Font\", \"CaskaydiaCove Nerd Font\", monospace; border-radius: 0px; }\n"
        << "window { background-color: transparent; }\n"
        << ".hover-bar-wrap { background-color: transparent; padding: 0px 0px 6px 0px; }\n"
        << ".hover-bar { background-color: " << hex_to_rgba_css(p.primary, 0.65) << "; min-height: 4px; min-width: 150px; }\n"
        << ".hover-bar.hover-pending { background-color: " << p.primary << "; min-height: 5px; }\n"
        << ".hover-mini { background-color: " << hex_to_rgba_css(p.bg, 0.92) << "; border: 1px solid " << hex_to_rgba_css(p.primary, 0.70)
        << "; color: " << p.primary << "; padding: 2px 10px; font-size: 10.5px; font-weight: 700; }\n"
        << ".hover-mini.hover-pending { border-color: " << p.primary << "; background-color: " << hex_to_rgba_css(p.bg_highlight, 0.96) << "; }\n"
        << ".island-root { background-color: " << hex_to_rgba_css(p.bg, 0.96) << "; border: 2px solid " << p.primary << "; color: " << p.fg << "; }\n"
        << ".island-header { background-color: " << hex_to_rgba_css(p.bg_alt, 0.98) << "; border-bottom: 1px solid " << hex_to_rgba_css(p.primary, 0.25) << "; padding: 5px 7px; }\n"
        << ".tab-btn { background: transparent; color: " << p.fg_dim << "; border: 1px solid transparent; padding: 4px 9px; font-size: 11px; font-weight: 700; }\n"
        << ".tab-btn:hover { color: " << p.primary << "; background-color: " << hex_to_rgba_css(p.primary, 0.08) << "; }\n"
        << ".tab-btn.active { color: " << p.bg << "; background-color: " << p.primary << "; }\n"
        << ".hdr-pomo { color: " << p.primary << "; font-size: 10.5px; font-weight: 700; padding: 0 4px; }\n"
        << ".section-pad { padding: 12px 14px; }\n"
        << ".art-frame { border: 1px solid " << hex_to_rgba_css(p.primary, 0.70) << "; background-color: " << p.bg_alt << "; padding: 1px; }\n"
        << ".track-title { color: " << p.primary << "; font-size: 12.5px; font-weight: 800; }\n"
        << ".track-sub { color: " << p.fg_dim << "; font-size: 10.5px; }\n"
        << ".time-lbl { color: " << p.fg_dim << "; font-size: 9.5px; }\n"
        << "scale trough { background-color: " << p.bg_highlight << "; min-height: 3px; }\n"
        << "scale highlight { background-color: " << p.primary << "; min-height: 3px; }\n"
        << "scale slider { background-color: " << p.primary << "; min-width: 7px; min-height: 9px; margin: -3px 0; }\n"
        << ".icon-btn { background-color: transparent; color: " << p.fg_dim << "; border: 1px solid transparent; padding: 3px 6px; font-size: 11px; font-weight: 700; }\n"
        << ".icon-btn:hover { border-color: " << hex_to_rgba_css(p.primary, 0.65) << "; color: " << p.primary << "; background-color: " << hex_to_rgba_css(p.primary, 0.10) << "; }\n"
        << ".icon-btn.pinned { border-color: " << p.primary << "; color: " << p.bg << "; background-color: " << p.primary << "; }\n"
        << ".accent-btn { background-color: " << p.primary << "; color: " << p.bg << "; border: 1px solid " << p.primary << "; padding: 3px 11px; font-size: 11px; font-weight: 800; }\n"
        << ".accent-btn:hover { background-color: " << p.secondary << "; color: #FFFFFF; }\n"
        << ".small-btn { background-color: transparent; color: " << p.fg_dim << "; border: 1px solid transparent; padding: 2px 7px; font-size: 10px; font-weight: 700; }\n"
        << ".small-btn:hover { color: " << p.primary << "; border-color: " << hex_to_rgba_css(p.primary, 0.55) << "; background-color: " << hex_to_rgba_css(p.primary, 0.08) << "; }\n"
        << ".lyrics-header { background-color: " << hex_to_rgba_css(p.bg_alt, 0.90) << "; border-top: 1px solid " << hex_to_rgba_css(p.primary, 0.25) << "; padding: 4px 12px; }\n"
        << ".lyrics-tag { color: " << p.fg_dim << "; font-size: 9.5px; font-weight: 700; letter-spacing: 0.4px; }\n"
        << ".lyrics-scroll { background-color: " << hex_to_rgba_css(p.bg_alt, 0.72) << "; padding: 6px 10px; }\n"
        << ".lyric-btn { background: transparent; border: none; border-left: 2px solid transparent; padding: 4px 10px; margin: 1px 0; }\n"
        << ".lyric-btn:hover { background-color: " << hex_to_rgba_css(p.primary, 0.06) << "; }\n"
        << ".lyric-btn.active { border-left: 2px solid " << p.primary << "; background-color: " << hex_to_rgba_css(p.primary, 0.10) << "; padding: 5px 8px; }\n"
        << ".lyric-past { color: " << hex_to_rgba_css(p.fg_dim, 0.42) << "; font-size: 10.5px; }\n"
        << ".lyric-next { color: " << hex_to_rgba_css(p.fg, 0.74) << "; font-size: 11px; }\n"
        << ".lyric-active { color: " << p.primary << "; font-size: 12.5px; font-weight: 800; }\n"
        << ".pomo-panel { padding: 12px 12px; }\n"
        << ".pomo-clock { color: " << p.primary << "; font-size: 30px; font-weight: 800; }\n"
        << ".pomo-clock.break { color: " << p.teal << "; }\n"
        << ".pomo-clock.idle { color: " << p.fg_dim << "; }\n"
        << ".pomo-phase { color: " << p.fg_dim << "; font-size: 10px; font-weight: 700; }\n"
        << ".dropzone { background-color: " << p.bg_alt << "; border: 1px dashed " << p.primary << "; padding: 8px 10px; }\n"
        << ".peer-btn { background-color: " << p.bg_alt << "; color: " << p.fg_dim << "; border: 1px solid " << hex_to_rgba_css(p.primary, 0.25) << "; padding: 3px 8px; font-size: 10.5px; font-weight: 700; }\n"
        << ".peer-btn:hover { color: " << p.primary << "; border-color: " << p.primary << "; }\n"
        << ".peer-btn.selected { background-color: " << p.primary << "; color: " << p.bg << "; border-color: " << p.primary << "; }\n"
        << ".ls-entry { background-color: " << p.bg_alt << "; color: " << p.fg << "; border: 1px solid " << hex_to_rgba_css(p.primary, 0.35) << "; padding: 3px 8px; font-size: 11px; min-height: 22px; }\n"
        << ".ls-entry:focus { border-color: " << p.primary << "; }\n"
        << "progressbar trough { background-color: " << p.bg_highlight << "; min-height: 4px; }\n"
        << "progressbar progress { background-color: " << p.primary << "; min-height: 4px; }\n"
        << ".status-on { color: " << p.primary << "; font-weight: 800; font-size: 11px; }\n"
        << ".status-off { color: " << p.fg_dim << "; font-weight: 700; font-size: 11px; }\n"
        << ".sys-metric-box { background-color: " << hex_to_rgba_css(p.bg_alt, 0.85) << "; border: 1px solid " << hex_to_rgba_css(p.primary, 0.18) << "; padding: 5px 8px; }\n"
        << ".sys-metric-val { color: " << p.fg << "; font-size: 11px; font-weight: 800; }\n"
        << ".sys-metric-lbl { color: " << p.fg_dim << "; font-size: 9.5px; font-weight: 700; }\n"
        << ".tool-btn { background-color: " << p.bg_alt << "; color: " << p.fg << "; border: 1px solid " << hex_to_rgba_css(p.primary, 0.22) << "; padding: 4px 8px; font-size: 10.5px; font-weight: 700; }\n"
        << ".tool-btn:hover { color: " << p.primary << "; border-color: " << p.primary << "; background-color: " << hex_to_rgba_css(p.primary, 0.10) << "; }\n"
        << ".tool-btn.active { background-color: " << p.primary << "; color: " << p.bg << "; border-color: " << p.primary << "; }\n"
        << ".clip-btn { background-color: transparent; color: " << hex_to_rgba_css(p.fg, 0.85) << "; border: none; border-left: 2px solid " << hex_to_rgba_css(p.primary, 0.25) << "; padding: 3px 8px; font-size: 10px; }\n"
        << ".clip-btn:hover { border-left: 2px solid " << p.primary << "; color: " << p.primary << "; background-color: " << hex_to_rgba_css(p.primary, 0.08) << "; }\n"
        << ".island-root.island-spotify-active { border: 2px solid " << sp.primary << "; background-color: " << hex_to_rgba_css(sp.bg, 0.96) << "; }\n"
        << ".island-root.island-spotify-active .island-header { background-color: " << hex_to_rgba_css(sp.bg_alt, 0.98) << "; border-bottom: 1px solid " << hex_to_rgba_css(sp.primary, 0.35) << "; }\n"
        << ".island-root.island-spotify-active .tab-btn.active { color: " << sp.bg << "; background-color: " << sp.primary << "; }\n"
        << ".island-root.island-spotify-active .tab-btn:hover { color: " << sp.primary << "; background-color: " << hex_to_rgba_css(sp.primary, 0.10) << "; }\n"
        << ".island-root.island-spotify-active .island-header .icon-btn { background-color: transparent; color: " << p.fg_dim << "; border-color: transparent; }\n"
        << ".island-root.island-spotify-active .island-header .icon-btn:hover { border-color: " << hex_to_rgba_css(sp.primary, 0.70) << "; color: " << sp.primary << "; background-color: " << hex_to_rgba_css(sp.primary, 0.12) << "; }\n"
        << ".island-root.island-spotify-active .island-header .icon-btn.pinned { border-color: " << sp.primary << "; color: " << sp.bg << "; background-color: " << sp.primary << "; }\n"
        << ".spotify-section { background-color: " << hex_to_rgba_css(sp.bg, 0.96) << "; }\n"
        << ".spotify-section .art-frame { border: 1px solid " << hex_to_rgba_css(sp.primary, 0.85) << "; background-color: " << sp.bg_alt << "; }\n"
        << ".spotify-section .track-title { color: " << sp.primary << "; }\n"
        << ".spotify-section scale trough { background-color: " << sp.bg_highlight << "; }\n"
        << ".spotify-section scale highlight, .spotify-section scale slider { background-color: " << sp.primary << "; }\n"
        << ".spotify-section .accent-btn { background-color: " << sp.primary << "; color: " << sp.bg << "; border-color: " << sp.primary << "; }\n"
        << ".spotify-section .accent-btn:hover { background-color: " << sp.secondary << "; color: #FFFFFF; }\n"
        << ".spotify-section .icon-btn, .spotify-section .small-btn { background-color: transparent; color: " << p.fg_dim << "; border-color: transparent; }\n"
        << ".spotify-section .icon-btn:hover, .spotify-section .small-btn:hover { border-color: " << hex_to_rgba_css(sp.primary, 0.65) << "; color: " << sp.primary << "; background-color: " << hex_to_rgba_css(sp.primary, 0.12) << "; }\n"
        << ".spotify-section .lyrics-header { background-color: " << hex_to_rgba_css(sp.bg_alt, 0.94) << "; border-top: 1px solid " << hex_to_rgba_css(sp.primary, 0.35) << "; }\n"
        << ".spotify-section .lyrics-scroll { background-color: " << hex_to_rgba_css(sp.bg_alt, 0.78) << "; }\n"
        << ".spotify-section .lyric-btn:hover { background-color: " << hex_to_rgba_css(sp.primary, 0.08) << "; }\n"
        << ".spotify-section .lyric-btn.active { border-left: 2px solid " << sp.primary << "; background-color: " << hex_to_rgba_css(sp.primary, 0.14) << "; }\n"
        << ".spotify-section .lyric-active { color: " << sp.primary << "; }\n"
        << ".fs-top-bar { padding: 28px 44px 8px 44px; }\n"
        << ".fs-clock { color: rgba(210, 220, 232, 0.62); font-size: 12.5px; font-weight: 600; letter-spacing: 0.6px; }\n"
        << ".fs-pomo { color: " << hex_to_rgba_css(sp.primary, 0.85) << "; font-size: 11.5px; font-weight: 700; padding: 0 12px; }\n"
        << ".fs-top-btn { background: transparent; color: rgba(210, 220, 232, 0.70); border: 1px solid rgba(210, 220, 232, 0.18); padding: 5px 12px; font-size: 11.5px; font-weight: 600; }\n"
        << ".fs-top-btn:hover { color: #F4F7FA; border-color: " << hex_to_rgba_css(sp.primary, 0.60) << "; background-color: " << hex_to_rgba_css(sp.primary, 0.12) << "; }\n"
        << ".fs-song-title { font-family: \"Adwaita Sans\", \"Open Sans\", \"Noto Sans\", \"Cantarell\", sans-serif; color: #F4F7FA; font-size: 27px; font-weight: 700; }\n"
        << ".fs-song-artist { font-family: \"Adwaita Sans\", \"Open Sans\", \"Noto Sans\", \"Cantarell\", sans-serif; color: rgba(206, 216, 228, 0.78); font-size: 15px; font-weight: 400; }\n"
        << ".fs-time-lbl { color: rgba(196, 208, 222, 0.64); font-size: 10.5px; font-weight: 500; }\n"
        << ".fs-scale { padding: 4px 0; }\n"
        << ".fs-scale trough { background-color: rgba(210, 220, 232, 0.18); min-height: 2px; }\n"
        << ".fs-scale highlight { background-color: " << sp.primary << "; min-height: 2px; }\n"
        << ".fs-scale slider { background-color: " << sp.primary << "; min-width: 6px; min-height: 6px; margin: -2px 0; border: none; }\n"
        << ".fs-scale:hover slider { min-width: 8px; min-height: 8px; margin: -3px 0; }\n"
        << ".fs-transport-btn { background: transparent; color: rgba(220, 228, 238, 0.78); border: 1px solid transparent; padding: 6px 12px; font-size: 15px; }\n"
        << ".fs-transport-btn:hover { color: #F4F7FA; border-color: " << hex_to_rgba_css(sp.primary, 0.52) << "; background-color: " << hex_to_rgba_css(sp.primary, 0.10) << "; }\n"
        << ".fs-play-btn { background-color: " << hex_to_rgba_css(sp.primary, 0.14) << "; color: " << sp.primary << "; border: 1px solid " << hex_to_rgba_css(sp.primary, 0.75) << "; padding: 6px 18px; font-size: 15px; }\n"
        << ".fs-play-btn:hover { background-color: " << sp.primary << "; color: " << sp.bg << "; border-color: " << sp.primary << "; }\n";

    if (!css_provider_) {
        if (GdkScreen* screen = gtk_widget_get_screen(win_)) {
            css_provider_ = gtk_css_provider_new();
            gtk_style_context_add_provider_for_screen(
                screen, GTK_STYLE_PROVIDER(css_provider_), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
            );
        }
    }
    if (css_provider_) {
        std::string s = css.str();
        gtk_css_provider_load_from_data(css_provider_, s.c_str(), static_cast<gssize>(s.size()), nullptr);
    }
}

GtkWidget* IslandApp::build_collapsed_view() {
    GtkWidget* ev = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(ev), FALSE);
    gtk_widget_add_events(ev, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(ev, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton* bev, gpointer d) -> gboolean {
        auto* self = static_cast<IslandApp*>(d);
        if (bev && bev->button == 3) {
            self->set_fullscreen(true, false);
        } else if (bev && bev->button == 2) {
            self->cycle_monitor(1);
        } else {
            self->set_expanded(true);
        }
        return TRUE;
    }), this);

    collapsed_stack_ = gtk_stack_new();
    gtk_stack_set_vhomogeneous(GTK_STACK(collapsed_stack_), FALSE);
    gtk_stack_set_hhomogeneous(GTK_STACK(collapsed_stack_), FALSE);
    gtk_container_add(GTK_CONTAINER(ev), collapsed_stack_);

    GtkWidget* bar_wrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    add_css_class(bar_wrap, "hover-bar-wrap");
    hover_strip_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(hover_strip_, 160, 5);
    g_signal_connect(hover_strip_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_hover_bar(w, cr);
    }), this);
    gtk_box_pack_start(GTK_BOX(bar_wrap), hover_strip_, FALSE, FALSE, 0);
    gtk_stack_add_named(GTK_STACK(collapsed_stack_), bar_wrap, "bar");

    mini_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    add_css_class(mini_box_, "hover-mini");
    lbl_mini_ = gtk_label_new("󰓇  Isla");
    gtk_label_set_ellipsize(GTK_LABEL(lbl_mini_), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl_mini_), 26);
    gtk_box_pack_start(GTK_BOX(mini_box_), lbl_mini_, TRUE, TRUE, 0);
    gtk_stack_add_named(GTK_STACK(collapsed_stack_), mini_box_, "mini");

    gtk_stack_set_visible_child_name(GTK_STACK(collapsed_stack_), cfg_.collapsed_style.c_str());
    return ev;
}

GtkWidget* IslandApp::build_expanded_view() {
    outer_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    add_css_class(outer_, "island-root");
    gtk_widget_set_size_request(outer_, cfg_.width, -1);

    header_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    add_css_class(header_box_, "island-header");
    gtk_box_pack_start(GTK_BOX(outer_), header_box_, FALSE, FALSE, 0);

    btn_tab_spotify_ = gtk_button_new_with_label("󰓇 Spotify");
    add_css_class(btn_tab_spotify_, "tab-btn");
    connect_clicked(btn_tab_spotify_, [this](GtkButton*) { switch_tab("spotify"); });
    gtk_box_pack_start(GTK_BOX(header_box_), btn_tab_spotify_, FALSE, FALSE, 0);

    btn_tab_pomo_ = gtk_button_new_with_label("󰔟 Pomo");
    add_css_class(btn_tab_pomo_, "tab-btn");
    connect_clicked(btn_tab_pomo_, [this](GtkButton*) { switch_tab("pomodoro"); });
    gtk_box_pack_start(GTK_BOX(header_box_), btn_tab_pomo_, FALSE, FALSE, 0);

    btn_tab_ls_ = gtk_button_new_with_label("󰑊 Send");
    add_css_class(btn_tab_ls_, "tab-btn");
    connect_clicked(btn_tab_ls_, [this](GtkButton*) { switch_tab("localsend"); });
    gtk_box_pack_start(GTK_BOX(header_box_), btn_tab_ls_, FALSE, FALSE, 0);

    btn_tab_sys_ = gtk_button_new_with_label("󰍛 Sys");
    add_css_class(btn_tab_sys_, "tab-btn");
    connect_clicked(btn_tab_sys_, [this](GtkButton*) { switch_tab("sys"); });
    gtk_box_pack_start(GTK_BOX(header_box_), btn_tab_sys_, FALSE, FALSE, 0);

    GtkWidget* btn_hide = gtk_button_new_with_label("󰅖");
    add_css_class(btn_hide, "icon-btn");
    gtk_widget_set_tooltip_text(btn_hide, "Ocultar isla (Esc)");
    connect_clicked(btn_hide, [this](GtkButton*) { set_expanded(false); });

    btn_pin_ = gtk_button_new_with_label("󰐃");
    add_css_class(btn_pin_, "icon-btn");
    gtk_widget_set_tooltip_text(btn_pin_, "Fijar abierta (evita auto-ocultar)");
    connect_clicked(btn_pin_, [this](GtkButton*) { toggle_pin(); });

    btn_fs_ = gtk_button_new_with_label("󰊓");
    add_css_class(btn_fs_, "icon-btn");
    gtk_widget_set_tooltip_text(btn_fs_, "Modo pantalla completa (F)");
    connect_clicked(btn_fs_, [this](GtkButton*) { set_fullscreen(true, true); });

    btn_mon_ = gtk_button_new_with_label("󰍹");
    add_css_class(btn_mon_, "icon-btn");
    gtk_widget_set_tooltip_text(btn_mon_, "Cambiar de monitor (M)");
    connect_clicked(btn_mon_, [this](GtkButton*) { cycle_monitor(1); });

    lbl_hdr_pomo_ = gtk_label_new("");
    add_css_class(lbl_hdr_pomo_, "hdr-pomo");

    gtk_box_pack_end(GTK_BOX(header_box_), btn_hide, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(header_box_), btn_pin_, FALSE, FALSE, 1);
    gtk_box_pack_end(GTK_BOX(header_box_), btn_fs_, FALSE, FALSE, 1);
    gtk_box_pack_end(GTK_BOX(header_box_), btn_mon_, FALSE, FALSE, 1);
    gtk_box_pack_end(GTK_BOX(header_box_), lbl_hdr_pomo_, FALSE, FALSE, 3);

    rail_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(rail_canvas_, -1, 2);
    g_signal_connect(rail_canvas_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_header_rail(w, cr);
    }), this);
    gtk_box_pack_start(GTK_BOX(outer_), rail_canvas_, FALSE, FALSE, 0);

    stack_ = gtk_stack_new();
    gtk_stack_set_vhomogeneous(GTK_STACK(stack_), FALSE);
    gtk_stack_set_hhomogeneous(GTK_STACK(stack_), TRUE);
    gtk_stack_set_transition_type(GTK_STACK(stack_), GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
    gtk_stack_set_transition_duration(GTK_STACK(stack_), 170);
    gtk_box_pack_start(GTK_BOX(outer_), stack_, TRUE, TRUE, 0);

    gtk_stack_add_named(GTK_STACK(stack_), build_spotify_tab(), "spotify");
    gtk_stack_add_named(GTK_STACK(stack_), build_pomodoro_tab(), "pomodoro");
    gtk_stack_add_named(GTK_STACK(stack_), build_localsend_tab(), "localsend");
    gtk_stack_add_named(GTK_STACK(stack_), build_sys_tab(), "sys");
    return outer_;
}

GtkWidget* IslandApp::build_spotify_tab() {
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    add_css_class(root, "spotify-section");

    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    add_css_class(card, "section-pad");
    gtk_box_pack_start(GTK_BOX(root), card, FALSE, FALSE, 0);

    GtkWidget* art_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    add_css_class(art_box, "art-frame");
    gtk_widget_set_size_request(art_box, 88, 88);
    gtk_widget_set_valign(art_box, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(art_box, GTK_ALIGN_CENTER);
    art_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(art_canvas_, 84, 84);
    gtk_widget_set_halign(art_canvas_, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(art_canvas_, GTK_ALIGN_CENTER);
    g_signal_connect(art_canvas_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_art_canvas(w, cr);
    }), this);
    gtk_box_pack_start(GTK_BOX(art_box), art_canvas_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(card), art_box, FALSE, FALSE, 0);

    GtkWidget* info = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    gtk_box_pack_start(GTK_BOX(card), info, TRUE, TRUE, 0);

    GtkWidget* top_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    lbl_title_ = gtk_label_new("Sin reproducción");
    gtk_label_set_xalign(GTK_LABEL(lbl_title_), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(lbl_title_), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl_title_), 28);
    add_css_class(lbl_title_, "track-title");
    gtk_box_pack_start(GTK_BOX(top_row), lbl_title_, TRUE, TRUE, 0);

    eq_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(eq_canvas_, 48, 14);
    gtk_widget_set_valign(eq_canvas_, GTK_ALIGN_CENTER);
    g_signal_connect(eq_canvas_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_eq_canvas(w, cr);
    }), this);

    lbl_player_ = gtk_label_new("SPOTIFY");
    add_css_class(lbl_player_, "pomo-phase");
    gtk_box_pack_end(GTK_BOX(top_row), lbl_player_, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(top_row), eq_canvas_, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(info), top_row, FALSE, FALSE, 0);

    lbl_artist_ = gtk_label_new("Abre Spotify para ver carátula y letras");
    gtk_label_set_xalign(GTK_LABEL(lbl_artist_), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(lbl_artist_), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl_artist_), 44);
    add_css_class(lbl_artist_, "track-sub");
    gtk_box_pack_start(GTK_BOX(info), lbl_artist_, FALSE, FALSE, 0);

    GtkWidget* prog_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    lbl_pos_ = gtk_label_new("00:00");
    add_css_class(lbl_pos_, "time-lbl");
    scale_pos_ = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 100.0, 1.0);
    gtk_scale_set_draw_value(GTK_SCALE(scale_pos_), FALSE);
    g_signal_connect(scale_pos_, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton*, gpointer d) -> gboolean {
        static_cast<IslandApp*>(d)->seeking_ = true;
        return FALSE;
    }), this);
    g_signal_connect(scale_pos_, "button-release-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton*, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->on_seek_end();
    }), this);
    lbl_len_ = gtk_label_new("00:00");
    add_css_class(lbl_len_, "time-lbl");
    gtk_box_pack_start(GTK_BOX(prog_box), lbl_pos_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(prog_box), scale_pos_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(prog_box), lbl_len_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(info), prog_box, FALSE, FALSE, 0);

    GtkWidget* ctrl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget* btn_prev = gtk_button_new_with_label("󰒮");
    add_css_class(btn_prev, "icon-btn");
    connect_clicked(btn_prev, [this](GtkButton*) { media_action("previous"); });

    btn_play_ = gtk_button_new_with_label("󰐊");
    add_css_class(btn_play_, "accent-btn");
    connect_clicked(btn_play_, [this](GtkButton*) { media_action("play-pause"); });

    GtkWidget* btn_next = gtk_button_new_with_label("󰒭");
    add_css_class(btn_next, "icon-btn");
    connect_clicked(btn_next, [this](GtkButton*) { media_action("next"); });

    btn_lyrics_toggle_ = gtk_button_new_with_label("󰄬 Letras");
    add_css_class(btn_lyrics_toggle_, "small-btn");
    connect_clicked(btn_lyrics_toggle_, [this](GtkButton*) { toggle_lyrics(); });

    btn_spotify_fs_ = gtk_button_new_with_label("󰊓 Completa");
    gtk_widget_set_tooltip_text(btn_spotify_fs_, "Abrir canción y letras animadas en pantalla completa (F)");
    add_css_class(btn_spotify_fs_, "small-btn");
    connect_clicked(btn_spotify_fs_, [this](GtkButton*) { set_fullscreen(true, true); });

    GtkWidget* btn_spotify = gtk_button_new_with_label("󰓇");
    gtk_widget_set_tooltip_text(btn_spotify, "Abrir / enfocar Spotify");
    add_css_class(btn_spotify, "small-btn");
    connect_clicked(btn_spotify, [this](GtkButton*) { open_spotify(); });

    gtk_box_pack_start(GTK_BOX(ctrl), btn_prev, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ctrl), btn_play_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ctrl), btn_next, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(ctrl), btn_spotify, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(ctrl), btn_spotify_fs_, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(ctrl), btn_lyrics_toggle_, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(info), ctrl, FALSE, FALSE, 0);

    lyrics_wrap_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget* lyr_hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    add_css_class(lyr_hdr, "lyrics-header");
    lbl_lyrics_tag_ = gtk_label_new("󰄬  Letras");
    gtk_label_set_xalign(GTK_LABEL(lbl_lyrics_tag_), 0.0f);
    add_css_class(lbl_lyrics_tag_, "lyrics-tag");
    GtkWidget* btn_lyr_ref = gtk_button_new_with_label("󰜉");
    gtk_widget_set_tooltip_text(btn_lyr_ref, "Recargar letras");
    add_css_class(btn_lyr_ref, "small-btn");
    connect_clicked(btn_lyr_ref, [this](GtkButton*) { force_reload_lyrics(); });
    gtk_box_pack_start(GTK_BOX(lyr_hdr), lbl_lyrics_tag_, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(lyr_hdr), btn_lyr_ref, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(lyrics_wrap_), lyr_hdr, FALSE, FALSE, 0);

    lyrics_scroll_ = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(lyrics_scroll_), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(lyrics_scroll_, -1, cfg_.lyrics_height);
    add_css_class(lyrics_scroll_, "lyrics-scroll");
    g_signal_connect(lyrics_scroll_, "scroll-event", G_CALLBACK(+[](GtkWidget*, GdkEventScroll*, gpointer d) -> gboolean {
        auto* self = static_cast<IslandApp*>(d);
        self->manual_scroll_until_ = mono_now() + 3.0;
        if (self->scroll_anim_id_) { g_source_remove(self->scroll_anim_id_); self->scroll_anim_id_ = 0; }
        return FALSE;
    }), this);

    lyrics_vbox_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_container_add(GTK_CONTAINER(lyrics_scroll_), lyrics_vbox_);
    gtk_box_pack_start(GTK_BOX(lyrics_wrap_), lyrics_scroll_, TRUE, TRUE, 0);
    set_lyrics_message("Sin reproducción");
    gtk_box_pack_start(GTK_BOX(root), lyrics_wrap_, TRUE, TRUE, 0);

    return root;
}

GtkWidget* IslandApp::build_pomodoro_tab() {
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    add_css_class(root, "pomo-panel");

    lbl_pomo_phase_ = gtk_label_new("󰔟 Pomodoro");
    gtk_label_set_xalign(GTK_LABEL(lbl_pomo_phase_), 0.5f);
    add_css_class(lbl_pomo_phase_, "pomo-phase");
    gtk_box_pack_start(GTK_BOX(root), lbl_pomo_phase_, FALSE, FALSE, 0);

    lbl_pomo_clock_ = gtk_label_new("25:00");
    gtk_label_set_xalign(GTK_LABEL(lbl_pomo_clock_), 0.5f);
    add_css_class(lbl_pomo_clock_, "pomo-clock");
    gtk_box_pack_start(GTK_BOX(root), lbl_pomo_clock_, FALSE, FALSE, 2);

    pomo_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(pomo_canvas_, -1, 8);
    g_signal_connect(pomo_canvas_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_pomo_rail(w, cr);
    }), this);
    gtk_box_pack_start(GTK_BOX(root), pomo_canvas_, FALSE, FALSE, 2);

    GtkWidget* row1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    btn_pomo_toggle_ = gtk_button_new_with_label("󰐊 Iniciar");
    add_css_class(btn_pomo_toggle_, "accent-btn");
    connect_clicked(btn_pomo_toggle_, [](GtkButton*) { run_pomodoro_cmd({"toggle"}); });

    btn_pomo_skip_ = gtk_button_new_with_label("󰒭 Saltar");
    add_css_class(btn_pomo_skip_, "icon-btn");
    connect_clicked(btn_pomo_skip_, [](GtkButton*) { run_pomodoro_cmd({"skip"}); });

    GtkWidget* btn_pomo_reset = gtk_button_new_with_label("󰜉 Reset");
    add_css_class(btn_pomo_reset, "icon-btn");
    connect_clicked(btn_pomo_reset, [](GtkButton*) { run_pomodoro_cmd({"reset"}); });

    gtk_box_pack_start(GTK_BOX(row1), btn_pomo_toggle_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row1), btn_pomo_skip_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row1), btn_pomo_reset, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), row1, FALSE, FALSE, 0);

    GtkWidget* row2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    struct Preset { const char* label; const char* w; const char* s; const char* l; };
    for (const auto& pr : {Preset{"25 / 5", "25", "5", "15"}, Preset{"50 / 10", "50", "10", "20"}, Preset{"15 / 3", "15", "3", "10"}}) {
        GtkWidget* b = gtk_button_new_with_label(pr.label);
        add_css_class(b, "small-btn");
        std::string ww = pr.w, ss = pr.s, ll = pr.l;
        connect_clicked(b, [ww, ss, ll](GtkButton*) { run_pomodoro_cmd({"preset", ww, ss, ll}); });
        gtk_box_pack_start(GTK_BOX(row2), b, TRUE, TRUE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), row2, FALSE, FALSE, 0);
    return root;
}

GtkWidget* IslandApp::build_localsend_tab() {
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    add_css_class(root, "section-pad");

    GtkWidget* st_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    lbl_ls_status_ = gtk_label_new("○ LOCALSEND");
    gtk_label_set_xalign(GTK_LABEL(lbl_ls_status_), 0.0f);
    add_css_class(lbl_ls_status_, "status-off");

    btn_ls_scan_ = gtk_button_new_with_label("󰑐 Escanear");
    add_css_class(btn_ls_scan_, "small-btn");
    connect_clicked(btn_ls_scan_, [this](GtkButton*) { ls_scan_devices(); });

    lbl_ls_ip_ = gtk_label_new(localsend::get_local_ip().c_str());
    add_css_class(lbl_ls_ip_, "time-lbl");

    btn_ls_open_ = gtk_button_new_with_label("󰑊 App");
    gtk_widget_set_tooltip_text(btn_ls_open_, "Abrir / enfocar app LocalSend (para recibir archivos)");
    add_css_class(btn_ls_open_, "small-btn");
    connect_clicked(btn_ls_open_, [this](GtkButton*) {
        launch_localsend();
        gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
            t("App LocalSend abierta debajo de esta capa", "LocalSend app opened below this layer").c_str());
    });

    GtkWidget* btn_dl = gtk_button_new_with_label("󰉋");
    gtk_widget_set_tooltip_text(btn_dl, "Abrir ~/Downloads");
    add_css_class(btn_dl, "small-btn");
    connect_clicked(btn_dl, [](GtkButton*) {
        fs::path dl = fs::path(hypr::home_dir()) / "Downloads";
        std::error_code ec;
        fs::create_directories(dl, ec);
        std::string opener = hypr::which_bin("thunar");
        if (opener.empty()) opener = hypr::which_bin("xdg-open");
        if (!opener.empty()) hypr::spawn_detached({opener, dl.string()});
    });

    gtk_box_pack_start(GTK_BOX(st_row), lbl_ls_status_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(st_row), btn_ls_scan_, FALSE, FALSE, 2);
    gtk_box_pack_end(GTK_BOX(st_row), btn_dl, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(st_row), btn_ls_open_, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(st_row), lbl_ls_ip_, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(root), st_row, FALSE, FALSE, 0);

    GtkWidget* peers_scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(peers_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_widget_set_size_request(peers_scroll, -1, 30);
    ls_peers_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_container_add(GTK_CONTAINER(peers_scroll), ls_peers_box_);
    gtk_box_pack_start(GTK_BOX(root), peers_scroll, FALSE, FALSE, 0);

    GtkWidget* drop = gtk_event_box_new();
    GtkWidget* drop_inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    add_css_class(drop_inner, "dropzone");
    lbl_ls_drop_ = gtk_label_new("󰑊  ARRASTRA ARCHIVOS PARA ENVIAR DIRECTO");
    add_css_class(lbl_ls_drop_, "track-title");
    lbl_ls_info_ = gtk_label_new("");
    gtk_label_set_ellipsize(GTK_LABEL(lbl_ls_info_), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl_ls_info_), 52);
    add_css_class(lbl_ls_info_, "track-sub");
    gtk_box_pack_start(GTK_BOX(drop_inner), lbl_ls_drop_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(drop_inner), lbl_ls_info_, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(drop), drop_inner);

    static GtkTargetEntry dnd_targets[] = {{const_cast<gchar*>("text/uri-list"), 0, 0}};
    gtk_drag_dest_set(drop, GTK_DEST_DEFAULT_ALL, dnd_targets, 1, GDK_ACTION_COPY);
    g_signal_connect(drop, "drag-data-received",
        G_CALLBACK(+[](GtkWidget*, GdkDragContext*, gint, gint, GtkSelectionData* sel, guint, guint, gpointer d) {
            static_cast<IslandApp*>(d)->on_ls_drop(sel);
        }), this);
    gtk_box_pack_start(GTK_BOX(root), drop, TRUE, TRUE, 0);

    ls_progress_ = gtk_progress_bar_new();
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ls_progress_), 0.0);
    gtk_box_pack_start(GTK_BOX(root), ls_progress_, FALSE, FALSE, 0);

    GtkWidget* row_send = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    entry_ls_text_ = gtk_entry_new();
    add_css_class(entry_ls_text_, "ls-entry");
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry_ls_text_), "Texto o #IP (ej. #45) + Enter...");
    g_signal_connect(entry_ls_text_, "activate", G_CALLBACK(+[](GtkEntry*, gpointer d) {
        static_cast<IslandApp*>(d)->ls_send_entry_text();
    }), this);

    GtkWidget* btn_txt = gtk_button_new_with_label("󰒊");
    gtk_widget_set_tooltip_text(btn_txt, "Enviar texto escrito");
    add_css_class(btn_txt, "accent-btn");
    connect_clicked(btn_txt, [this](GtkButton*) { ls_send_entry_text(); });

    btn_ls_clip_ = gtk_button_new_with_label("󰅌 Clip");
    gtk_widget_set_tooltip_text(btn_ls_clip_, "Enviar portapapeles directo");
    add_css_class(btn_ls_clip_, "small-btn");
    connect_clicked(btn_ls_clip_, [this](GtkButton*) { ls_send_clipboard(); });

    btn_ls_pick_ = gtk_button_new_with_label("󰈔 Archivo");
    gtk_widget_set_tooltip_text(btn_ls_pick_, "Elegir archivo(s) para enviar directo");
    add_css_class(btn_ls_pick_, "icon-btn");
    connect_clicked(btn_ls_pick_, [this](GtkButton*) { ls_pick_files(); });

    gtk_box_pack_start(GTK_BOX(row_send), entry_ls_text_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row_send), btn_txt, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row_send), btn_ls_clip_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row_send), btn_ls_pick_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), row_send, FALSE, FALSE, 0);

    return root;
}

GtkWidget* IslandApp::build_sys_tab() {
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
    add_css_class(root, "section-pad");

    GtkWidget* metrics_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    auto make_metric = [](const char* title, const char* init_val, GtkWidget*& out_lbl) -> GtkWidget* {
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        add_css_class(box, "sys-metric-box");
        GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        GtkWidget* lk = gtk_label_new(title);
        gtk_label_set_xalign(GTK_LABEL(lk), 0.0f);
        add_css_class(lk, "sys-metric-lbl");
        out_lbl = gtk_label_new(init_val);
        gtk_label_set_xalign(GTK_LABEL(out_lbl), 1.0f);
        add_css_class(out_lbl, "sys-metric-val");
        gtk_box_pack_start(GTK_BOX(top), lk, FALSE, FALSE, 0);
        gtk_box_pack_end(GTK_BOX(top), out_lbl, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), top, FALSE, FALSE, 0);
        return box;
    };

    GtkWidget* c_box = make_metric("CPU", "0%", lbl_sys_cpu_);
    GtkWidget* m_box = make_metric("RAM", "0/0G", lbl_sys_mem_);
    GtkWidget* b_box = make_metric("BAT", "--", lbl_sys_bat_);

    tel_cpu_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(tel_cpu_canvas_, -1, 4);
    g_signal_connect(tel_cpu_canvas_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_mini_meter(w, cr, 0);
    }), this);
    gtk_box_pack_start(GTK_BOX(c_box), tel_cpu_canvas_, FALSE, FALSE, 1);

    tel_mem_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(tel_mem_canvas_, -1, 4);
    g_signal_connect(tel_mem_canvas_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_mini_meter(w, cr, 1);
    }), this);
    gtk_box_pack_start(GTK_BOX(m_box), tel_mem_canvas_, FALSE, FALSE, 1);

    tel_bat_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(tel_bat_canvas_, -1, 4);
    g_signal_connect(tel_bat_canvas_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_mini_meter(w, cr, 2);
    }), this);
    gtk_box_pack_start(GTK_BOX(b_box), tel_bat_canvas_, FALSE, FALSE, 1);

    gtk_box_pack_start(GTK_BOX(metrics_row), c_box, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(metrics_row), m_box, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(metrics_row), b_box, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), metrics_row, FALSE, FALSE, 0);

    GtkWidget* hw_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget* vol_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    btn_sys_mute_ = gtk_button_new_with_label("󰕾");
    add_css_class(btn_sys_mute_, "icon-btn");
    connect_clicked(btn_sys_mute_, [this](GtkButton*) { on_sys_toggle_mute(); });
    scale_sys_vol_ = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 100.0, 1.0);
    gtk_scale_set_draw_value(GTK_SCALE(scale_sys_vol_), FALSE);
    g_signal_connect(scale_sys_vol_, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
        static_cast<IslandApp*>(d)->on_sys_vol_changed(r);
    }), this);
    lbl_sys_vol_ = gtk_label_new("0%");
    gtk_label_set_width_chars(GTK_LABEL(lbl_sys_vol_), 4);
    gtk_label_set_xalign(GTK_LABEL(lbl_sys_vol_), 1.0f);
    add_css_class(lbl_sys_vol_, "time-lbl");
    gtk_box_pack_start(GTK_BOX(vol_row), btn_sys_mute_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vol_row), scale_sys_vol_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vol_row), lbl_sys_vol_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hw_row), vol_row, TRUE, TRUE, 0);

    bright_row_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget* lbl_br_icon = gtk_label_new("󰃠");
    add_css_class(lbl_br_icon, "icon-btn");
    scale_sys_bright_ = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 5.0, 100.0, 1.0);
    gtk_scale_set_draw_value(GTK_SCALE(scale_sys_bright_), FALSE);
    g_signal_connect(scale_sys_bright_, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
        static_cast<IslandApp*>(d)->on_sys_bright_changed(r);
    }), this);
    lbl_sys_bright_ = gtk_label_new("100%");
    gtk_label_set_width_chars(GTK_LABEL(lbl_sys_bright_), 4);
    gtk_label_set_xalign(GTK_LABEL(lbl_sys_bright_), 1.0f);
    add_css_class(lbl_sys_bright_, "time-lbl");
    gtk_box_pack_start(GTK_BOX(bright_row_), lbl_br_icon, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bright_row_), scale_sys_bright_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bright_row_), lbl_sys_bright_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hw_row), bright_row_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), hw_row, FALSE, FALSE, 0);

    GtkWidget* pwr_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    btn_pwr_saver_ = gtk_button_new_with_label("󰌪 Ahorro");
    add_css_class(btn_pwr_saver_, "tool-btn");
    connect_clicked(btn_pwr_saver_, [this](GtkButton*) { on_sys_set_power_profile("power-saver"); });

    btn_pwr_balanced_ = gtk_button_new_with_label("󰾅 Medio");
    add_css_class(btn_pwr_balanced_, "tool-btn");
    connect_clicked(btn_pwr_balanced_, [this](GtkButton*) { on_sys_set_power_profile("balanced"); });

    btn_pwr_perf_ = gtk_button_new_with_label("󰓅 Máximo");
    add_css_class(btn_pwr_perf_, "tool-btn");
    connect_clicked(btn_pwr_perf_, [this](GtkButton*) { on_sys_set_power_profile("performance"); });

    for (GtkWidget* b : {btn_pwr_saver_, btn_pwr_balanced_, btn_pwr_perf_}) {
        gtk_box_pack_start(GTK_BOX(pwr_row), b, TRUE, TRUE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), pwr_row, FALSE, FALSE, 0);

    GtkWidget* tools_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    btn_sys_picker_ = gtk_button_new_with_label("󰈊 Color");
    add_css_class(btn_sys_picker_, "tool-btn");
    connect_clicked(btn_sys_picker_, [this](GtkButton*) { on_sys_color_picker(); });

    btn_sys_shot_ = gtk_button_new_with_label("󰄀 Captura");
    add_css_class(btn_sys_shot_, "tool-btn");
    connect_clicked(btn_sys_shot_, [this](GtkButton*) { on_sys_screenshot(); });

    btn_sys_caffeine_ = gtk_button_new_with_label("󰅶 Café");
    add_css_class(btn_sys_caffeine_, "tool-btn");
    connect_clicked(btn_sys_caffeine_, [this](GtkButton*) { on_sys_toggle_caffeine(); });

    btn_sys_settings_ = gtk_button_new_with_label("󰒓 Ajustes");
    add_css_class(btn_sys_settings_, "tool-btn");
    connect_clicked(btn_sys_settings_, [this](GtkButton*) { on_sys_open_settings(); });

    for (GtkWidget* b : {btn_sys_picker_, btn_sys_shot_, btn_sys_caffeine_, btn_sys_settings_}) {
        gtk_box_pack_start(GTK_BOX(tools_row), b, TRUE, TRUE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), tools_row, FALSE, FALSE, 0);

    GtkWidget* clip_hdr_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    lbl_clip_hdr_ = gtk_label_new("󰅌  Portapapeles reciente");
    gtk_label_set_xalign(GTK_LABEL(lbl_clip_hdr_), 0.0f);
    add_css_class(lbl_clip_hdr_, "lyrics-tag");
    GtkWidget* btn_clip_ref = gtk_button_new_with_label("󰑐");
    add_css_class(btn_clip_ref, "small-btn");
    connect_clicked(btn_clip_ref, [this](GtkButton*) { refresh_sys_async(); });
    gtk_box_pack_start(GTK_BOX(clip_hdr_row), lbl_clip_hdr_, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(clip_hdr_row), btn_clip_ref, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), clip_hdr_row, FALSE, FALSE, 0);

    clip_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_box_pack_start(GTK_BOX(root), clip_box_, FALSE, FALSE, 0);
    return root;
}

void IslandApp::build_fullscreen_window() {
    fs_win_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(fs_win_), "Hyprland Dynamic Island Fullscreen");
    gtk_window_set_decorated(GTK_WINDOW(fs_win_), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(fs_win_), TRUE);
    gtk_widget_set_app_paintable(fs_win_, TRUE);
    if (GdkScreen* screen = gtk_widget_get_screen(fs_win_)) {
        if (GdkVisual* vis = gdk_screen_get_rgba_visual(screen)) {
            gtk_widget_set_visual(fs_win_, vis);
        }
    }

    gtk_widget_add_events(fs_win_, GDK_POINTER_MOTION_MASK);
    g_signal_connect(fs_win_, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer d) -> gboolean {
        static_cast<IslandApp*>(d)->set_fullscreen(false);
        return TRUE;
    }), this);
    g_signal_connect(fs_win_, "key-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventKey* ev, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->on_fs_key_press(ev);
    }), this);
    g_signal_connect(fs_win_, "motion-notify-event", G_CALLBACK(+[](GtkWidget*, GdkEventMotion* ev, gpointer d) -> gboolean {
        if (ev) static_cast<IslandApp*>(d)->handle_pointer_motion(ev->x_root, ev->y_root);
        return FALSE;
    }), this);

    gtk_layer_init_for_window(GTK_WINDOW(fs_win_));
    gtk_layer_set_layer(GTK_WINDOW(fs_win_), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(GTK_WINDOW(fs_win_), "hypr-island-fs");
    gtk_layer_set_exclusive_zone(GTK_WINDOW(fs_win_), -1);
    gtk_layer_set_anchor(GTK_WINDOW(fs_win_), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(fs_win_), GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(fs_win_), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(fs_win_), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    // On-demand instead of exclusive: the fullscreen song layer only receives
    // keyboard input after it is clicked, so other monitors keep working.
    gtk_layer_set_keyboard_mode(GTK_WINDOW(fs_win_), GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);

    GtkWidget* overlay = gtk_overlay_new();
    gtk_container_add(GTK_CONTAINER(fs_win_), overlay);

    fs_bg_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_hexpand(fs_bg_canvas_, TRUE);
    gtk_widget_set_vexpand(fs_bg_canvas_, TRUE);
    g_signal_connect(fs_bg_canvas_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_fs_backdrop(w, cr);
    }), this);
    gtk_container_add(GTK_CONTAINER(overlay), fs_bg_canvas_);

    GtkWidget* content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(content, TRUE);
    gtk_widget_set_vexpand(content, TRUE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), content);

    // Minimalist top bar: quiet clock on left, monitor switcher + exit fullscreen on right
    GtkWidget* top_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    fs_top_bar_ = top_bar;
    add_css_class(top_bar, "fs-top-bar");
    fs_lbl_clock_ = gtk_label_new(local_clock_hhmm().c_str());
    add_css_class(fs_lbl_clock_, "fs-clock");
    fs_lbl_pomo_ = gtk_label_new("");
    add_css_class(fs_lbl_pomo_, "fs-pomo");

    fs_btn_exit_ = gtk_button_new_with_label("󰊔 Salir");
    add_css_class(fs_btn_exit_, "fs-top-btn");
    connect_clicked(fs_btn_exit_, [this](GtkButton*) { set_fullscreen(false); });

    fs_btn_mon_ = gtk_button_new_with_label("󰍹 Monitor");
    add_css_class(fs_btn_mon_, "fs-top-btn");
    connect_clicked(fs_btn_mon_, [this](GtkButton*) { cycle_monitor(1); });

    gtk_box_pack_start(GTK_BOX(top_bar), fs_lbl_clock_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top_bar), fs_lbl_pomo_, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(top_bar), fs_btn_exit_, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(top_bar), fs_btn_mon_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(content), top_bar, FALSE, FALSE, 0);

    // Main Split Stage: Song on the Left (340px grid) + Animated Lyrics on the Right (580px stage)
    GtkWidget* stage_wrap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(stage_wrap, TRUE);
    gtk_widget_set_vexpand(stage_wrap, TRUE);
    gtk_widget_set_halign(stage_wrap, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(stage_wrap, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_bottom(stage_wrap, 24);

    GtkWidget* split_stage = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 84);
    gtk_widget_set_halign(split_stage, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(split_stage, GTK_ALIGN_CENTER);

    // LEFT COLUMN: The Song (Cover Art + Title + Artist + 2px Timeline + Transport + Spectrum)
    GtkWidget* song_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_valign(song_col, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(song_col, 340, -1);

    fs_art_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(fs_art_canvas_, 340, 340);
    gtk_widget_set_halign(fs_art_canvas_, GTK_ALIGN_START);
    g_signal_connect(fs_art_canvas_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_fs_art_canvas(w, cr);
    }), this);
    gtk_box_pack_start(GTK_BOX(song_col), fs_art_canvas_, FALSE, FALSE, 0);

    fs_lbl_title_ = gtk_label_new("Sin reproducción");
    gtk_widget_set_margin_top(fs_lbl_title_, 24);
    gtk_label_set_xalign(GTK_LABEL(fs_lbl_title_), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(fs_lbl_title_), TRUE);
    gtk_label_set_lines(GTK_LABEL(fs_lbl_title_), 2);
    gtk_label_set_ellipsize(GTK_LABEL(fs_lbl_title_), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(fs_lbl_title_), 24);
    add_css_class(fs_lbl_title_, "fs-song-title");
    gtk_box_pack_start(GTK_BOX(song_col), fs_lbl_title_, FALSE, FALSE, 0);

    fs_lbl_artist_ = gtk_label_new("Reproduce una canción en Spotify");
    gtk_widget_set_margin_top(fs_lbl_artist_, 6);
    gtk_label_set_xalign(GTK_LABEL(fs_lbl_artist_), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(fs_lbl_artist_), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(fs_lbl_artist_), 36);
    add_css_class(fs_lbl_artist_, "fs-song-artist");
    gtk_box_pack_start(GTK_BOX(song_col), fs_lbl_artist_, FALSE, FALSE, 0);

    fs_scale_pos_ = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 100.0, 1.0);
    gtk_widget_set_margin_top(fs_scale_pos_, 20);
    gtk_scale_set_draw_value(GTK_SCALE(fs_scale_pos_), FALSE);
    add_css_class(fs_scale_pos_, "fs-scale");
    g_signal_connect(fs_scale_pos_, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton*, gpointer d) -> gboolean {
        static_cast<IslandApp*>(d)->fs_seeking_ = true;
        return FALSE;
    }), this);
    g_signal_connect(fs_scale_pos_, "button-release-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton*, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->on_fs_seek_end();
    }), this);
    gtk_box_pack_start(GTK_BOX(song_col), fs_scale_pos_, FALSE, FALSE, 0);

    GtkWidget* time_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_top(time_row, 2);
    fs_lbl_pos_ = gtk_label_new("00:00");
    add_css_class(fs_lbl_pos_, "fs-time-lbl");
    fs_lbl_len_ = gtk_label_new("00:00");
    add_css_class(fs_lbl_len_, "fs-time-lbl");
    gtk_box_pack_start(GTK_BOX(time_row), fs_lbl_pos_, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(time_row), fs_lbl_len_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(song_col), time_row, FALSE, FALSE, 0);

    GtkWidget* ctrl_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_top(ctrl_row, 14);
    fs_btn_prev_ = gtk_button_new_with_label("󰒮");
    add_css_class(fs_btn_prev_, "fs-transport-btn");
    connect_clicked(fs_btn_prev_, [this](GtkButton*) { media_action("previous"); });

    fs_btn_play_ = gtk_button_new_with_label("󰐊");
    add_css_class(fs_btn_play_, "fs-play-btn");
    connect_clicked(fs_btn_play_, [this](GtkButton*) { media_action("play-pause"); });

    fs_btn_next_ = gtk_button_new_with_label("󰒭");
    add_css_class(fs_btn_next_, "fs-transport-btn");
    connect_clicked(fs_btn_next_, [this](GtkButton*) { media_action("next"); });

    fs_eq_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(fs_eq_canvas_, 96, 12);
    gtk_widget_set_valign(fs_eq_canvas_, GTK_ALIGN_CENTER);
    g_signal_connect(fs_eq_canvas_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_fs_eq_canvas(w, cr);
    }), this);

    gtk_box_pack_start(GTK_BOX(ctrl_row), fs_btn_prev_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ctrl_row), fs_btn_play_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ctrl_row), fs_btn_next_, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(ctrl_row), fs_eq_canvas_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(song_col), ctrl_row, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(split_stage), song_col, FALSE, FALSE, 0);

    // RIGHT COLUMN: 60fps Cairo + Pango Animated Lyrics Stage
    fs_lyrics_canvas_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(fs_lyrics_canvas_, 580, 520);
    gtk_widget_set_valign(fs_lyrics_canvas_, GTK_ALIGN_CENTER);
    gtk_widget_add_events(fs_lyrics_canvas_,
        GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK |
        GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(fs_lyrics_canvas_, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t* cr, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->draw_fs_lyrics_canvas(w, cr);
    }), this);
    g_signal_connect(fs_lyrics_canvas_, "motion-notify-event", G_CALLBACK(+[](GtkWidget* w, GdkEventMotion* ev, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->on_fs_lyrics_motion(w, ev);
    }), this);
    g_signal_connect(fs_lyrics_canvas_, "leave-notify-event", G_CALLBACK(+[](GtkWidget* w, GdkEventCrossing*, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->on_fs_lyrics_leave(w);
    }), this);
    g_signal_connect(fs_lyrics_canvas_, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton* ev, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->on_fs_lyrics_press(ev);
    }), this);
    g_signal_connect(fs_lyrics_canvas_, "scroll-event", G_CALLBACK(+[](GtkWidget*, GdkEventScroll* ev, gpointer d) -> gboolean {
        return static_cast<IslandApp*>(d)->on_fs_lyrics_scroll(ev);
    }), this);

    gtk_box_pack_start(GTK_BOX(split_stage), fs_lyrics_canvas_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(stage_wrap), split_stage, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(content), stage_wrap, TRUE, TRUE, 0);

    gtk_widget_show_all(overlay);
    gtk_widget_set_visible(fs_lbl_pomo_, FALSE);
}

} // namespace island
