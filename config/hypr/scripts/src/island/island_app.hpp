#pragma once
// ==============================================================================
// island_app.hpp - IslandApp class declaration (GTK3 + LayerShell + Cairo)
// ==============================================================================

#include "core.hpp"
#include "telemetry.hpp"
#include "media.hpp"
#include "lyrics.hpp"

namespace island {

class IslandApp {
public:
    IslandApp(bool start_expanded, std::string tab_override, bool start_fullscreen = false);
    ~IslandApp();
    bool handle_toggle_signal();
    bool handle_reload_signal();
    void quit();

private:
    IslandConfig cfg_;
    std::string lang_;
    Palette palette_;
    std::optional<Palette> spotify_palette_;
    GtkCssProvider* css_provider_ = nullptr;

    std::atomic<bool> expanded_{true};
    std::atomic<bool> fullscreen_{false};
    std::atomic<bool> stop_flag_{false};
    std::atomic<bool> quitting_{false};
    bool pinned_ = false;
    bool hovering_ = false;
    bool modal_open_ = false;
    bool seeking_ = false;
    bool fs_seeking_ = false;
    bool fs_return_expanded_ = false;
    bool cursor_hidden_ = false;
    bool ptr_origin_valid_ = false;
    double ptr_origin_x_ = 0.0;
    double ptr_origin_y_ = 0.0;
    guint cursor_hide_timer_id_ = 0;
    gulong mon_added_sig_ = 0;
    gulong mon_removed_sig_ = 0;

    guint ui_tick_id_ = 0;
    guint show_timer_id_ = 0;
    guint hide_timer_id_ = 0;
    uint64_t expand_gen_ = 0;
    guint resize_follow_id_ = 0;
    double show_started_at_ = 0.0;
    int show_delay_cur_ = 1000;
    guint charge_anim_id_ = 0;
    double hide_started_at_ = 0.0;
    int hide_delay_cur_ = 2000;
    guint drain_anim_id_ = 0;

    double tab_ind_x_ = 0.0;
    double tab_ind_w_ = 76.0;
    double tab_target_x_ = 0.0;
    double tab_target_w_ = 76.0;
    guint tab_anim_id_ = 0;

    GdkPixbuf* art_prev_pix_ = nullptr;
    GdkPixbuf* art_curr_pix_ = nullptr;
    double art_fade_alpha_ = 1.0;
    guint art_fade_id_ = 0;

    GdkPixbuf* fs_art_prev_pix_ = nullptr;
    GdkPixbuf* fs_art_curr_pix_ = nullptr;
    double fs_art_fade_alpha_ = 1.0;
    guint fs_art_fade_id_ = 0;

    std::array<double, 12> eq_levels_{};
    std::array<double, 12> eq_peaks_{};
    guint eq_anim_id_ = 0;
    double eq_phase_ = 0.0;

    double pomo_frac_ = 0.0;
    bool pomo_is_break_ = false;
    bool pomo_running_ = false;

    HwState sys_hw_{};
    SysTelemetry sys_tel_{};
    bool updating_hw_sliders_ = false;
    guint vol_debounce_id_ = 0;
    guint bright_debounce_id_ = 0;
    pid_t caffeine_pid_ = -1;
    std::vector<ClipItem> clip_items_;

    guint scroll_anim_id_ = 0;
    double scroll_target_ = 0.0;
    double manual_scroll_until_ = 0.0;

    struct FsLyricHit {
        double y0 = 0.0;
        double y1 = 0.0;
        double ts = 0.0;
        int idx = -1;
    };
    guint fs_anim_id_ = 0;
    std::vector<FsLyricHit> fs_lyric_hits_;
    std::vector<double> fs_line_focus_;
    std::vector<double> fs_line_hover_;
    int fs_hover_idx_ = -1;
    double fs_scroll_y_ = 0.0;
    double fs_target_scroll_y_ = 0.0;
    bool fs_scroll_inited_ = false;
    double fs_manual_offset_ = 0.0;
    double fs_manual_until_ = 0.0;
    double fs_intro_started_ = 0.0;
    double fs_plain_scroll_y_ = 0.0;
    double fs_plain_max_scroll_ = 0.0;
    std::string fs_plain_text_;
    std::string fs_status_msg_ = "Sin reproducción";
    bool fs_is_instrumental_ = false;

    MediaState media_{};
    bool ls_running_ = false;
    std::vector<localsend::Peer> ls_peers_;
    std::string ls_selected_ip_;
    bool ls_scanning_ = false;
    bool ls_sending_ = false;
    std::unique_ptr<localsend::MulticastListener> mcast_listener_;

