// ==============================================================================
// sys.cpp - System tab actions (audio, brightness, tools)
// ==============================================================================

#include "island_app.hpp"

namespace island {

void IslandApp::refresh_sys_async() {
    std::thread([this]() {
        HwState hw = get_audio_brightness_state();
        auto clips = get_cliphist_recent(3);
        main_idle([this, hw, clips = std::move(clips)]() { apply_sys_data(hw, clips); });
    }).detach();
}

void IslandApp::apply_sys_data(const HwState& hw, const std::vector<ClipItem>& clips) {
    sys_hw_ = hw;
    clip_items_ = clips;
    updating_hw_sliders_ = true;
    gtk_button_set_label(GTK_BUTTON(btn_sys_mute_), hw.muted ? "󰝟" : "󰕾");
    gtk_range_set_value(GTK_RANGE(scale_sys_vol_), std::clamp(hw.vol, 0, 100));
    gtk_label_set_text(GTK_LABEL(lbl_sys_vol_), (hw.muted ? std::string("MUTE") : (std::to_string(hw.vol) + "%")).c_str());

    if (hw.bright >= 0) {
        gtk_widget_set_visible(bright_row_, TRUE);
        gtk_range_set_value(GTK_RANGE(scale_sys_bright_), std::clamp(hw.bright, 5, 100));
        gtk_label_set_text(GTK_LABEL(lbl_sys_bright_), (std::to_string(hw.bright) + "%").c_str());
    } else {
        gtk_widget_set_visible(bright_row_, FALSE);
    }
    updating_hw_sliders_ = false;
    update_power_profile_ui(hw.power_profile);
    render_clip_items();
}

void IslandApp::render_clip_items() {
    clear_container(clip_box_);
    if (clip_items_.empty()) {
        GtkWidget* lbl = gtk_label_new(t("Portapapeles vacío", "Clipboard empty").c_str());
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
        add_css_class(lbl, "track-sub");
        gtk_box_pack_start(GTK_BOX(clip_box_), lbl, FALSE, FALSE, 2);
        gtk_widget_show_all(clip_box_);
        return;
    }
    for (const auto& [cid, preview] : clip_items_) {
        std::string clean;
        bool prev_sp = false;
        for (char c : preview) {
            if (std::isspace(static_cast<unsigned char>(c))) {
                if (!prev_sp) { clean.push_back(' '); prev_sp = true; }
            } else {
                clean.push_back(c);
                prev_sp = false;
            }
        }
        GtkWidget* btn = gtk_button_new();
        add_css_class(btn, "clip-btn");
        GtkWidget* lbl = gtk_label_new(clean.c_str());
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(lbl), 56);
        gtk_container_add(GTK_CONTAINER(btn), lbl);
        std::string item_id = cid;
        connect_clicked(btn, [this, item_id, lbl, clean](GtkButton*) {
            gtk_label_set_text(GTK_LABEL(lbl), t("✓ Copiado al portapapeles", "✓ Copied to clipboard").c_str());
            g_object_ref(lbl);
            main_timeout(900, [lbl, clean]() {
                if (gtk_widget_get_realized(lbl)) gtk_label_set_text(GTK_LABEL(lbl), clean.c_str());
                g_object_unref(lbl);
                return false;
            });
            std::thread([item_id]() {
                auto dec = hypr::run_cmd({"cliphist", "decode", item_id});
                if (dec.code == 0 && hypr::has_bin("wl-copy")) {
                    hypr::run_cmd({"wl-copy"}, dec.out, false);
                }
            }).detach();
        });
        gtk_box_pack_start(GTK_BOX(clip_box_), btn, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(clip_box_);
}

void IslandApp::on_sys_toggle_mute() {
    std::thread([this]() {
        if (hypr::has_bin("wpctl")) {
            hypr::run_cmd({"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"}, "", false);
        }
        HwState hw = get_audio_brightness_state();
        main_idle([this, hw]() { apply_sys_data(hw, clip_items_); });
    }).detach();
}

void IslandApp::on_sys_vol_changed(GtkRange* range) {
    if (updating_hw_sliders_) return;
    int val = static_cast<int>(std::round(gtk_range_get_value(range)));
    gtk_label_set_text(GTK_LABEL(lbl_sys_vol_), (std::to_string(val) + "%").c_str());
    if (vol_debounce_id_) g_source_remove(vol_debounce_id_);
    vol_debounce_id_ = main_timeout(45, [this, val]() {
        vol_debounce_id_ = 0;
        hypr::spawn_detached({"wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", std::to_string(val) + "%"});
        return false;
    });
}

void IslandApp::on_sys_bright_changed(GtkRange* range) {
    if (updating_hw_sliders_) return;
    int val = std::max(5, static_cast<int>(std::round(gtk_range_get_value(range))));
    gtk_label_set_text(GTK_LABEL(lbl_sys_bright_), (std::to_string(val) + "%").c_str());
    if (bright_debounce_id_) g_source_remove(bright_debounce_id_);
    bright_debounce_id_ = main_timeout(45, [this, val]() {
        bright_debounce_id_ = 0;
        hypr::spawn_detached({"brightnessctl", "set", std::to_string(val) + "%"});
        return false;
    });
}

void IslandApp::update_power_profile_ui(const std::string& prof) {
    if (btn_pwr_saver_) {
        if (prof == "power-saver") add_css_class(btn_pwr_saver_, "active");
        else remove_css_class(btn_pwr_saver_, "active");
    }
    if (btn_pwr_balanced_) {
        if (prof == "balanced") add_css_class(btn_pwr_balanced_, "active");
        else remove_css_class(btn_pwr_balanced_, "active");
    }
    if (btn_pwr_perf_) {
        if (prof == "performance") add_css_class(btn_pwr_perf_, "active");
        else remove_css_class(btn_pwr_perf_, "active");
    }
}

void IslandApp::on_sys_set_power_profile(const std::string& prof) {
    update_power_profile_ui(prof);
    std::thread([this, prof]() {
        fs::path bin = hypr::self_dir() / "power-mode";
        if (::access(bin.c_str(), X_OK) != 0) {
            bin = hypr::xdg_config_home() / "hypr" / "scripts" / "power-mode";
        }
        if (::access(bin.c_str(), X_OK) == 0) {
            hypr::run_cmd({bin.string(), "set", prof}, "", false);
        } else if (hypr::has_bin("powerprofilesctl")) {
            hypr::run_cmd({"powerprofilesctl", "set", prof}, "", false);
            if (hypr::has_bin("pkill")) {
                hypr::run_cmd({"pkill", "-RTMIN+9", "-x", "waybar"}, "", false);
            }
        }
        HwState hw = get_audio_brightness_state();
        main_idle([this, hw]() { apply_sys_data(hw, clip_items_); });
    }).detach();
}

void IslandApp::on_sys_color_picker() {
    set_expanded(false);
    std::thread([]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(220));
        if (hypr::has_bin("hyprpicker")) {
            auto res = hypr::run_cmd({"hyprpicker", "-a"});
            std::string picked = hypr::trim(res.out);
            if (!picked.empty() && hypr::has_bin("notify-send")) {
                hypr::spawn_detached({"notify-send", "-u", "low", "Color Picker", picked});
            }
        }
    }).detach();
}

