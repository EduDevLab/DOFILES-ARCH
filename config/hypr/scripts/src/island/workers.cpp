// ==============================================================================
// workers.cpp - Background workers & 150ms smooth UI tick
// ==============================================================================

#include "island_app.hpp"

namespace island {

void IslandApp::poll_worker() {
    while (!stop_flag_.load(std::memory_order_relaxed)) {
        MediaState st = get_media_state();
        bool ls = localsend_is_running();
        main_idle([this, st = std::move(st), ls]() { apply_polled_data(st, ls); });

        int wait_ms = (expanded_.load(std::memory_order_relaxed) || fullscreen_.load(std::memory_order_relaxed)) ? 700 : 1500;
        int elapsed = 0;
        while (!stop_flag_.load(std::memory_order_relaxed) && elapsed < wait_ms) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            elapsed += 100;
        }
    }
}

void IslandApp::hypr_ipc_worker() {
    const char* sig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (!sig || !*sig) return;
    std::string xdg_rt = std::getenv("XDG_RUNTIME_DIR")
                       ? std::string(std::getenv("XDG_RUNTIME_DIR"))
                       : ("/run/user/" + std::to_string(::getuid()));
    std::string sock_path = xdg_rt + "/hypr/" + sig + "/.socket2.sock";
    std::error_code ec;
    if (!fs::exists(sock_path, ec)) return;

    while (!stop_flag_.load(std::memory_order_relaxed)) {
        int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) break;

        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path.c_str());

        if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            std::string buf;
            char chunk[4096];
            while (!stop_flag_.load(std::memory_order_relaxed)) {
                pollfd pfd{fd, POLLIN, 0};
                int prc = ::poll(&pfd, 1, 600);
                if (prc == 0) continue;
                if (prc < 0) { if (errno == EINTR) continue; break; }
                ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
                if (n <= 0) break;
                buf.append(chunk, static_cast<size_t>(n));
                size_t nl;
                while ((nl = buf.find('\n')) != std::string::npos) {
                    std::string line = buf.substr(0, nl);
                    buf.erase(0, nl + 1);
                    if (line.rfind("openwindow>>", 0) == 0) {
                        main_idle([this, line]() { on_hypr_window_opened(line); });
                    }
                }
            }
        }
        ::close(fd);
        for (int i = 0; i < 15 && !stop_flag_.load(std::memory_order_relaxed); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
    }
}

void IslandApp::on_hypr_window_opened(const std::string& event_line) {
    if (fullscreen_ || !expanded_ || !cfg_.auto_hide_on_app || pinned_ || modal_open_) return;
    std::string low = event_line;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (low.find("localsend") != std::string::npos && current_tab() == "localsend") return;
    set_expanded(false);
}