    std::string current_track_key_;
    std::string current_art_url_;
    bool lyrics_visible_ = true;
    std::string lyrics_source_;
    std::vector<std::pair<double, std::string>> synced_lines_;
    std::vector<std::pair<GtkWidget*, GtkWidget*>> lyric_widgets_;
    int active_lyric_idx_ = -1;
    bool lyric_scroll_pending_ = false;

    // GTK Widgets
    GtkWidget* win_ = nullptr;
    GtkWidget* mode_stack_ = nullptr;
    GtkWidget* collapsed_view_ = nullptr;
    GtkWidget* expanded_view_ = nullptr;
    GtkWidget* collapsed_stack_ = nullptr;
    GtkWidget* hover_strip_ = nullptr;
    GtkWidget* mini_box_ = nullptr;
    GtkWidget* lbl_mini_ = nullptr;

    GtkWidget* outer_ = nullptr;
    GtkWidget* header_box_ = nullptr;
    GtkWidget* btn_tab_spotify_ = nullptr;
    GtkWidget* btn_tab_pomo_ = nullptr;
    GtkWidget* btn_tab_ls_ = nullptr;
    GtkWidget* btn_tab_sys_ = nullptr;
    GtkWidget* btn_mon_ = nullptr;
    GtkWidget* btn_fs_ = nullptr;
    GtkWidget* btn_pin_ = nullptr;
    GtkWidget* lbl_hdr_pomo_ = nullptr;
    GtkWidget* rail_canvas_ = nullptr;
    GtkWidget* stack_ = nullptr;

    // Fullscreen Song Mode widgets (Left: Song, Right: Animated Cairo/Pango Lyrics)
    GtkWidget* fs_win_ = nullptr;
    GtkWidget* fs_bg_canvas_ = nullptr;
    GtkWidget* fs_top_bar_ = nullptr;
    GtkWidget* fs_lbl_clock_ = nullptr;
    GtkWidget* fs_lbl_pomo_ = nullptr;
    GtkWidget* fs_btn_mon_ = nullptr;
    GtkWidget* fs_btn_exit_ = nullptr;
    GtkWidget* fs_art_canvas_ = nullptr;
    GtkWidget* fs_lbl_title_ = nullptr;
    GtkWidget* fs_lbl_artist_ = nullptr;
    GtkWidget* fs_lbl_pos_ = nullptr;
    GtkWidget* fs_scale_pos_ = nullptr;
    GtkWidget* fs_lbl_len_ = nullptr;
    GtkWidget* fs_btn_prev_ = nullptr;
    GtkWidget* fs_btn_play_ = nullptr;
    GtkWidget* fs_btn_next_ = nullptr;
    GtkWidget* fs_eq_canvas_ = nullptr;
    GtkWidget* fs_lyrics_canvas_ = nullptr;

    // Spotify widgets
    GtkWidget* art_canvas_ = nullptr;
    GtkWidget* lbl_title_ = nullptr;
    GtkWidget* eq_canvas_ = nullptr;
    GtkWidget* lbl_player_ = nullptr;
    GtkWidget* lbl_artist_ = nullptr;
    GtkWidget* lbl_pos_ = nullptr;
    GtkWidget* scale_pos_ = nullptr;
    GtkWidget* lbl_len_ = nullptr;
    GtkWidget* btn_play_ = nullptr;
    GtkWidget* btn_lyrics_toggle_ = nullptr;
    GtkWidget* btn_spotify_fs_ = nullptr;
    GtkWidget* lyrics_wrap_ = nullptr;
    GtkWidget* lbl_lyrics_tag_ = nullptr;
    GtkWidget* lyrics_scroll_ = nullptr;
    GtkWidget* lyrics_vbox_ = nullptr;

    // Pomodoro widgets
    GtkWidget* lbl_pomo_phase_ = nullptr;
    GtkWidget* lbl_pomo_clock_ = nullptr;
    GtkWidget* pomo_canvas_ = nullptr;
    GtkWidget* btn_pomo_toggle_ = nullptr;
    GtkWidget* btn_pomo_skip_ = nullptr;