void IslandApp::on_sys_screenshot() {
    set_expanded(false);
    std::thread([]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(220));
        if (hypr::has_bin("grim") && hypr::has_bin("slurp") && hypr::has_bin("wl-copy")) {
            hypr::spawn_shell_detached("grim -g \"$(slurp)\" - | wl-copy");
        }
    }).detach();
}

bool IslandApp::caffeine_alive() {
    if (caffeine_pid_ <= 0) return false;
    int st = 0;
    pid_t r = ::waitpid(caffeine_pid_, &st, WNOHANG);
    if (r == 0) return true;
    caffeine_pid_ = -1;
    return false;
}

void IslandApp::stop_caffeine() {
    if (caffeine_pid_ > 0) {
        ::kill(caffeine_pid_, SIGTERM);
        int st = 0;
        ::waitpid(caffeine_pid_, &st, 0);
        caffeine_pid_ = -1;
    }
}

void IslandApp::on_sys_toggle_caffeine() {
    if (caffeine_alive()) {
        stop_caffeine();
        remove_css_class(btn_sys_caffeine_, "active");
        return;
    }
    if (!hypr::has_bin("systemd-inhibit")) return;
    pid_t pid = ::fork();
    if (pid == 0) {
        int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            if (devnull > 2) ::close(devnull);
        }
        ::execlp("systemd-inhibit", "systemd-inhibit",
                 "--what=idle:sleep", "--who=HyprIsland", "--why=Modo Cafe activo",
                 "sleep", "infinity", static_cast<char*>(nullptr));
        _exit(127);
    }
    if (pid > 0) {
        caffeine_pid_ = pid;
        add_css_class(btn_sys_caffeine_, "active");
    }
}

void IslandApp::on_sys_open_settings() {
    if (!pinned_) set_expanded(false);
    fs::path bin = hypr::self_dir() / "dotfiles-settings";
    if (::access(bin.c_str(), X_OK) != 0) {
        bin = hypr::xdg_config_home() / "hypr" / "scripts" / "dotfiles-settings";
    }
    if (hypr::has_bin("kitty") && ::access(bin.c_str(), X_OK) == 0) {
        hypr::spawn_detached({"kitty", "--class", "dotfiles-settings", "-e", bin.string()});
    }
}

} // namespace island
