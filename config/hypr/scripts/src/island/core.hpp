#pragma once
// ==============================================================================
// core.hpp - Time, GLib helpers, paths, config, language, palette & utilities
// ==============================================================================

#include "island_deps.hpp"

namespace island {

double mono_now();
double wall_now();

// RAII GLib / GTK C++20 Callback Helpers (zero memory leaks)
template <typename Fn>
guint main_idle(Fn&& fn) {
    using F = std::decay_t<Fn>;
    auto* heap_fn = new F(std::forward<Fn>(fn));
    return g_idle_add_full(
        G_PRIORITY_DEFAULT_IDLE,
        [](gpointer data) -> gboolean {
            (*static_cast<F*>(data))();
            return G_SOURCE_REMOVE;
        },
        heap_fn,
        [](gpointer data) { delete static_cast<F*>(data); }
    );
}

template <typename Fn>
guint main_timeout(guint interval_ms, Fn&& fn) {
    using F = std::decay_t<Fn>;
    auto* heap_fn = new F(std::forward<Fn>(fn));
    return g_timeout_add_full(
        G_PRIORITY_DEFAULT,
        interval_ms,
        [](gpointer data) -> gboolean {
            return (*static_cast<F*>(data))() ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
        },
        heap_fn,
        [](gpointer data) { delete static_cast<F*>(data); }
    );
}

template <typename Fn>
gulong connect_clicked(GtkWidget* btn, Fn&& fn) {
    using F = std::decay_t<Fn>;
    auto* heap_fn = new F(std::forward<Fn>(fn));
    return g_signal_connect_data(
        btn,
        "clicked",
        G_CALLBACK(+[](GtkButton* b, gpointer data) {
            (*static_cast<F*>(data))(b);
        }),
        heap_fn,
        +[](gpointer data, GClosure*) { delete static_cast<F*>(data); },
        static_cast<GConnectFlags>(0)
    );
}

void add_css_class(GtkWidget* w, const char* cls);
void remove_css_class(GtkWidget* w, const char* cls);

fs::path pid_file_path();
fs::path cmd_file_path();
fs::path art_cache_dir();
fs::path lyrics_cache_dir();
fs::path pomo_state_file();
fs::path palette_json_file();
fs::path hypr_colors_file();
fs::path island_cfg_file();
fs::path settings_lua_file();

struct IslandConfig {
    bool autostart = true;
    bool hover_open = true;
    bool auto_hide_leave = true;
    bool auto_hide_on_app = true;
    std::string collapsed_style = "bar"; // "bar" | "mini"
    std::string monitor = "auto";        // "auto" or Hyprland output name (e.g. "eDP-1", "HDMI-A-1")
    int width = 500;
    int lyrics_height = 96;
    bool show_lyrics = true;
    std::string default_tab = "spotify";
    int margin_top = 6;
    int show_delay_ms = 1000;
    int hide_delay_ms = 2000;
};

struct ResolvedMonitor {
    std::string name;
    GdkMonitor* gdk_mon = nullptr;
    int x = 0;
    int y = 0;
    bool focused = false;
    int pad_top = 0;
    int pad_right = 0;
    int pad_bottom = 0;
    int pad_left = 0;
};

IslandConfig load_island_config();
void save_island_config(const IslandConfig& cfg);
std::vector<ResolvedMonitor> resolve_gdk_monitors();
std::string load_lang();

struct Palette {
    std::string bg           = "#262A33";
    std::string bg_alt       = "#2C313C";
    std::string bg_highlight = "#343A46";
    std::string bg_visual    = "#3E4656";
    std::string fg           = "#D4D8E0";
    std::string fg_dim       = "#858B98";
    std::string primary      = "#7392B2";
    std::string secondary    = "#56697E";
    std::string teal         = "#789FA9";
    std::string error        = "#B86E78";
};

Palette load_palette();

struct RGB { double r, g, b; };

RGB hex_to_rgb(std::string_view hex);
std::string hex_to_rgba_css(std::string_view hex, double alpha);

std::optional<pid_t> get_running_pid();
std::string format_mmss(double seconds);
std::string local_clock_hhmm();
std::string url_decode(std::string_view in);

} // namespace island