    // LocalSend widgets
    GtkWidget* lbl_ls_status_ = nullptr;
    GtkWidget* btn_ls_scan_ = nullptr;
    GtkWidget* lbl_ls_ip_ = nullptr;
    GtkWidget* btn_ls_open_ = nullptr;
    GtkWidget* ls_peers_box_ = nullptr;
    GtkWidget* lbl_ls_drop_ = nullptr;
    GtkWidget* lbl_ls_info_ = nullptr;
    GtkWidget* ls_progress_ = nullptr;
    GtkWidget* entry_ls_text_ = nullptr;
    GtkWidget* btn_ls_clip_ = nullptr;
    GtkWidget* btn_ls_pick_ = nullptr;

    // Sys widgets
    GtkWidget* lbl_sys_cpu_ = nullptr;
    GtkWidget* lbl_sys_mem_ = nullptr;
    GtkWidget* lbl_sys_bat_ = nullptr;
    GtkWidget* tel_cpu_canvas_ = nullptr;
    GtkWidget* tel_mem_canvas_ = nullptr;
    GtkWidget* tel_bat_canvas_ = nullptr;
    GtkWidget* btn_sys_mute_ = nullptr;
    GtkWidget* scale_sys_vol_ = nullptr;
    GtkWidget* lbl_sys_vol_ = nullptr;
    GtkWidget* bright_row_ = nullptr;
    GtkWidget* scale_sys_bright_ = nullptr;
    GtkWidget* lbl_sys_bright_ = nullptr;
    GtkWidget* btn_pwr_saver_ = nullptr;
    GtkWidget* btn_pwr_balanced_ = nullptr;
    GtkWidget* btn_pwr_perf_ = nullptr;
    GtkWidget* btn_sys_picker_ = nullptr;
    GtkWidget* btn_sys_shot_ = nullptr;
    GtkWidget* btn_sys_caffeine_ = nullptr;
    GtkWidget* btn_sys_settings_ = nullptr;
    GtkWidget* lbl_clip_hdr_ = nullptr;
    GtkWidget* clip_box_ = nullptr;

    std::string t(const std::string& es, const std::string& en) const {
        return lang_ == "en" ? en : es;
    }

    std::string current_tab() const {
        const char* n = stack_ ? gtk_stack_get_visible_child_name(GTK_STACK(stack_)) : nullptr;
        return n ? std::string(n) : "spotify";
    }

    const Palette& active_palette() const {
        if (current_tab() == "spotify" && spotify_palette_.has_value()) {
            return *spotify_palette_;
        }
        return palette_;
    }

    const Palette& fs_palette() const {
        return spotify_palette_.has_value() ? *spotify_palette_ : palette_;
    }

    void apply_language();

    // --------------------------------------------------------------------------
    // Sharp Minimalist CSS Theme (0px border-radius + dynamic Spotify palette)
    // --------------------------------------------------------------------------
    void apply_css();

    // --------------------------------------------------------------------------
    // UI Construction
    // --------------------------------------------------------------------------
    GtkWidget* build_collapsed_view();

    GtkWidget* build_expanded_view();

    GtkWidget* build_spotify_tab();

    GtkWidget* build_pomodoro_tab();

    GtkWidget* build_localsend_tab();

    GtkWidget* build_sys_tab();

    void build_fullscreen_window();

    // --------------------------------------------------------------------------
    // Cairo Custom Renderers & 60fps Choreographed Motion (0% idle CPU)
    // --------------------------------------------------------------------------
    gboolean draw_hover_bar(GtkWidget* widget, cairo_t* cr);

    gboolean draw_header_rail(GtkWidget* widget, cairo_t* cr);

    gboolean draw_art_canvas(GtkWidget* widget, cairo_t* cr);

    gboolean draw_eq_canvas(GtkWidget* widget, cairo_t* cr);

    gboolean draw_pomo_rail(GtkWidget* widget, cairo_t* cr);

    gboolean draw_mini_meter(GtkWidget* widget, cairo_t* cr, int kind);

    gboolean draw_fs_backdrop(GtkWidget* widget, cairo_t* cr);

    gboolean draw_fs_art_canvas(GtkWidget* widget, cairo_t* cr);

    gboolean draw_fs_eq_canvas(GtkWidget* widget, cairo_t* cr);

    gboolean draw_fs_lyrics_canvas(GtkWidget* widget, cairo_t* cr);

    void ensure_fs_anim_loop();

    bool step_fs_anim();

    gboolean on_fs_lyrics_motion(GtkWidget* widget, GdkEventMotion* ev);

    gboolean on_fs_lyrics_leave(GtkWidget* widget);

    gboolean on_fs_lyrics_press(GdkEventButton* ev);