void IslandApp::apply_polled_data(const MediaState& st, bool ls_on) {
    media_ = st;
    ls_running_ = ls_on;

    gtk_label_set_text(GTK_LABEL(lbl_title_), st.title.c_str());
    std::string sub = st.artist + (st.album.empty() ? "" : (" · " + st.album));
    gtk_label_set_text(GTK_LABEL(lbl_artist_), sub.c_str());
    std::string pl_up = st.player.empty() ? "MPRIS" : st.player;
    std::transform(pl_up.begin(), pl_up.end(), pl_up.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    gtk_label_set_text(GTK_LABEL(lbl_player_), pl_up.c_str());
    gtk_button_set_label(GTK_BUTTON(btn_play_), st.status == "Playing" ? "󰏤" : "󰐊");

    if (fs_lbl_title_ && fs_lbl_artist_) {
        std::string fs_t = st.active ? st.title : t("Sin reproducción", "Nothing playing");
        std::string fs_sub = st.active
            ? (st.artist + (st.album.empty() ? "" : ("  —  " + st.album)))
            : t("Reproduce una canción en Spotify", "Play a track in Spotify");
        gtk_label_set_text(GTK_LABEL(fs_lbl_title_), fs_t.c_str());
        gtk_label_set_text(GTK_LABEL(fs_lbl_artist_), fs_sub.c_str());
        gtk_button_set_label(GTK_BUTTON(fs_btn_play_), st.status == "Playing" ? "󰏤" : "󰐊");
    }
    ensure_eq_loop();

    std::string track_key = st.active ? (st.artist + "|" + st.title) : "";
    if (track_key != current_track_key_) {
        current_track_key_ = track_key;
        current_art_url_ = st.art_url;
        synced_lines_.clear();
        manual_scroll_until_ = 0.0;
        fs_manual_offset_ = 0.0;
        fs_manual_until_ = 0.0;
        if (!st.active) {
            start_art_crossfade(nullptr);
            start_fs_art_crossfade(nullptr);
            spotify_palette_.reset();
            apply_css();
            update_outer_theme_class();
            if (fs_bg_canvas_) gtk_widget_queue_draw(fs_bg_canvas_);
            gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Letras", "󰄬  Lyrics").c_str());
            set_lyrics_message(t("Sin reproducción", "Nothing playing"));
        } else {
            if (st.art_url.empty()) {
                start_art_crossfade(nullptr);
                start_fs_art_crossfade(nullptr);
                spotify_palette_.reset();
                apply_css();
                update_outer_theme_class();
                if (fs_bg_canvas_) gtk_widget_queue_draw(fs_bg_canvas_);
            }
            gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Letras", "󰄬  Lyrics").c_str());
            set_lyrics_message(t("Cargando...", "Loading..."));
            load_track_assets_async(track_key, st.artist, st.title, st.album, st.length, st.art_url);
        }
    }

    if (!ls_peers_.empty()) {
        gtk_label_set_text(GTK_LABEL(lbl_ls_status_),
            t("● " + std::to_string(ls_peers_.size()) + " EN RED",
              "● " + std::to_string(ls_peers_.size()) + " ONLINE").c_str());
        remove_css_class(lbl_ls_status_, "status-off");
        add_css_class(lbl_ls_status_, "status-on");
    } else if (ls_on) {
        gtk_label_set_text(GTK_LABEL(lbl_ls_status_), t("● APP ACTIVA", "● APP ACTIVE").c_str());
        remove_css_class(lbl_ls_status_, "status-off");
        add_css_class(lbl_ls_status_, "status-on");
    } else {
        gtk_label_set_text(GTK_LABEL(lbl_ls_status_), "○ LOCALSEND");
        remove_css_class(lbl_ls_status_, "status-on");
        add_css_class(lbl_ls_status_, "status-off");
    }
}

bool IslandApp::ui_tick() {
    double pos = current_playback_pos();
    double length = media_.length;
    if (media_.active && std::isfinite(length) && length > 0.5) {
        std::string pos_s = format_mmss(pos);
        std::string len_s = format_mmss(length);
        gtk_label_set_text(GTK_LABEL(lbl_pos_), pos_s.c_str());
        gtk_label_set_text(GTK_LABEL(lbl_len_), len_s.c_str());
        if (!seeking_) {
            gtk_range_set_range(GTK_RANGE(scale_pos_), 0.0, length);
            gtk_range_set_value(GTK_RANGE(scale_pos_), std::clamp(pos, 0.0, length));
        }
        if (fs_lbl_pos_ && fs_lbl_len_ && fs_scale_pos_) {
            gtk_label_set_text(GTK_LABEL(fs_lbl_pos_), pos_s.c_str());
            gtk_label_set_text(GTK_LABEL(fs_lbl_len_), len_s.c_str());
            if (!fs_seeking_) {
                gtk_range_set_range(GTK_RANGE(fs_scale_pos_), 0.0, length);
                gtk_range_set_value(GTK_RANGE(fs_scale_pos_), std::clamp(pos, 0.0, length));
            }
        }
    } else {
        gtk_label_set_text(GTK_LABEL(lbl_pos_), "00:00");
        gtk_label_set_text(GTK_LABEL(lbl_len_), "00:00");
        if (!seeking_) {
            gtk_range_set_range(GTK_RANGE(scale_pos_), 0.0, 100.0);
            gtk_range_set_value(GTK_RANGE(scale_pos_), 0.0);
        }
        if (fs_lbl_pos_ && fs_lbl_len_ && fs_scale_pos_) {
            gtk_label_set_text(GTK_LABEL(fs_lbl_pos_), "00:00");
            gtk_label_set_text(GTK_LABEL(fs_lbl_len_), "00:00");
            if (!fs_seeking_) {
                gtk_range_set_range(GTK_RANGE(fs_scale_pos_), 0.0, 100.0);
                gtk_range_set_value(GTK_RANGE(fs_scale_pos_), 0.0);
            }
        }
    }
    if (media_.active && ((expanded_ && current_tab() == "spotify") || fullscreen_)) {
        sync_lyric_highlight(pos);
    }
    if (fullscreen_ && fs_lbl_clock_) {
        gtk_label_set_text(GTK_LABEL(fs_lbl_clock_), local_clock_hhmm().c_str());
    }

    // Live Pomodoro
    PomoState pomo = read_pomodoro_fast();
    std::string ph_txt = (pomo.phase == "long_break") ? t("Descanso largo", "Long break")
                       : ((pomo.phase == "short_break") ? t("Descanso", "Break") : t("Enfoque", "Focus"));
    double pomo_total = std::max(1.0, 60.0 * static_cast<double>(
        pomo.phase == "long_break" ? pomo.long_min : (pomo.phase == "short_break" ? pomo.short_min : pomo.work_min)
    ));

    std::string clock_txt;
    double new_frac = 0.0;
    if (pomo.status == "running") {
        double rem = std::max(0.0, pomo.end_time - wall_now());
        clock_txt = format_mmss(rem);
        gtk_label_set_text(GTK_LABEL(lbl_pomo_phase_), ("󰔟 " + ph_txt + " #" + std::to_string(pomo.sessions)).c_str());
        gtk_button_set_label(GTK_BUTTON(btn_pomo_toggle_), t("󰏤 Pausar", "󰏤 Pause").c_str());
        gtk_label_set_text(GTK_LABEL(lbl_hdr_pomo_), ("󰔟 " + clock_txt).c_str());
        if (fs_lbl_pomo_) {
            gtk_label_set_text(GTK_LABEL(fs_lbl_pomo_), ("󰔟 " + clock_txt).c_str());
            gtk_widget_set_visible(fs_lbl_pomo_, TRUE);
        }
        new_frac = std::clamp(1.0 - rem / pomo_total, 0.0, 1.0);
    } else if (pomo.status == "paused") {
        clock_txt = format_mmss(pomo.remaining);
        gtk_label_set_text(GTK_LABEL(lbl_pomo_phase_),
            ("󰏤 " + ph_txt + " (" + t("Pausa", "Paused") + ") #" + std::to_string(pomo.sessions)).c_str());
        gtk_button_set_label(GTK_BUTTON(btn_pomo_toggle_), t("󰐊 Reanudar", "󰐊 Resume").c_str());
        gtk_label_set_text(GTK_LABEL(lbl_hdr_pomo_), ("󰏤 " + clock_txt).c_str());
        if (fs_lbl_pomo_) {
            gtk_label_set_text(GTK_LABEL(fs_lbl_pomo_), ("󰏤 " + clock_txt).c_str());
            gtk_widget_set_visible(fs_lbl_pomo_, TRUE);
        }
        new_frac = std::clamp(1.0 - pomo.remaining / pomo_total, 0.0, 1.0);
    } else {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%02d:00", pomo.work_min);
        clock_txt = buf;
        gtk_label_set_text(GTK_LABEL(lbl_pomo_phase_),
            ("󰔟 Pomodoro (" + t("Inactivo", "Idle") + ") #" + std::to_string(pomo.sessions)).c_str());
        gtk_button_set_label(GTK_BUTTON(btn_pomo_toggle_), t("󰐊 Iniciar", "󰐊 Start").c_str());
        gtk_label_set_text(GTK_LABEL(lbl_hdr_pomo_), "");
        if (fs_lbl_pomo_) gtk_widget_set_visible(fs_lbl_pomo_, FALSE);
        new_frac = 0.0;
    }

    bool pomo_changed = std::abs(new_frac - pomo_frac_) > 0.004
                     || pomo_running_ != (pomo.status == "running")
                     || pomo_is_break_ != (pomo.phase != "work");
    pomo_frac_ = new_frac;
    pomo_running_ = (pomo.status == "running");
    pomo_is_break_ = (pomo.phase != "work");
    if (pomo_changed) {
        if (expanded_ && current_tab() == "pomodoro") gtk_widget_queue_draw(pomo_canvas_);
        else if (!expanded_ && cfg_.collapsed_style == "bar") gtk_widget_queue_draw(hover_strip_);
    }

    gtk_label_set_text(GTK_LABEL(lbl_pomo_clock_), clock_txt.c_str());
    remove_css_class(lbl_pomo_clock_, "break");
    remove_css_class(lbl_pomo_clock_, "idle");
    if (pomo.status == "idle") add_css_class(lbl_pomo_clock_, "idle");
    else if (pomo.phase != "work") add_css_class(lbl_pomo_clock_, "break");

    if (expanded_ && current_tab() == "sys") {
        sys_tel_ = read_sys_telemetry_fast();
        gtk_label_set_text(GTK_LABEL(lbl_sys_cpu_), (std::to_string(sys_tel_.cpu_pct) + "%").c_str());
        gtk_label_set_text(GTK_LABEL(lbl_sys_mem_), sys_tel_.mem_str.c_str());
        if (sys_tel_.bat_pct >= 0) {
            std::string btxt = (sys_tel_.bat_charging ? "⚡" : "") + std::to_string(sys_tel_.bat_pct) + "%";
            gtk_label_set_text(GTK_LABEL(lbl_sys_bat_), btxt.c_str());
        } else {
            gtk_label_set_text(GTK_LABEL(lbl_sys_bat_), "AC");
        }
        gtk_widget_queue_draw(tel_cpu_canvas_);
        gtk_widget_queue_draw(tel_mem_canvas_);
        gtk_widget_queue_draw(tel_bat_canvas_);
    }

    if (!expanded_ && cfg_.collapsed_style == "mini") {
        std::string mini;
        if (media_.active && media_.status == "Playing") {
            std::string short_t = media_.title.size() > 24 ? media_.title.substr(0, 24) : media_.title;
            mini = "󰓇 " + short_t;
        }
        if (pomo.status == "running") {
            if (!mini.empty()) mini += " · ";
            mini += "󰔟 " + clock_txt;
        }
        gtk_label_set_text(GTK_LABEL(lbl_mini_), (mini.empty() ? "󰀻" : mini).c_str());
    }
    return true;
}

} // namespace island