    gboolean on_fs_lyrics_scroll(GdkEventScroll* ev);

    void schedule_tab_indicator_sync();

    void sync_tab_indicator_target();

    void ensure_eq_loop();

    bool step_eq_anim();

    void start_art_crossfade(GdkPixbuf* new_pix);

    void start_fs_art_crossfade(GdkPixbuf* new_pix);

    // --------------------------------------------------------------------------
    // Expand / Collapse / Hover Cooldowns / Pinning
    // --------------------------------------------------------------------------
    void resize_window();

    void start_resize_follow(int duration_ms = 200);

    void set_hover_pending(bool active);

    void cancel_show_timer();

    void cancel_hide_timer();

    void schedule_show();

    void schedule_hide();

    void set_expanded(bool expand);

    gboolean on_enter(GdkEventCrossing* ev);

    gboolean on_motion(GdkEventMotion* ev);

    gboolean on_leave(GdkEventCrossing* ev);

    void toggle_pin();

    void apply_configured_monitor();

    void cycle_monitor(int step = 1);

    void set_target_monitor(const std::string& mon_name, bool persist = true);

    void update_monitor_ui(const std::vector<ResolvedMonitor>& mons, GdkMonitor* active_gmon);

    void set_cursor_hidden(bool hidden);

    void arm_cursor_hide_on_open();

    void handle_pointer_motion(double rx, double ry);

    void set_fullscreen(bool enable, std::optional<bool> from_expanded = std::nullopt);

    gboolean on_fs_key_press(GdkEventKey* ev);

    void update_outer_theme_class();

    void switch_tab(const std::string& tab_name, bool resize = true, bool auto_scan = true);

    gboolean on_key_press(GdkEventKey* ev);

    // --------------------------------------------------------------------------
    // Spotify & Lyrics Actions
    // --------------------------------------------------------------------------
    void media_action(const std::string& action);

    void open_spotify();

    gboolean on_seek_end();

    gboolean on_fs_seek_end();

    void toggle_lyrics();

    void force_reload_lyrics();

double current_playback_pos() const;

    void smooth_scroll_to(double target_y);

    void request_lyric_resync();

    void try_scroll_to_active_lyric();

    static void clear_container(GtkWidget* container);

    void clear_lyrics_box();

    void set_lyrics_message(const std::string& msg);

    void seek_to(double seconds);

    void sync_lyric_highlight(double pos);

    void apply_lyrics_result(const std::string& track_key, const LyricsData& data);

    void apply_art_path(const std::string& art_url, const std::string& path);

void load_track_assets_async(std::string track_key, std::string artist, std::string title,
                             std::string album, double duration, std::string art_url, bool force_lyrics = false);

    // --------------------------------------------------------------------------
    // Sys Tab Actions
    // --------------------------------------------------------------------------
    void refresh_sys_async();

    void apply_sys_data(const HwState& hw, const std::vector<ClipItem>& clips);

    void render_clip_items();

    void on_sys_toggle_mute();

    void on_sys_vol_changed(GtkRange* range);

    void on_sys_bright_changed(GtkRange* range);

    void update_power_profile_ui(const std::string& prof);

    void on_sys_set_power_profile(const std::string& prof);

    void on_sys_color_picker();

    void on_sys_screenshot();

    bool caffeine_alive();

    void stop_caffeine();

    void on_sys_toggle_caffeine();

    void on_sys_open_settings();

    // --------------------------------------------------------------------------
    // LocalSend Tab Actions
    // --------------------------------------------------------------------------
    const localsend::Peer* ls_selected_peer();

    void ls_select_peer(const std::string& ip);

    void render_ls_peers();

    void sort_ls_peers();

    void on_ls_peer_found(const localsend::Peer& peer);

    void ls_scan_devices();

    void ls_send_files_direct(const std::vector<std::string>& files);

    void ls_send_text_direct(const std::string& text);

    void ls_send_entry_text();

    void on_ls_drop(GtkSelectionData* sel_data);

    void ls_pick_files();

    void ls_send_clipboard();

    // --------------------------------------------------------------------------
    // Background Workers & 150ms Smooth UI Tick
    // --------------------------------------------------------------------------
    void poll_worker();

    void hypr_ipc_worker();

    void on_hypr_window_opened(const std::string& event_line);

    void apply_polled_data(const MediaState& st, bool ls_on);

    bool ui_tick();
};

    int run_gui(int argc, char** argv, bool start_expanded, const std::string& tab_override, bool start_fullscreen = false);

} // namespace island
