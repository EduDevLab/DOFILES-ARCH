// ==============================================================================
// island.cpp - Native C++20 Dynamic Island for Hyprland (Wayland Layer-Shell)
//
// Architecture:
//   - Direct C++20 + GTK3 + GtkLayerShell + Cairo + libcurl + OpenSSL binary.
//   - 100% non-blocking GTK main loop: MPRIS, LocalSend v2, multi-provider lyrics,
//     album art, and Hyprland .socket2.sock IPC run in lightweight worker threads.
//   - Hover-to-expand with Cairo laser charge sweep + hide-delay drain rail.
//   - Strict 0px-radius terminal aesthetic with dynamic wallpaper & per-song colors.
//   - 4 tabs: Spotify (cover art + spectrum + synced lyrics), Pomodoro, LocalSend, Sys.
// ==============================================================================

#include "common.hpp"
#include "localsend_proto.hpp"

#include <atomic>
#include <cairo.h>
#include <chrono>
#include <cmath>
#include <csignal>
#include <curl/curl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#include <gdk/gdkkeysyms.h>
#include <glib-unix.h>
#include <gtk-layer-shell/gtk-layer-shell.h>
#include <gtk/gtk.h>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <pango/pango.h>
#include <poll.h>
#include <regex>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <utility>

namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

double mono_now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

double wall_now() {
    using namespace std::chrono;
    return duration<double>(system_clock::now().time_since_epoch()).count();
}

// ------------------------------------------------------------------------------
// RAII GLib / GTK C++20 Callback Helpers (zero memory leaks)
// ------------------------------------------------------------------------------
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

void add_css_class(GtkWidget* w, const char* cls) {
    if (w) gtk_style_context_add_class(gtk_widget_get_style_context(w), cls);
}

void remove_css_class(GtkWidget* w, const char* cls) {
    if (w) gtk_style_context_remove_class(gtk_widget_get_style_context(w), cls);
}

// ------------------------------------------------------------------------------
// Paths, Config, Language & Palette
// ------------------------------------------------------------------------------
fs::path pid_file_path()    { return hypr::xdg_cache_home() / "hypr_island.pid"; }
fs::path cmd_file_path()    { return hypr::xdg_cache_home() / "hypr_island.cmd"; }
fs::path art_cache_dir()    { return hypr::xdg_cache_home() / "island_art"; }
fs::path lyrics_cache_dir() { return hypr::xdg_cache_home() / "island_lyrics"; }
fs::path pomo_state_file()  { return hypr::xdg_cache_home() / "pomodoro_state.json"; }
fs::path palette_json_file(){ return hypr::xdg_cache_home() / "wal_palette.json"; }
fs::path hypr_colors_file() { return hypr::xdg_config_home() / "hypr" / "colors.lua"; }
fs::path island_cfg_file()  { return hypr::xdg_config_home() / "hypr" / "island.json"; }
fs::path settings_lua_file(){ return hypr::xdg_config_home() / "hypr" / "settings.lua"; }

struct IslandConfig {
    bool autostart = true;
    bool hover_open = true;
    bool auto_hide_leave = true;
    bool auto_hide_on_app = true;
    std::string collapsed_style = "bar"; // "bar" | "mini"
    int width = 500;
    int lyrics_height = 96;
    bool show_lyrics = true;
    std::string default_tab = "spotify";
    int margin_top = 6;
    int show_delay_ms = 1000;
    int hide_delay_ms = 2000;
};

IslandConfig load_island_config() {
    IslandConfig cfg;
    std::error_code ec;
    if (fs::is_regular_file(island_cfg_file(), ec)) {
        try {
            auto j = json::parse(hypr::read_file_fast(island_cfg_file()));
            if (j.is_object()) {
                cfg.autostart       = j.value("autostart", cfg.autostart);
                cfg.hover_open      = j.value("hover_open", cfg.hover_open);
                cfg.auto_hide_leave = j.value("auto_hide_leave", cfg.auto_hide_leave);
                cfg.auto_hide_on_app= j.value("auto_hide_on_app", cfg.auto_hide_on_app);
                cfg.collapsed_style = j.value("collapsed_style", cfg.collapsed_style);
                cfg.width           = j.value("width", cfg.width);
                cfg.lyrics_height   = j.value("lyrics_height", cfg.lyrics_height);
                cfg.show_lyrics     = j.value("show_lyrics", cfg.show_lyrics);
                cfg.default_tab     = j.value("default_tab", cfg.default_tab);
                cfg.margin_top      = j.value("margin_top", cfg.margin_top);
                cfg.show_delay_ms   = j.value("show_delay_ms", cfg.show_delay_ms);
                cfg.hide_delay_ms   = j.value("hide_delay_ms", cfg.hide_delay_ms);
            }
        } catch (...) {}
    }
    cfg.width         = std::clamp(cfg.width, 340, 680);
    cfg.lyrics_height = std::clamp(cfg.lyrics_height, 70, 280);
    cfg.margin_top    = std::clamp(cfg.margin_top, 0, 60);
    cfg.show_delay_ms = std::clamp(cfg.show_delay_ms, 0, 5000);
    cfg.hide_delay_ms = std::clamp(cfg.hide_delay_ms, 200, 6000);
    if (cfg.collapsed_style != "bar" && cfg.collapsed_style != "mini") cfg.collapsed_style = "bar";
    if (cfg.default_tab != "spotify" && cfg.default_tab != "pomodoro" &&
        cfg.default_tab != "localsend" && cfg.default_tab != "sys") {
        cfg.default_tab = "spotify";
    }
    return cfg;
}

std::string load_lang() {
    std::string txt = hypr::read_file_fast(settings_lua_file());
    if (!txt.empty()) {
        static const std::regex re(R"(\blang\s*=\s*\"(es|en)\")");
        std::smatch m;
        if (std::regex_search(txt, m, re)) return m[1].str();
    }
    return "es";
}

struct Palette {
    std::string bg           = "#060B08";
    std::string bg_alt       = "#0D1711";
    std::string bg_highlight = "#14261B";
    std::string bg_visual    = "#13472A";
    std::string fg           = "#E2F4E9";
    std::string fg_dim       = "#839E8E";
    std::string primary      = "#19FF76";
    std::string secondary    = "#139960";
    std::string teal         = "#29F9D1";
    std::string error        = "#FF5555";
};

Palette load_palette() {
    Palette p;
    std::error_code ec;
    if (fs::is_regular_file(palette_json_file(), ec)) {
        try {
            auto j = json::parse(hypr::read_file_fast(palette_json_file()));
            if (j.is_object()) {
                p.bg           = j.value("bg", p.bg);
                p.bg_alt       = j.value("bg_alt", p.bg_alt);
                p.bg_highlight = j.value("bg_highlight", p.bg_highlight);
                p.bg_visual    = j.value("bg_visual", p.bg_visual);
                p.fg           = j.value("fg", p.fg);
                p.fg_dim       = j.value("fg_dim", p.fg_dim);
                p.primary      = j.value("primary", p.primary);
                p.secondary    = j.value("secondary", p.secondary);
                p.teal         = j.value("teal", p.teal);
                p.error        = j.value("error", p.error);
            }
        } catch (...) {}
    }
    std::string htxt = hypr::read_file_fast(hypr_colors_file());
    if (!htxt.empty()) {
        static const std::regex re_p(R"(primary\s*=\s*\"([0-9A-Fa-f]{6})\")");
        static const std::regex re_s(R"(secondary\s*=\s*\"([0-9A-Fa-f]{6})\")");
        std::smatch m;
        if (std::regex_search(htxt, m, re_p)) p.primary = "#" + m[1].str();
        if (std::regex_search(htxt, m, re_s)) p.secondary = "#" + m[1].str();
    }
    return p;
}

struct RGB { double r, g, b; };

RGB hex_to_rgb(std::string_view hex) {
    if (!hex.empty() && hex[0] == '#') hex.remove_prefix(1);
    if (hex.size() < 6) return {0.098, 1.0, 0.463};
    auto parse_byte = [](std::string_view s) -> int {
        int v = 0;
        for (char c : s) {
            v <<= 4;
            if (c >= '0' && c <= '9') v += c - '0';
            else if (c >= 'a' && c <= 'f') v += 10 + (c - 'a');
            else if (c >= 'A' && c <= 'F') v += 10 + (c - 'A');
        }
        return v;
    };
    return {
        parse_byte(hex.substr(0, 2)) / 255.0,
        parse_byte(hex.substr(2, 2)) / 255.0,
        parse_byte(hex.substr(4, 2)) / 255.0,
    };
}

std::string hex_to_rgba_css(std::string_view hex, double alpha) {
    RGB c = hex_to_rgb(hex);
    char buf[96];
    std::snprintf(buf, sizeof(buf), "rgba(%d, %d, %d, %.2f)",
                  static_cast<int>(std::round(c.r * 255.0)),
                  static_cast<int>(std::round(c.g * 255.0)),
                  static_cast<int>(std::round(c.b * 255.0)),
                  alpha);
    return buf;
}

std::optional<pid_t> get_running_pid() {
    std::error_code ec;
    fs::path pf = pid_file_path();
    if (!fs::is_regular_file(pf, ec)) return std::nullopt;
    std::string raw = hypr::trim(hypr::read_file_fast(pf));
    if (raw.empty()) return std::nullopt;
    pid_t pid = 0;
    try {
        pid = static_cast<pid_t>(std::stoi(raw));
    } catch (...) {
        fs::remove(pf, ec);
        return std::nullopt;
    }
    if (pid <= 1 || pid == ::getpid()) return std::nullopt;
    if (::kill(pid, 0) == 0) {
        std::ifstream ifs("/proc/" + std::to_string(pid) + "/cmdline", std::ios::binary);
        std::string cmdline((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        if (cmdline.find("island") != std::string::npos) {
            return pid;
        }
    }
    fs::remove(pf, ec);
    return std::nullopt;
}

std::string format_mmss(double seconds) {
    int s = std::max(0, static_cast<int>(seconds));
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", s / 60, s % 60);
    return buf;
}

std::string url_decode(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size() &&
            std::isxdigit(static_cast<unsigned char>(in[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
            int hi = std::isdigit(in[i + 1]) ? in[i + 1] - '0' : std::tolower(in[i + 1]) - 'a' + 10;
            int lo = std::isdigit(in[i + 2]) ? in[i + 2] - '0' : std::tolower(in[i + 2]) - 'a' + 10;
            out.push_back(static_cast<char>((hi << 4) | lo));
            i += 2;
        } else if (in[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

// ------------------------------------------------------------------------------
// Zero-Subprocess System Telemetry & Process Checks
// ------------------------------------------------------------------------------
struct SysTelemetry {
    int cpu_pct = 0;
    int mem_pct = 0;
    std::string mem_str = "0.0/0G";
    int bat_pct = -1;
    bool bat_charging = false;
};

SysTelemetry read_sys_telemetry_fast() {
    static uint64_t prev_idle = 0;
    static uint64_t prev_total = 0;
    static int cached_cpu = 0;

    SysTelemetry tel;
    tel.cpu_pct = cached_cpu;

    {
        std::ifstream ifs("/proc/stat");
        std::string cpu_lbl;
        if (ifs >> cpu_lbl && cpu_lbl == "cpu") {
            uint64_t v[8]{};
            uint64_t sum = 0;
            for (int i = 0; i < 8 && (ifs >> v[i]); ++i) sum += v[i];
            uint64_t idle = v[3] + v[4];
            if (prev_total > 0 && sum > prev_total) {
                double d_tot = static_cast<double>(sum - prev_total);
                double d_idl = static_cast<double>(idle - prev_idle);
                cached_cpu = std::clamp(static_cast<int>(std::round(100.0 * (1.0 - d_idl / d_tot))), 0, 100);
            }
            prev_idle = idle;
            prev_total = sum;
            tel.cpu_pct = cached_cpu;
        }
    }

    {
        std::ifstream ifs("/proc/meminfo");
        std::string key, unit;
        uint64_t val = 0, total_kb = 0, avail_kb = 0;
        int lines = 0;
        while (lines++ < 10 && (ifs >> key >> val)) {
            std::getline(ifs, unit);
            if (key == "MemTotal:") total_kb = val;
            else if (key == "MemAvailable:") avail_kb = val;
        }
        if (total_kb > 0) {
            uint64_t used_kb = total_kb > avail_kb ? (total_kb - avail_kb) : 0;
            double total_gb = static_cast<double>(total_kb) / (1024.0 * 1024.0);
            double used_gb  = static_cast<double>(used_kb) / (1024.0 * 1024.0);
            tel.mem_pct = std::clamp(static_cast<int>(std::round(100.0 * static_cast<double>(used_kb) / static_cast<double>(total_kb))), 0, 100);
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.1f/%.0fG", used_gb, total_gb);
            tel.mem_str = buf;
        }
    }

    std::error_code ec;
    fs::path ps_dir("/sys/class/power_supply");
    if (fs::is_directory(ps_dir, ec)) {
        for (const auto& entry : fs::directory_iterator(ps_dir, ec)) {
            std::string name = entry.path().filename().string();
            if (name.rfind("BAT", 0) == 0 && fs::is_regular_file(entry.path() / "capacity", ec)) {
                try {
                    tel.bat_pct = std::stoi(hypr::trim(hypr::read_file_fast(entry.path() / "capacity")));
                } catch (...) { tel.bat_pct = -1; }
                std::string st = hypr::trim(hypr::read_file_fast(entry.path() / "status"));
                std::transform(st.begin(), st.end(), st.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                tel.bat_charging = (st == "charging" || st == "full");
                break;
            }
        }
    }
    return tel;
}

bool localsend_is_running() {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/proc", ec)) {
        std::string fn = entry.path().filename().string();
        if (fn.empty() || !std::isdigit(static_cast<unsigned char>(fn[0]))) continue;
        std::ifstream ifs(entry.path() / "comm");
        std::string comm;
        if (std::getline(ifs, comm) && comm.find("localsend") != std::string::npos) {
            return true;
        }
    }
    return false;
}

void launch_localsend(const std::vector<std::string>& files = {}) {
    std::string bin = hypr::which_bin("localsend");
    if (bin.empty()) bin = hypr::which_bin("localsend_app");
    if (bin.empty()) return;
    if (files.empty() && localsend_is_running()) {
        hypr::spawn_detached({"hyprctl", "dispatch", "focuswindow", "class:org.localsend.localsend_app"});
        return;
    }
    std::vector<std::string> args{bin};
    args.insert(args.end(), files.begin(), files.end());
    hypr::spawn_detached(args);
}

struct HwState {
    int vol = 0;
    bool muted = false;
    int bright = -1;
};

HwState get_audio_brightness_state() {
    HwState hw;
    if (hypr::has_bin("wpctl")) {
        auto res = hypr::run_cmd({"wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"});
        if (res.code == 0 && !res.out.empty()) {
            std::string up = res.out;
            std::transform(up.begin(), up.end(), up.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            if (up.find("MUTED") != std::string::npos) hw.muted = true;
            static const std::regex re_num(R"(([0-9]+(?:\.[0-9]+)?))");
            std::smatch m;
            if (std::regex_search(res.out, m, re_num)) {
                hw.vol = std::clamp(static_cast<int>(std::round(std::stod(m[1].str()) * 100.0)), 0, 150);
            }
        }
    }
    if (hypr::has_bin("brightnessctl")) {
        auto res = hypr::run_cmd({"brightnessctl", "-m"});
        if (res.code == 0 && !res.out.empty()) {
            std::string line = hypr::trim(res.out);
            std::vector<std::string> parts;
            std::stringstream ss(line);
            std::string tok;
            while (std::getline(ss, tok, ',')) parts.push_back(tok);
            if (parts.size() >= 4 && !parts[3].empty() && parts[3].back() == '%') {
                try {
                    parts[3].pop_back();
                    hw.bright = std::clamp(std::stoi(parts[3]), 1, 100);
                } catch (...) {}
            }
        }
    }
    return hw;
}

using ClipItem = std::pair<std::string, std::string>;

std::vector<ClipItem> get_cliphist_recent(size_t limit = 3) {
    std::vector<ClipItem> items;
    if (!hypr::has_bin("cliphist")) return items;
    auto res = hypr::run_cmd({"cliphist", "list"});
    if (res.code != 0 || res.out.empty()) return items;
    for (const auto& raw : hypr::split_lines(res.out)) {
        auto tab = raw.find('\t');
        if (tab == std::string::npos) continue;
        std::string cid = hypr::trim(std::string_view(raw).substr(0, tab));
        std::string preview = hypr::trim(std::string_view(raw).substr(tab + 1));
        if (preview.empty() || preview.rfind("[[ binary data", 0) == 0) continue;
        if (preview.size() > 96) preview.resize(96);
        items.emplace_back(std::move(cid), std::move(preview));
        if (items.size() >= limit) break;
    }
    return items;
}

// ------------------------------------------------------------------------------
// MPRIS / Playerctl & Pomodoro Helpers
// ------------------------------------------------------------------------------
struct MediaState {
    bool active = false;
    std::string player;
    std::string player_raw;
    std::string status = "Stopped";
    std::string title = "Sin reproducción";
    std::string artist = "Abre Spotify para ver carátula y letras";
    std::string album;
    std::string art_url;
    double position = 0.0;
    double length = 0.0;
    double polled_at = 0.0;
};

hypr::CmdResult playerctl_cmd(const std::vector<std::string>& args, const std::string& player = "") {
    if (!hypr::has_bin("playerctl")) return {-1, ""};
    std::vector<std::string> cmd{"playerctl"};
    if (!player.empty()) {
        cmd.push_back("-p");
        cmd.push_back(player);
    }
    cmd.insert(cmd.end(), args.begin(), args.end());
    auto res = hypr::run_cmd(cmd);
    res.out = hypr::trim(res.out);
    return res;
}

std::string pick_active_player() {
    auto res = playerctl_cmd({"-l"});
    if (res.code != 0 || res.out.empty()) return {};
    std::vector<std::string> players;
    for (const auto& line : hypr::split_lines(res.out)) {
        std::string p = hypr::trim(line);
        if (!p.empty()) players.push_back(p);
    }
    if (players.empty()) return {};
    for (const auto& p : players) {
        std::string low = p;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (low.find("spotify") != std::string::npos) return p;
    }
    for (const auto& p : players) {
        auto st = playerctl_cmd({"status"}, p);
        if (st.out == "Playing") return p;
    }
    return players.front();
}

MediaState get_media_state() {
    MediaState st;
    st.polled_at = mono_now();
    std::string player = pick_active_player();
    if (player.empty()) return st;

    auto meta = playerctl_cmd(
        {"metadata", "--format", "{{status}}\t{{title}}\t{{artist}}\t{{album}}\t{{mpris:artUrl}}\t{{mpris:length}}"},
        player
    );
    if (meta.code != 0 || meta.out.empty()) return st;

    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= meta.out.size()) {
        size_t tab = meta.out.find('\t', start);
        if (tab == std::string::npos) {
            parts.push_back(meta.out.substr(start));
            break;
        }
        parts.push_back(meta.out.substr(start, tab - start));
        start = tab + 1;
    }
    while (parts.size() < 6) parts.emplace_back();

    auto pos_res = playerctl_cmd({"position"}, player);
    double pos = 0.0;
    double len = 0.0;
    try { if (!pos_res.out.empty()) pos = std::stod(pos_res.out); } catch (...) {}
    try { if (!parts[5].empty()) len = std::stod(parts[5]) / 1000000.0; } catch (...) {}

    std::string short_p = player.substr(0, player.find('.'));
    if (!short_p.empty()) short_p[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(short_p[0])));

    st.active     = true;
    st.player     = short_p;
    st.player_raw = player;
    st.status     = parts[0].empty() ? "Stopped" : parts[0];
    st.title      = parts[1].empty() ? "Sin título" : parts[1];
    st.artist     = parts[2].empty() ? "Artista desconocido" : parts[2];
    st.album      = parts[3];
    st.art_url    = parts[4];
    st.position   = pos;
    st.length     = len;
    st.polled_at  = mono_now();
    return st;
}

struct PomoState {
    std::string status = "idle";
    std::string phase = "work";
    int sessions = 0;
    int work_min = 25;
    int short_min = 5;
    int long_min = 15;
    double remaining = 1500.0;
    double end_time = 0.0;
};

void run_pomodoro_cmd(const std::vector<std::string>& args) {
    fs::path bin = hypr::self_dir() / "pomodoro";
    std::error_code ec;
    if (!fs::is_regular_file(bin, ec)) {
        bin = hypr::xdg_config_home() / "hypr" / "scripts" / "pomodoro";
    }
    if (::access(bin.c_str(), X_OK) == 0) {
        std::vector<std::string> cmd{bin.string()};
        cmd.insert(cmd.end(), args.begin(), args.end());
        hypr::spawn_detached(cmd);
    }
}

PomoState read_pomodoro_fast() {
    static double last_trigger = 0.0;
    PomoState p;
    std::error_code ec;
    if (!fs::is_regular_file(pomo_state_file(), ec)) return p;
    try {
        auto j = json::parse(hypr::read_file_fast(pomo_state_file()));
        if (j.is_object()) {
            p.status    = j.value("status", p.status);
            p.phase     = j.value("phase", p.phase);
            p.sessions  = j.value("sessions", p.sessions);
            p.work_min  = j.value("work_min", p.work_min);
            p.short_min = j.value("short_min", p.short_min);
            p.long_min  = j.value("long_min", p.long_min);
            p.remaining = j.value("remaining", p.remaining);
            p.end_time  = j.value("end_time", p.end_time);
        }
        double now = wall_now();
        if (p.status == "running" && p.end_time > 0.0 && now >= p.end_time) {
            if (now - last_trigger > 2.0) {
                last_trigger = now;
                run_pomodoro_cmd({"status"});
            }
        }
    } catch (...) {}
    return p;
}

// ------------------------------------------------------------------------------
// Multi-Provider Verified-HTTPS Lyrics & Cover Art Palette Extraction
// ------------------------------------------------------------------------------
struct LyricsData {
    std::vector<std::pair<double, std::string>> synced;
    std::string plain;
    bool instrumental = false;
    std::string source;
    std::string error;
};

bool is_lrc_credit_line(std::string_view line) {
    static const std::array<std::string_view, 19> prefixes = {
        "作词", "作曲", "编曲", "制作人", "混音", "母带", "录音",
        "吉他", "贝斯", "鼓", "键盘", "和声", "词", "曲",
        "监制", "统筹", "出品", "OP", "SP"
    };
    std::string s = hypr::trim(line);
    for (auto pref : prefixes) {
        if (s.size() > pref.size()) {
            bool match = true;
            for (size_t i = 0; i < pref.size(); ++i) {
                if (std::tolower(static_cast<unsigned char>(s[i])) != std::tolower(static_cast<unsigned char>(pref[i]))) {
                    match = false;
                    break;
                }
            }
            if (match) {
                std::string rest = hypr::trim(std::string_view(s).substr(pref.size()));
                if (rest.rfind(":", 0) == 0 || rest.rfind("：", 0) == 0) return true;
            }
        }
    }
    return false;
}

std::vector<std::pair<double, std::string>> parse_lrc(const std::string& lrc_text, bool strip_credits = false) {
    std::vector<std::pair<double, std::string>> out;
    static const std::regex ts_re(R"(\[(\d+):(\d+(?:\.\d+)?)\])");
    for (const auto& raw : hypr::split_lines(lrc_text)) {
        std::vector<double> times;
        for (std::sregex_iterator it(raw.begin(), raw.end(), ts_re), end; it != end; ++it) {
            try {
                double t = std::stoi((*it)[1].str()) * 60.0 + std::stod((*it)[2].str());
                times.push_back(t);
            } catch (...) {}
        }
        if (times.empty()) continue;
        std::string lyric = hypr::trim(std::regex_replace(raw, ts_re, ""));
        if (lyric.empty()) continue;
        if (strip_credits && is_lrc_credit_line(lyric)) continue;
        for (double t : times) {
            out.emplace_back(t, lyric);
        }
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

std::string clean_track_name(const std::string& title) {
    static const std::regex re1(R"(\s*[\(\[].*?(remaster|feat|ft\.|version|edit|live|deluxe|bonus).*?[\)\]])", std::regex::icase);
    static const std::regex re2(R"(\s*-\s*(remaster|live|radio edit|single version).*$)", std::regex::icase);
    std::string s = std::regex_replace(title, re1, "");
    s = hypr::trim(std::regex_replace(s, re2, ""));
    return s.empty() ? title : s;
}

struct HttpResp {
    CURLcode code = CURLE_OK;
    long status = 0;
    std::string body;

    bool is_ssl_err() const {
        return code == CURLE_SSL_CONNECT_ERROR
            || code == CURLE_PEER_FAILED_VERIFICATION
            || code == CURLE_SSL_CERTPROBLEM
            || code == CURLE_SSL_CACERT_BADFILE;
    }
};

// Strictly verified HTTPS GET (CURLOPT_SSL_VERIFYPEER = 1L, VERIFYHOST = 2L)
HttpResp https_get_verified(const std::string& url, long timeout_ms = 4500, const std::vector<std::string>& extra_headers = {}) {
    HttpResp out;
    CURL* curl = curl_easy_init();
    if (!curl) {
        out.code = CURLE_FAILED_INIT;
        return out;
    }
    curl_slist* hdrs = nullptr;
    hdrs = curl_slist_append(hdrs, "User-Agent: HyprlandDynamicIsland/2.0 (https://github.com/EduDevLab/DOFILES-ARCH)");
    for (const auto& h : extra_headers) hdrs = curl_slist_append(hdrs, h.c_str());

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, localsend::curl_write_str_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out.body);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, std::min<long>(timeout_ms, 3000L));
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout_ms);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);

    out.code = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &out.status);
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);
    return out;
}

LyricsData fetch_lyrics_netease(const std::string& artist, const std::string& title, double duration, bool& had_ssl, bool& had_net) {
    LyricsData res;
    res.source = "netease";
    std::string primary_artist = hypr::trim(artist.substr(0, artist.find(',')));
    std::string clean_t = clean_track_name(title);
    std::string query = hypr::trim(primary_artist + " " + clean_t);
    if (query.empty()) query = title;

    std::vector<std::string> hdrs = {"Referer: https://music.163.com/"};
    auto sresp = https_get_verified(
        "https://music.163.com/api/search/get?type=1&limit=8&s=" + localsend::url_encode(query),
        6500, hdrs
    );
    if (sresp.code != CURLE_OK) {
        if (sresp.is_ssl_err()) had_ssl = true; else had_net = true;
        return res;
    }
    if (sresp.status != 200 || sresp.body.empty()) return res;

    try {
        auto sdata = json::parse(sresp.body);
        if (!sdata.contains("result") || !sdata["result"].is_object()) return res;
        auto songs = sdata["result"].value("songs", json::array());
        if (!songs.is_array() || songs.empty()) return res;

        auto to_low = [](std::string s) {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        };
        std::string t_low = to_low(clean_t);
        std::string a_low = to_low(primary_artist);

        struct Cand {
            int64_t id = 0;
            int neg_pts = 0;
            double dur_diff = 0.0;
        };
        std::vector<Cand> cands;
        for (const auto& song : songs) {
            if (!song.is_object() || !song.contains("id")) continue;
            int64_t sid = song["id"].is_number_integer() ? song["id"].get<int64_t>() : 0;
            if (sid <= 0) continue;
            std::string sname = to_low(song.value("name", ""));
            std::string sartists;
            if (song.contains("artists") && song["artists"].is_array()) {
                for (const auto& a : song["artists"]) {
                    if (a.is_object()) sartists += to_low(a.value("name", "")) + " ";
                }
            }
            int pts = 0;
            if (!t_low.empty() && (sname.find(t_low) != std::string::npos || t_low.find(sname) != std::string::npos)) pts += 2;
            if (!a_low.empty() && sartists.find(a_low) != std::string::npos) pts += 2;
            double sdur = song.value("duration", 0.0) / 1000.0;
            double ddiff = (duration > 1.0 && sdur > 1.0) ? std::abs(sdur - duration) : 0.0;
            cands.push_back({sid, -pts, ddiff});
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& x, const Cand& y) {
            if (x.neg_pts != y.neg_pts) return x.neg_pts < y.neg_pts;
            return x.dur_diff < y.dur_diff;
        });

        size_t limit = std::min<size_t>(3, cands.size());
        for (size_t i = 0; i < limit; ++i) {
            auto lresp = https_get_verified(
                "https://music.163.com/api/song/lyric?id=" + std::to_string(cands[i].id) + "&lv=1&kv=1&tv=-1",
                6500, hdrs
            );
            if (lresp.code != CURLE_OK || lresp.status != 200) continue;
            auto ldata = json::parse(lresp.body);
            if (ldata.value("nolyric", false)) {
                res.instrumental = true;
                return res;
            }
            std::string lrc_txt;
            if (ldata.contains("lrc") && ldata["lrc"].is_object()) {
                lrc_txt = hypr::trim(ldata["lrc"].value("lyric", ""));
            }
            if (lrc_txt.empty()) continue;
            if (lrc_txt.find("纯音乐") != std::string::npos && lrc_txt.size() < 100) {
                res.instrumental = true;
                return res;
            }
            auto parsed = parse_lrc(lrc_txt, true);
            if (!parsed.empty()) {
                res.synced = std::move(parsed);
                return res;
            }
            static const std::regex ts_re(R"(\[\d+:\d+(?:\.\d+)?\])");
            std::string plain = hypr::trim(std::regex_replace(lrc_txt, ts_re, ""));
            if (!plain.empty()) {
                res.plain = std::move(plain);
                return res;
            }
        }
    } catch (...) {}
    return res;
}

LyricsData fetch_lyrics(const std::string& artist, const std::string& title, const std::string& album, double duration, bool force = false) {
    std::error_code ec;
    fs::create_directories(lyrics_cache_dir(), ec);

    std::string key_in = artist + "|" + title;
    std::transform(key_in.begin(), key_in.end(), key_in.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    fs::path cache_file = lyrics_cache_dir() / (localsend::sha1_hex(key_in) + ".json");

    if (!force && fs::is_regular_file(cache_file, ec)) {
        try {
            auto j = json::parse(hypr::read_file_fast(cache_file));
            if (j.is_object()) {
                LyricsData cached;
                cached.instrumental = j.value("instrumental", false);
                cached.plain        = j.value("plain", "");
                cached.source       = j.value("source", "");
                if (j.contains("synced") && j["synced"].is_array()) {
                    for (const auto& item : j["synced"]) {
                        if (item.is_array() && item.size() >= 2 && item[0].is_number() && item[1].is_string()) {
                            cached.synced.emplace_back(item[0].get<double>(), item[1].get<std::string>());
                        }
                    }
                }
                if (!cached.synced.empty() || !cached.plain.empty() || cached.instrumental) {
                    return cached;
                }
            }
        } catch (...) {}
    }

    LyricsData res;
    bool had_ssl_err = false;
    bool had_net_err = false;
    bool lrclib_blocked = false;

    auto apply_lrclib_obj = [&](const json& obj) {
        if (!obj.is_object()) return;
        if (obj.value("instrumental", false)) {
            res.instrumental = true;
            res.source = "lrclib";
        } else if (obj.contains("syncedLyrics") && obj["syncedLyrics"].is_string() && !obj["syncedLyrics"].get<std::string>().empty()) {
            res.synced = parse_lrc(obj["syncedLyrics"].get<std::string>());
            res.source = "lrclib";
        } else if (obj.contains("plainLyrics") && obj["plainLyrics"].is_string() && !obj["plainLyrics"].get<std::string>().empty()) {
            res.plain = obj["plainLyrics"].get<std::string>();
            res.source = "lrclib";
        }
    };

    // 1. LRCLIB exact lookup
    {
        std::string url = "https://lrclib.net/api/get?artist_name=" + localsend::url_encode(artist)
                        + "&track_name=" + localsend::url_encode(title);
        if (!album.empty()) url += "&album_name=" + localsend::url_encode(album);
        if (duration > 1.0) url += "&duration=" + std::to_string(static_cast<int>(std::round(duration)));
        auto r = https_get_verified(url, 4500);
        if (r.code != CURLE_OK) {
            if (r.is_ssl_err()) { had_ssl_err = true; lrclib_blocked = true; }
            else had_net_err = true;
        } else if (r.status == 200 && !r.body.empty()) {
            try { apply_lrclib_obj(json::parse(r.body)); } catch (...) {}
        }
    }

    // 2. LRCLIB search fallback (skipped immediately if firewall blocks LRCLIB TLS)
    if (!lrclib_blocked && res.synced.empty() && res.plain.empty() && !res.instrumental) {
        std::string primary_artist = hypr::trim(artist.substr(0, artist.find(',')));
        std::string q = primary_artist + " " + clean_track_name(title);
        auto r = https_get_verified("https://lrclib.net/api/search?q=" + localsend::url_encode(q), 4500);
        if (r.code != CURLE_OK) {
            if (r.is_ssl_err()) had_ssl_err = true; else had_net_err = true;
        } else if (r.status == 200 && !r.body.empty()) {
            try {
                auto items = json::parse(r.body);
                if (items.is_array() && !items.empty()) {
                    const json* best = nullptr;
                    double best_diff = 1e9;
                    for (const auto& it : items) {
                        if (it.is_object() && it.contains("syncedLyrics") && it["syncedLyrics"].is_string() && !it["syncedLyrics"].get<std::string>().empty()) {
                            double d = (duration > 1.0) ? std::abs(it.value("duration", 0.0) - duration) : 0.0;
                            if (!best || d < best_diff) { best = &it; best_diff = d; }
                        }
                    }
                    apply_lrclib_obj(best ? *best : items[0]);
                }
            } catch (...) {}
        }
    }

    // 3. NetEase Cloud Music fallback (verified HTTPS synced LRC)
    if (res.synced.empty() && res.plain.empty() && !res.instrumental) {
        auto ne = fetch_lyrics_netease(artist, title, duration, had_ssl_err, had_net_err);
        if (!ne.synced.empty() || !ne.plain.empty() || ne.instrumental) {
            res = std::move(ne);
        }
    }

    // 4. Lyrics.ovh plain lyrics fallback
    if (res.synced.empty() && res.plain.empty() && !res.instrumental) {
        std::string primary_artist = hypr::trim(artist.substr(0, artist.find(',')));
        std::string url = "https://api.lyrics.ovh/v1/" + localsend::url_encode(primary_artist)
                        + "/" + localsend::url_encode(clean_track_name(title));
        auto r = https_get_verified(url, 4000);
        if (r.code != CURLE_OK) {
            if (r.is_ssl_err()) had_ssl_err = true; else had_net_err = true;
        } else if (r.status == 200 && !r.body.empty()) {
            try {
                auto j = json::parse(r.body);
                std::string lyr = hypr::trim(j.value("lyrics", ""));
                if (!lyr.empty()) {
                    res.plain = std::move(lyr);
                    res.source = "lyrics.ovh";
                }
            } catch (...) {}
        }
    }

    if (!res.synced.empty() || !res.plain.empty() || res.instrumental) {
        json j_sync = json::array();
        for (const auto& [ts, txt] : res.synced) j_sync.push_back(json::array({ts, txt}));
        json out_j = {
            {"synced", std::move(j_sync)},
            {"plain", res.plain},
            {"instrumental", res.instrumental},
            {"source", res.source},
            {"error", ""},
        };
        hypr::write_file_atomic(cache_file, out_j.dump());
    } else if (had_ssl_err) {
        res.error = "ssl";
    } else if (had_net_err) {
        res.error = "network";
    }
    return res;
}

std::string fetch_art_file(const std::string& art_url) {
    if (art_url.empty()) return {};
    if (art_url.rfind("file://", 0) == 0) {
        std::string local = url_decode(std::string_view(art_url).substr(7));
        std::error_code ec;
        return fs::is_regular_file(local, ec) ? local : "";
    }
    if (art_url.rfind("http://", 0) != 0 && art_url.rfind("https://", 0) != 0) return {};

    std::error_code ec;
    fs::create_directories(art_cache_dir(), ec);
    fs::path target = art_cache_dir() / (localsend::sha1_hex(art_url) + ".img");
    if (fs::is_regular_file(target, ec) && fs::file_size(target, ec) > 0) {
        return target.string();
    }
    auto resp = https_get_verified(art_url, 4500);
    if (resp.code == CURLE_OK && resp.status == 200 && !resp.body.empty()) {
        if (hypr::write_file_atomic(target, resp.body)) {
            return target.string();
        }
    }
    return {};
}

void rgb_to_hsv(double r, double g, double b, double& h, double& s, double& v) {
    double mx = std::max({r, g, b});
    double mn = std::min({r, g, b});
    v = mx;
    double d = mx - mn;
    s = (mx <= 0.0) ? 0.0 : (d / mx);
    if (d <= 1e-6) {
        h = 0.0;
        return;
    }
    if (mx == r)      h = std::fmod((g - b) / d + 6.0, 6.0) / 6.0;
    else if (mx == g) h = ((b - r) / d + 2.0) / 6.0;
    else              h = ((r - g) / d + 4.0) / 6.0;
}

std::string hsv_to_hex(double h, double s, double v) {
    h = h - std::floor(h);
    s = std::clamp(s, 0.0, 1.0);
    v = std::clamp(v, 0.0, 1.0);
    double c = v * s;
    double x = c * (1.0 - std::abs(std::fmod(h * 6.0, 2.0) - 1.0));
    double m = v - c;
    double r = 0, g = 0, b = 0;
    int sector = static_cast<int>(h * 6.0) % 6;
    switch (sector) {
        case 0: r = c; g = x; b = 0; break;
        case 1: r = x; g = c; b = 0; break;
        case 2: r = 0; g = c; b = x; break;
        case 3: r = 0; g = x; b = c; break;
        case 4: r = x; g = 0; b = c; break;
        default:r = c; g = 0; b = x; break;
    }
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X",
                  static_cast<int>(std::round((r + m) * 255.0)),
                  static_cast<int>(std::round((g + m) * 255.0)),
                  static_cast<int>(std::round((b + m) * 255.0)));
    return buf;
}

std::optional<Palette> extract_art_palette(GdkPixbuf* pix, const Palette& base) {
    if (!pix) return std::nullopt;
    GdkPixbuf* small = gdk_pixbuf_scale_simple(pix, 24, 24, GDK_INTERP_NEAREST);
    if (!small) return std::nullopt;

    const guchar* pixels = gdk_pixbuf_get_pixels(small);
    int n_ch = gdk_pixbuf_get_n_channels(small);
    int stride = gdk_pixbuf_get_rowstride(small);
    int w = gdk_pixbuf_get_width(small);
    int h = gdk_pixbuf_get_height(small);

    struct Bucket { double weight = 0, h_sin = 0, h_cos = 0, s_sum = 0; };
    std::array<Bucket, 12> buckets{};

    for (int y = 0; y < h; ++y) {
        const guchar* row = pixels + y * stride;
        for (int x = 0; x < w; ++x) {
            const guchar* px = row + x * n_ch;
            double hue = 0, sat = 0, val = 0;
            rgb_to_hsv(px[0] / 255.0, px[1] / 255.0, px[2] / 255.0, hue, sat, val);
            if (val < 0.18 || sat < 0.20) continue;
            double wt = std::pow(sat, 3.0) * std::pow(val, 1.3);
            int idx = static_cast<int>(hue * 12.0) % 12;
            double rad = hue * 2.0 * M_PI;
            buckets[idx].weight += wt;
            buckets[idx].h_sin  += std::sin(rad) * wt;
            buckets[idx].h_cos  += std::cos(rad) * wt;
            buckets[idx].s_sum  += sat * wt;
        }
    }
    g_object_unref(small);

    const auto* best = &buckets[0];
    for (const auto& b : buckets) {
        if (b.weight > best->weight) best = &b;
    }

    Palette sp = base;
    if (best->weight <= 0.01) {
        sp.primary      = "#E2E8F0";
        sp.secondary    = "#94A3B8";
        sp.bg           = "#0B0D10";
        sp.bg_alt       = "#13171C";
        sp.bg_highlight = "#222933";
        return sp;
    }

    double avg_hue = std::atan2(best->h_sin, best->h_cos) / (2.0 * M_PI);
    if (avg_hue < 0.0) avg_hue += 1.0;
    double avg_sat = best->s_sum / best->weight;
    double vivid_s = std::clamp(avg_sat * 1.15, 0.75, 0.96);

    sp.primary      = hsv_to_hex(avg_hue, vivid_s, 1.0);
    sp.secondary    = hsv_to_hex(avg_hue, vivid_s * 0.90, 0.64);
    sp.bg           = hsv_to_hex(avg_hue, 0.55 * vivid_s, 0.06);
    sp.bg_alt       = hsv_to_hex(avg_hue, 0.55 * vivid_s, 0.11);
    sp.bg_highlight = hsv_to_hex(avg_hue, 0.58 * vivid_s, 0.20);
    return sp;
}

// ------------------------------------------------------------------------------
// IslandApp - Full GTK3 + LayerShell + Cairo Dynamic Island Controller
// ------------------------------------------------------------------------------
class IslandApp {
public:
    IslandApp(bool start_expanded, std::string tab_override)
        : cfg_(load_island_config()),
          lang_(load_lang()),
          palette_(load_palette()),
          expanded_(start_expanded),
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
        g_signal_connect(win_, "motion-notify-event", G_CALLBACK(+[](GtkWidget*, GdkEventMotion*, gpointer d) -> gboolean {
            return static_cast<IslandApp*>(d)->on_motion();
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
        gtk_stack_set_visible_child_name(GTK_STACK(mode_stack_), start_expanded ? "expanded" : "collapsed");
        gtk_layer_set_keyboard_mode(
            GTK_WINDOW(win_),
            start_expanded ? GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE
        );
        gtk_widget_show(win_);
        apply_language();
        schedule_tab_indicator_sync();

        if (start_expanded && init_tab == "localsend") {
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

    ~IslandApp() {
        g_clear_object(&art_prev_pix_);
        g_clear_object(&art_curr_pix_);
        g_clear_object(&css_provider_);
    }

    bool handle_toggle_signal() {
        std::string req_tab;
        std::error_code ec;
        if (fs::is_regular_file(cmd_file_path(), ec)) {
            std::string raw = hypr::trim(hypr::read_file_fast(cmd_file_path()));
            fs::remove(cmd_file_path(), ec);
            if (raw == "spotify" || raw == "pomodoro" || raw == "localsend" || raw == "sys") {
                req_tab = raw;
            }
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

    bool handle_reload_signal() {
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
        schedule_tab_indicator_sync();
        resize_window();
        return true;
    }

    void quit() {
        if (quitting_.exchange(true)) return;
        stop_flag_.store(true, std::memory_order_relaxed);
        stop_caffeine();
        if (ui_tick_id_) { g_source_remove(ui_tick_id_); ui_tick_id_ = 0; }
        cancel_show_timer();
        cancel_hide_timer();
        if (resize_follow_id_) { g_source_remove(resize_follow_id_); resize_follow_id_ = 0; }
        if (tab_anim_id_) { g_source_remove(tab_anim_id_); tab_anim_id_ = 0; }
        if (eq_anim_id_) { g_source_remove(eq_anim_id_); eq_anim_id_ = 0; }
        if (art_fade_id_) { g_source_remove(art_fade_id_); art_fade_id_ = 0; }
        if (scroll_anim_id_) { g_source_remove(scroll_anim_id_); scroll_anim_id_ = 0; }
        if (vol_debounce_id_) { g_source_remove(vol_debounce_id_); vol_debounce_id_ = 0; }
        if (bright_debounce_id_) { g_source_remove(bright_debounce_id_); bright_debounce_id_ = 0; }
        std::error_code ec;
        fs::remove(pid_file_path(), ec);
        if (gtk_main_level() > 0) gtk_main_quit();
    }

private:
    IslandConfig cfg_;
    std::string lang_;
    Palette palette_;
    std::optional<Palette> spotify_palette_;
    GtkCssProvider* css_provider_ = nullptr;

    std::atomic<bool> expanded_{true};
    std::atomic<bool> stop_flag_{false};
    std::atomic<bool> quitting_{false};
    bool pinned_ = false;
    bool hovering_ = false;
    bool modal_open_ = false;
    bool seeking_ = false;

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
    GtkWidget* btn_pin_ = nullptr;
    GtkWidget* lbl_hdr_pomo_ = nullptr;
    GtkWidget* rail_canvas_ = nullptr;
    GtkWidget* stack_ = nullptr;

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

    void apply_language() {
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
        gtk_button_set_label(GTK_BUTTON(btn_sys_picker_), t("󰈊 Color", "󰈊 Color").c_str());
        gtk_button_set_label(GTK_BUTTON(btn_sys_shot_), t("󰄀 Captura", "󰄀 Shot").c_str());
        gtk_button_set_label(GTK_BUTTON(btn_sys_caffeine_), t("󰅶 Café", "󰅶 Awake").c_str());
        gtk_button_set_label(GTK_BUTTON(btn_sys_settings_), t("󰒓 Ajustes", "󰒓 Settings").c_str());
        gtk_label_set_text(GTK_LABEL(lbl_clip_hdr_), t("󰅌  Portapapeles reciente", "󰅌  Recent clipboard").c_str());
        render_ls_peers();
        render_clip_items();
        if (!synced_lines_.empty()) {
            std::string src_tag = lyrics_source_.empty() ? "" : (" (" + lyrics_source_ + ")");
            gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_),
                t("󰄬  Letras sincronizadas" + src_tag, "󰄬  Synced lyrics" + src_tag).c_str());
        } else {
            gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Letras", "󰄬  Lyrics").c_str());
        }
    }

    // --------------------------------------------------------------------------
    // Sharp Minimalist CSS Theme (0px border-radius + dynamic Spotify palette)
    // --------------------------------------------------------------------------
    void apply_css() {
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
            << ".icon-btn { background-color: transparent; color: " << p.fg_dim << "; border: 1px solid transparent; padding: 3px 7px; font-size: 11px; font-weight: 700; }\n"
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
            << ".spotify-section .lyric-active { color: " << sp.primary << "; }\n";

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

    // --------------------------------------------------------------------------
    // UI Construction
    // --------------------------------------------------------------------------
    GtkWidget* build_collapsed_view() {
        GtkWidget* ev = gtk_event_box_new();
        gtk_event_box_set_visible_window(GTK_EVENT_BOX(ev), FALSE);
        gtk_widget_add_events(ev, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
        g_signal_connect(ev, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventButton*, gpointer d) -> gboolean {
            static_cast<IslandApp*>(d)->set_expanded(true);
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

    GtkWidget* build_expanded_view() {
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

        lbl_hdr_pomo_ = gtk_label_new("");
        add_css_class(lbl_hdr_pomo_, "hdr-pomo");

        gtk_box_pack_end(GTK_BOX(header_box_), btn_hide, FALSE, FALSE, 0);
        gtk_box_pack_end(GTK_BOX(header_box_), btn_pin_, FALSE, FALSE, 2);
        gtk_box_pack_end(GTK_BOX(header_box_), lbl_hdr_pomo_, FALSE, FALSE, 4);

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

    GtkWidget* build_spotify_tab() {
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

        GtkWidget* btn_spotify = gtk_button_new_with_label("󰓇");
        gtk_widget_set_tooltip_text(btn_spotify, "Abrir / enfocar Spotify");
        add_css_class(btn_spotify, "small-btn");
        connect_clicked(btn_spotify, [this](GtkButton*) { open_spotify(); });

        gtk_box_pack_start(GTK_BOX(ctrl), btn_prev, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(ctrl), btn_play_, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(ctrl), btn_next, FALSE, FALSE, 0);
        gtk_box_pack_end(GTK_BOX(ctrl), btn_spotify, FALSE, FALSE, 0);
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
        set_lyrics_message("Reproduce música en Spotify para ver letras sincronizadas");
        gtk_box_pack_start(GTK_BOX(root), lyrics_wrap_, TRUE, TRUE, 0);

        return root;
    }

    GtkWidget* build_pomodoro_tab() {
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

    GtkWidget* build_localsend_tab() {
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
        lbl_ls_info_ = gtk_label_new("Envío nativo LocalSend v2 desde esta barra");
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

    GtkWidget* build_sys_tab() {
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

    // --------------------------------------------------------------------------
    // Cairo Custom Renderers & 60fps Choreographed Motion (0% idle CPU)
    // --------------------------------------------------------------------------
    gboolean draw_hover_bar(GtkWidget* widget, cairo_t* cr) {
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

    gboolean draw_header_rail(GtkWidget* widget, cairo_t* cr) {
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

    gboolean draw_art_canvas(GtkWidget* widget, cairo_t* cr) {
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

    gboolean draw_eq_canvas(GtkWidget* widget, cairo_t* cr) {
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

    gboolean draw_pomo_rail(GtkWidget* widget, cairo_t* cr) {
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

    gboolean draw_mini_meter(GtkWidget* widget, cairo_t* cr, int kind) {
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

    void schedule_tab_indicator_sync() {
        main_idle([this]() { sync_tab_indicator_target(); });
    }

    void sync_tab_indicator_target() {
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

    void ensure_eq_loop() {
        bool should_run = expanded_ && current_tab() == "spotify" && media_.active && media_.status == "Playing";
        if (should_run && !eq_anim_id_) {
            eq_anim_id_ = main_timeout(42, [this]() { return step_eq_anim(); });
        }
    }

    bool step_eq_anim() {
        bool playing = expanded_ && current_tab() == "spotify" && media_.active && media_.status == "Playing";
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
            gtk_widget_queue_draw(eq_canvas_);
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
        gtk_widget_queue_draw(eq_canvas_);
        if (!alive) {
            eq_anim_id_ = 0;
            return false;
        }
        return true;
    }

    void start_art_crossfade(GdkPixbuf* new_pix) {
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

    // --------------------------------------------------------------------------
    // Expand / Collapse / Hover Cooldowns / Pinning
    // --------------------------------------------------------------------------
    void resize_window() {
        if (expanded_ && gtk_widget_get_visible(win_)) {
            gtk_window_resize(GTK_WINDOW(win_), cfg_.width, 1);
        }
    }

    void start_resize_follow(int duration_ms = 200) {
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

    void set_hover_pending(bool active) {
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

    void cancel_show_timer() {
        if (show_timer_id_) { g_source_remove(show_timer_id_); show_timer_id_ = 0; }
        set_hover_pending(false);
    }

    void cancel_hide_timer() {
        if (hide_timer_id_) { g_source_remove(hide_timer_id_); hide_timer_id_ = 0; }
        if (drain_anim_id_) { g_source_remove(drain_anim_id_); drain_anim_id_ = 0; }
        if (hide_started_at_ > 0.0) {
            hide_started_at_ = 0.0;
            gtk_widget_queue_draw(rail_canvas_);
        }
    }

    void schedule_show() {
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

    void schedule_hide() {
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

    void set_expanded(bool expand) {
        cancel_show_timer();
        cancel_hide_timer();
        if (resize_follow_id_) { g_source_remove(resize_follow_id_); resize_follow_id_ = 0; }
        uint64_t gen = ++expand_gen_;
        expanded_.store(expand, std::memory_order_relaxed);
        int target_w = cfg_.width;
        int min_w = std::min(330, target_w);

        if (expand) {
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

    gboolean on_enter(GdkEventCrossing* ev) {
        if (ev->mode == GDK_CROSSING_GRAB) return FALSE;
        hovering_ = true;
        cancel_hide_timer();
        if (!expanded_ && cfg_.hover_open) schedule_show();
        return FALSE;
    }

    gboolean on_motion() {
        if (!hovering_) {
            hovering_ = true;
            cancel_hide_timer();
            if (!expanded_ && cfg_.hover_open) schedule_show();
        }
        return FALSE;
    }

    gboolean on_leave(GdkEventCrossing* ev) {
        if (ev->detail == GDK_NOTIFY_INFERIOR || ev->mode == GDK_CROSSING_GRAB) return FALSE;
        hovering_ = false;
        cancel_show_timer();
        if (expanded_ && cfg_.auto_hide_leave && !pinned_ && !modal_open_) schedule_hide();
        return FALSE;
    }

    void toggle_pin() {
        pinned_ = !pinned_;
        if (pinned_) {
            add_css_class(btn_pin_, "pinned");
            cancel_hide_timer();
        } else {
            remove_css_class(btn_pin_, "pinned");
            if (!hovering_) schedule_hide();
        }
    }

    void update_outer_theme_class() {
        if (current_tab() == "spotify" && spotify_palette_.has_value()) {
            add_css_class(outer_, "island-spotify-active");
        } else {
            remove_css_class(outer_, "island-spotify-active");
        }
    }

    void switch_tab(const std::string& tab_name, bool resize = true, bool auto_scan = true) {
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

    gboolean on_key_press(GdkEventKey* ev) {
        if (ev->keyval == GDK_KEY_Escape) {
            set_expanded(false);
            return TRUE;
        }
        if (gtk_widget_has_focus(entry_ls_text_)) return FALSE;
        if (ev->keyval == GDK_KEY_q) {
            set_expanded(false);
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

    // --------------------------------------------------------------------------
    // Spotify & Lyrics Actions
    // --------------------------------------------------------------------------
    void media_action(const std::string& action) {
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

    void open_spotify() {
        if (!pinned_) set_expanded(false);
        if (hypr::has_bin("hyprctl")) {
            hypr::spawn_detached({"hyprctl", "dispatch", "hl.dsp.workspace.toggle_special(\"spotify\")"});
        } else if (hypr::has_bin("spotify")) {
            hypr::spawn_detached({"spotify"});
        }
    }

    gboolean on_seek_end() {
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
        request_lyric_resync();
        return FALSE;
    }

    void toggle_lyrics() {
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

    void force_reload_lyrics() {
        if (!media_.active) return;
        gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  RECARGANDO LETRAS...", "󰄬  RELOADING LYRICS...").c_str());
        set_lyrics_message(t("Recargando letras...", "Reloading lyrics..."));
        load_track_assets_async(current_track_key_, media_.artist, media_.title, media_.album, media_.length, "", true);
    }

    double current_playback_pos() const {
        double pos = media_.position;
        if (media_.active && media_.status == "Playing") {
            pos += std::max(0.0, mono_now() - media_.polled_at);
            if (std::isfinite(media_.length) && media_.length > 0.5) {
                pos = std::min(pos, media_.length);
            }
        }
        return std::max(0.0, pos);
    }

    void smooth_scroll_to(double target_y) {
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

    void request_lyric_resync() {
        if (!synced_lines_.empty() && !lyric_widgets_.empty()) {
            lyric_scroll_pending_ = true;
            main_idle([this]() { try_scroll_to_active_lyric(); });
        }
    }

    void try_scroll_to_active_lyric() {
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

    static void clear_container(GtkWidget* container) {
        GList* children = gtk_container_get_children(GTK_CONTAINER(container));
        for (GList* l = children; l != nullptr; l = l->next) {
            gtk_widget_destroy(GTK_WIDGET(l->data));
        }
        g_list_free(children);
    }

    void clear_lyrics_box() {
        clear_container(lyrics_vbox_);
        lyric_widgets_.clear();
        active_lyric_idx_ = -1;
        lyric_scroll_pending_ = false;
        lyrics_source_.clear();
    }

    void set_lyrics_message(const std::string& msg) {
        clear_lyrics_box();
        GtkWidget* lbl = gtk_label_new(msg.c_str());
        gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
        gtk_label_set_justify(GTK_LABEL(lbl), GTK_JUSTIFY_CENTER);
        add_css_class(lbl, "lyric-next");
        gtk_box_pack_start(GTK_BOX(lyrics_vbox_), lbl, TRUE, TRUE, 18);
        gtk_widget_show_all(lyrics_vbox_);
    }

    void seek_to(double seconds) {
        if (media_.player_raw.empty()) return;
        media_.position = seconds;
        media_.polled_at = mono_now();
        manual_scroll_until_ = 0.0;
        sync_lyric_highlight(seconds);
        request_lyric_resync();
        std::string player = media_.player_raw;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f", seconds);
        std::string pos_s(buf);
        std::thread([player, pos_s]() { playerctl_cmd({"position", pos_s}, player); }).detach();
    }

    void sync_lyric_highlight(double pos) {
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
        }
        if (lyric_scroll_pending_) try_scroll_to_active_lyric();
    }

    void apply_lyrics_result(const std::string& track_key, const LyricsData& data) {
        if (track_key != current_track_key_) return;
        clear_lyrics_box();
        synced_lines_ = data.synced;

        if (data.instrumental) {
            gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), "󰎈  Instrumental");
            set_lyrics_message(t("Pista instrumental", "Instrumental track"));
            return;
        }

        if (!synced_lines_.empty()) {
            lyrics_source_ = data.source;
            std::string src_tag = lyrics_source_.empty() ? "" : (" (" + lyrics_source_ + ")");
            gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_),
                t("󰄬  Letras sincronizadas" + src_tag, "󰄬  Synced lyrics" + src_tag).c_str());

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
            request_lyric_resync();
            return;
        }

        if (!data.plain.empty()) {
            gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Letras", "󰄬  Lyrics").c_str());
            GtkWidget* lbl = gtk_label_new(data.plain.c_str());
            gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
            gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
            gtk_label_set_max_width_chars(GTK_LABEL(lbl), 54);
            add_css_class(lbl, "lyric-next");
            gtk_box_pack_start(GTK_BOX(lyrics_vbox_), lbl, FALSE, FALSE, 6);
            gtk_widget_show_all(lyrics_vbox_);
            return;
        }

        gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Letras", "󰄬  Lyrics").c_str());
        if (data.error == "ssl") {
            set_lyrics_message(t("Red/Firewall bloqueó los servidores de letras (certificado SSL)",
                                 "Network/Firewall blocked lyrics servers (SSL certificate)"));
        } else if (data.error == "network") {
            set_lyrics_message(t("Sin conexión a los servidores de letras · pulsa 󰜉 para reintentar",
                                 "Could not reach lyrics servers · click 󰜉 to retry"));
        } else {
            set_lyrics_message(t("Sin letras encontradas para esta pista", "No lyrics found for this track"));
        }
    }

    void apply_art_path(const std::string& art_url, const std::string& path) {
        if (art_url != current_art_url_) return;
        std::error_code ec;
        if (!path.empty() && fs::is_regular_file(path, ec)) {
            GdkPixbuf* pix = gdk_pixbuf_new_from_file_at_scale(path.c_str(), 84, 84, TRUE, nullptr);
            if (pix) {
                start_art_crossfade(pix);
                spotify_palette_ = extract_art_palette(pix, palette_);
                g_object_unref(pix);
                apply_css();
                update_outer_theme_class();
                gtk_widget_queue_draw(rail_canvas_);
                return;
            }
        }
        start_art_crossfade(nullptr);
        spotify_palette_.reset();
        apply_css();
        update_outer_theme_class();
        gtk_widget_queue_draw(rail_canvas_);
    }

    void load_track_assets_async(std::string track_key, std::string artist, std::string title,
                                 std::string album, double duration, std::string art_url, bool force_lyrics = false) {
        std::thread([this, track_key, artist, title, album, duration, art_url, force_lyrics]() {
            if (!art_url.empty()) {
                std::string art_path = fetch_art_file(art_url);
                main_idle([this, art_url, art_path]() { apply_art_path(art_url, art_path); });
            }
            LyricsData lyr = fetch_lyrics(artist, title, album, duration, force_lyrics);
            main_idle([this, track_key, lyr = std::move(lyr)]() { apply_lyrics_result(track_key, lyr); });
        }).detach();
    }

    // --------------------------------------------------------------------------
    // Sys Tab Actions
    // --------------------------------------------------------------------------
    void refresh_sys_async() {
        std::thread([this]() {
            HwState hw = get_audio_brightness_state();
            auto clips = get_cliphist_recent(3);
            main_idle([this, hw, clips = std::move(clips)]() { apply_sys_data(hw, clips); });
        }).detach();
    }

    void apply_sys_data(const HwState& hw, const std::vector<ClipItem>& clips) {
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
        render_clip_items();
    }

    void render_clip_items() {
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

    void on_sys_toggle_mute() {
        std::thread([this]() {
            if (hypr::has_bin("wpctl")) {
                hypr::run_cmd({"wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"}, "", false);
            }
            HwState hw = get_audio_brightness_state();
            main_idle([this, hw]() { apply_sys_data(hw, clip_items_); });
        }).detach();
    }

    void on_sys_vol_changed(GtkRange* range) {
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

    void on_sys_bright_changed(GtkRange* range) {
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

    void on_sys_color_picker() {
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

    void on_sys_screenshot() {
        set_expanded(false);
        std::thread([]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(220));
            if (hypr::has_bin("grim") && hypr::has_bin("slurp") && hypr::has_bin("wl-copy")) {
                hypr::spawn_shell_detached("grim -g \"$(slurp)\" - | wl-copy");
            }
        }).detach();
    }

    bool caffeine_alive() {
        if (caffeine_pid_ <= 0) return false;
        int st = 0;
        pid_t r = ::waitpid(caffeine_pid_, &st, WNOHANG);
        if (r == 0) return true;
        caffeine_pid_ = -1;
        return false;
    }

    void stop_caffeine() {
        if (caffeine_pid_ > 0) {
            ::kill(caffeine_pid_, SIGTERM);
            int st = 0;
            ::waitpid(caffeine_pid_, &st, 0);
            caffeine_pid_ = -1;
        }
    }

    void on_sys_toggle_caffeine() {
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

    void on_sys_open_settings() {
        if (!pinned_) set_expanded(false);
        fs::path bin = hypr::self_dir() / "dotfiles-settings";
        if (::access(bin.c_str(), X_OK) != 0) {
            bin = hypr::xdg_config_home() / "hypr" / "scripts" / "dotfiles-settings";
        }
        if (hypr::has_bin("kitty") && ::access(bin.c_str(), X_OK) == 0) {
            hypr::spawn_detached({"kitty", "--class", "dotfiles-settings", "-e", bin.string()});
        }
    }

    // --------------------------------------------------------------------------
    // LocalSend Tab Actions
    // --------------------------------------------------------------------------
    const localsend::Peer* ls_selected_peer() {
        if (ls_peers_.empty()) return nullptr;
        for (const auto& p : ls_peers_) {
            if (p.ip == ls_selected_ip_) return &p;
        }
        ls_selected_ip_ = ls_peers_.front().ip;
        return &ls_peers_.front();
    }

    void ls_select_peer(const std::string& ip) {
        ls_selected_ip_ = ip;
        render_ls_peers();
        if (const auto* peer = ls_selected_peer()) {
            gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                t("Destino: " + peer->alias + " (" + peer->ip + ")",
                  "Target: " + peer->alias + " (" + peer->ip + ")").c_str());
        }
    }

    void render_ls_peers() {
        clear_container(ls_peers_box_);
        if (ls_peers_.empty()) {
            std::string msg = ls_scanning_
                ? t("Escaneando red LAN...", "Scanning LAN...")
                : t("Abre LocalSend en tu celular/PC y pulsa Escanear", "Open LocalSend on phone/PC and click Scan");
            GtkWidget* lbl = gtk_label_new(msg.c_str());
            add_css_class(lbl, "track-sub");
            gtk_box_pack_start(GTK_BOX(ls_peers_box_), lbl, FALSE, FALSE, 2);
            gtk_widget_show_all(ls_peers_box_);
            return;
        }
        const auto* sel = ls_selected_peer();
        std::string sel_ip = sel ? sel->ip : "";
        for (const auto& peer : ls_peers_) {
            const char* icon = (peer.deviceType == "mobile") ? "󰄜" : (peer.deviceType == "headless" ? "󰓷" : "󰌢");
            auto dot = peer.ip.rfind('.');
            std::string short_ip = (dot != std::string::npos) ? peer.ip.substr(dot) : peer.ip;
            std::string lbl_txt = std::string(icon) + " " + peer.alias + " (" + short_ip + ")";
            GtkWidget* btn = gtk_button_new_with_label(lbl_txt.c_str());
            add_css_class(btn, "peer-btn");
            if (peer.ip == sel_ip) add_css_class(btn, "selected");
            std::string ip_copy = peer.ip;
            connect_clicked(btn, [this, ip_copy](GtkButton*) { ls_select_peer(ip_copy); });
            gtk_box_pack_start(GTK_BOX(ls_peers_box_), btn, FALSE, FALSE, 0);
        }
        gtk_widget_show_all(ls_peers_box_);
    }

    void sort_ls_peers() {
        std::sort(ls_peers_.begin(), ls_peers_.end(), [](const localsend::Peer& a, const localsend::Peer& b) {
            std::string al = a.alias, bl = b.alias;
            std::transform(al.begin(), al.end(), al.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            std::transform(bl.begin(), bl.end(), bl.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return (al != bl) ? (al < bl) : (a.ip < b.ip);
        });
    }

    void on_ls_peer_found(const localsend::Peer& peer) {
        bool updated = false;
        for (auto& ex : ls_peers_) {
            if (ex.ip == peer.ip) { ex = peer; updated = true; break; }
        }
        if (!updated) {
            ls_peers_.push_back(peer);
            sort_ls_peers();
        }
        if (ls_selected_ip_.empty()) ls_selected_ip_ = peer.ip;
        render_ls_peers();
        if (const auto* sel = ls_selected_peer(); sel && !ls_sending_) {
            gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                t(std::to_string(ls_peers_.size()) + " en red · Destino: " + sel->alias + " (" + sel->ip + ")",
                  std::to_string(ls_peers_.size()) + " online · Target: " + sel->alias + " (" + sel->ip + ")").c_str());
        }
    }

    void ls_scan_devices() {
        if (ls_scanning_) return;
        ls_scanning_ = true;
        gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
            t("Buscando dispositivos LocalSend en la red...", "Scanning LAN for LocalSend devices...").c_str());
        render_ls_peers();

        std::thread([this]() {
            auto found = localsend::discover_devices(
                stop_flag_,
                [this](const localsend::Peer& p) {
                    main_idle([this, p]() { on_ls_peer_found(p); });
                }
            );
            main_idle([this, found = std::move(found)]() {
                ls_scanning_ = false;
                for (const auto& p : found) {
                    bool ex_found = false;
                    for (auto& ex : ls_peers_) if (ex.ip == p.ip) { ex = p; ex_found = true; break; }
                    if (!ex_found) ls_peers_.push_back(p);
                }
                sort_ls_peers();
                render_ls_peers();
                if (const auto* sel = ls_selected_peer(); sel && !ls_peers_.empty()) {
                    gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                        t(std::to_string(ls_peers_.size()) + " encontrado(s) · Destino: " + sel->alias,
                          std::to_string(ls_peers_.size()) + " found · Target: " + sel->alias).c_str());
                } else {
                    gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                        t("Sin dispositivos · abre LocalSend en tu móvil o escribe su #IP abajo",
                          "No devices · open LocalSend on phone or enter its #IP below").c_str());
                }
            });
        }).detach();
    }

    void ls_send_files_direct(const std::vector<std::string>& files) {
        const auto* peer_ptr = ls_selected_peer();
        if (!peer_ptr) {
            launch_localsend(files);
            gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                t("Sin destino seleccionado · abierto en app LocalSend (" + std::to_string(files.size()) + ")",
                  "No peer selected · opened in LocalSend app (" + std::to_string(files.size()) + ")").c_str());
            return;
        }
        if (ls_sending_) return;
        ls_sending_ = true;
        localsend::Peer peer = *peer_ptr;
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ls_progress_), 0.05);
        gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
            t("Enviando a " + peer.alias + " (acepta en el dispositivo)...",
              "Sending to " + peer.alias + " (accept on device)...").c_str());

        std::string lang = lang_;
        std::thread([this, peer, files, lang]() {
            auto [ok, msg] = localsend::send_files(
                peer, files,
                [this](double frac, const std::string& fname) {
                    main_idle([this, frac, fname]() {
                        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ls_progress_), std::clamp(frac, 0.05, 1.0));
                        if (!fname.empty()) {
                            int pct = static_cast<int>(std::clamp(frac, 0.0, 1.0) * 100.0);
                            gtk_label_set_text(GTK_LABEL(lbl_ls_info_), (fname + " (" + std::to_string(pct) + "%)").c_str());
                        }
                    });
                },
                lang
            );
            main_idle([this, ok, msg]() {
                ls_sending_ = false;
                gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ls_progress_), ok ? 1.0 : 0.0);
                gtk_label_set_text(GTK_LABEL(lbl_ls_info_), msg.c_str());
                if (hypr::has_bin("notify-send")) {
                    hypr::spawn_detached({"notify-send", "-u", "low", "-a", "LocalSend", "LocalSend", msg});
                }
            });
        }).detach();
    }

    void ls_send_text_direct(const std::string& text) {
        const auto* peer_ptr = ls_selected_peer();
        if (!peer_ptr) {
            gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                t("Primero escanea y selecciona un dispositivo destino", "Scan and select a target device first").c_str());
            return;
        }
        if (ls_sending_) return;
        ls_sending_ = true;
        localsend::Peer peer = *peer_ptr;
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ls_progress_), 0.25);
        gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
            t("Enviando texto a " + peer.alias + "...", "Sending text to " + peer.alias + "...").c_str());

        std::string lang = lang_;
        std::thread([this, peer, text, lang]() {
            auto [ok, msg] = localsend::send_text(peer, text, lang);
            main_idle([this, ok, msg]() {
                ls_sending_ = false;
                gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ls_progress_), ok ? 1.0 : 0.0);
                gtk_label_set_text(GTK_LABEL(lbl_ls_info_), msg.c_str());
                if (ok) gtk_entry_set_text(GTK_ENTRY(entry_ls_text_), "");
            });
        }).detach();
    }

    void ls_send_entry_text() {
        const char* raw_c = gtk_entry_get_text(GTK_ENTRY(entry_ls_text_));
        std::string txt = hypr::trim(raw_c ? raw_c : "");
        if (txt.empty()) return;

        if (txt[0] == '#' || localsend::is_valid_ipv4(txt)) {
            if (auto target_ip = localsend::resolve_ip_or_hashtag(txt)) {
                std::string ip = *target_ip;
                gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                    t("Conectando a " + ip + "...", "Connecting to " + ip + "...").c_str());
                std::thread([this, ip]() {
                    auto peer = localsend::probe_peer(ip, localsend::DEFAULT_PORT, nullptr, 1500);
                    main_idle([this, ip, peer]() {
                        if (peer) {
                            ls_selected_ip_ = peer->ip;
                            on_ls_peer_found(*peer);
                            gtk_entry_set_text(GTK_ENTRY(entry_ls_text_), "");
                        } else {
                            gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                                t("No responde LocalSend en " + ip + ":53317",
                                  "No LocalSend response at " + ip + ":53317").c_str());
                        }
                    });
                }).detach();
                return;
            }
        }
        ls_send_text_direct(txt);
    }

    void on_ls_drop(GtkSelectionData* sel_data) {
        gchar** uris = gtk_selection_data_get_uris(sel_data);
        if (!uris) return;
        std::vector<std::string> files;
        std::error_code ec;
        for (int i = 0; uris[i] != nullptr; ++i) {
            std::string u(uris[i]);
            if (u.rfind("file://", 0) == 0) {
                std::string p = url_decode(std::string_view(u).substr(7));
                if (fs::exists(p, ec)) files.push_back(std::move(p));
            }
        }
        g_strfreev(uris);
        if (!files.empty()) ls_send_files_direct(files);
    }

    void ls_pick_files() {
        modal_open_ = true;
        GtkWidget* dlg = gtk_file_chooser_dialog_new(
            t("Seleccionar archivos para LocalSend", "Select files for LocalSend").c_str(),
            nullptr,
            GTK_FILE_CHOOSER_ACTION_OPEN,
            t("_Cancelar", "_Cancel").c_str(), GTK_RESPONSE_CANCEL,
            t("_Enviar", "_Send").c_str(), GTK_RESPONSE_ACCEPT,
            nullptr
        );
        gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(dlg), TRUE);
        g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint resp, gpointer data) {
            auto* self = static_cast<IslandApp*>(data);
            std::vector<std::string> files;
            if (resp == GTK_RESPONSE_ACCEPT) {
                GSList* list = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(d));
                for (GSList* l = list; l != nullptr; l = l->next) {
                    if (l->data) {
                        files.emplace_back(static_cast<char*>(l->data));
                        g_free(l->data);
                    }
                }
                g_slist_free(list);
            }
            gtk_widget_destroy(GTK_WIDGET(d));
            self->modal_open_ = false;
            if (!files.empty()) self->ls_send_files_direct(files);
        }), this);
        g_signal_connect(dlg, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer data) {
            static_cast<IslandApp*>(data)->modal_open_ = false;
        }), this);
        gtk_widget_show_all(dlg);
    }

    void ls_send_clipboard() {
        std::thread([this]() {
            std::string txt;
            if (hypr::has_bin("wl-paste")) {
                auto res = hypr::run_cmd({"wl-paste", "--no-newline"});
                if (res.code == 0) txt = hypr::trim(res.out);
            }
            main_idle([this, txt]() {
                if (txt.empty()) {
                    gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                        t("Portapapeles vacío o sin texto", "Clipboard is empty or not text").c_str());
                } else {
                    ls_send_text_direct(txt);
                }
            });
        }).detach();
    }

    // --------------------------------------------------------------------------
    // Background Workers & 150ms Smooth UI Tick
    // --------------------------------------------------------------------------
    void poll_worker() {
        while (!stop_flag_.load(std::memory_order_relaxed)) {
            MediaState st = get_media_state();
            bool ls = localsend_is_running();
            main_idle([this, st = std::move(st), ls]() { apply_polled_data(st, ls); });

            int wait_ms = expanded_.load(std::memory_order_relaxed) ? 700 : 1500;
            int elapsed = 0;
            while (!stop_flag_.load(std::memory_order_relaxed) && elapsed < wait_ms) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                elapsed += 100;
            }
        }
    }

    void hypr_ipc_worker() {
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

    void on_hypr_window_opened(const std::string& event_line) {
        if (!expanded_ || !cfg_.auto_hide_on_app || pinned_ || modal_open_) return;
        std::string low = event_line;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (low.find("localsend") != std::string::npos && current_tab() == "localsend") return;
        set_expanded(false);
    }

    void apply_polled_data(const MediaState& st, bool ls_on) {
        media_ = st;
        ls_running_ = ls_on;

        gtk_label_set_text(GTK_LABEL(lbl_title_), st.title.c_str());
        std::string sub = st.artist + (st.album.empty() ? "" : (" · " + st.album));
        gtk_label_set_text(GTK_LABEL(lbl_artist_), sub.c_str());
        std::string pl_up = st.player.empty() ? "MPRIS" : st.player;
        std::transform(pl_up.begin(), pl_up.end(), pl_up.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        gtk_label_set_text(GTK_LABEL(lbl_player_), pl_up.c_str());
        gtk_button_set_label(GTK_BUTTON(btn_play_), st.status == "Playing" ? "󰏤" : "󰐊");
        ensure_eq_loop();

        std::string track_key = st.active ? (st.artist + "|" + st.title) : "";
        if (track_key != current_track_key_) {
            current_track_key_ = track_key;
            current_art_url_ = st.art_url;
            synced_lines_.clear();
            manual_scroll_until_ = 0.0;
            if (!st.active) {
                start_art_crossfade(nullptr);
                spotify_palette_.reset();
                apply_css();
                update_outer_theme_class();
                gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Letras", "󰄬  Lyrics").c_str());
                set_lyrics_message(t("Abre Spotify para ver carátula y letras sincronizadas",
                                     "Open Spotify for cover art & synced lyrics"));
            } else {
                if (st.art_url.empty()) {
                    start_art_crossfade(nullptr);
                    spotify_palette_.reset();
                    apply_css();
                    update_outer_theme_class();
                }
                gtk_label_set_text(GTK_LABEL(lbl_lyrics_tag_), t("󰄬  Buscando letras...", "󰄬  Fetching lyrics...").c_str());
                set_lyrics_message(t("Buscando letras sincronizadas...", "Fetching synced lyrics..."));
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

    bool ui_tick() {
        double pos = current_playback_pos();
        double length = media_.length;
        if (media_.active && std::isfinite(length) && length > 0.5) {
            gtk_label_set_text(GTK_LABEL(lbl_pos_), format_mmss(pos).c_str());
            gtk_label_set_text(GTK_LABEL(lbl_len_), format_mmss(length).c_str());
            if (!seeking_) {
                gtk_range_set_range(GTK_RANGE(scale_pos_), 0.0, length);
                gtk_range_set_value(GTK_RANGE(scale_pos_), std::clamp(pos, 0.0, length));
            }
        } else {
            gtk_label_set_text(GTK_LABEL(lbl_pos_), "00:00");
            gtk_label_set_text(GTK_LABEL(lbl_len_), "00:00");
            if (!seeking_) {
                gtk_range_set_range(GTK_RANGE(scale_pos_), 0.0, 100.0);
                gtk_range_set_value(GTK_RANGE(scale_pos_), 0.0);
            }
        }
        if (media_.active && expanded_ && current_tab() == "spotify") {
            sync_lyric_highlight(pos);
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
            new_frac = std::clamp(1.0 - rem / pomo_total, 0.0, 1.0);
        } else if (pomo.status == "paused") {
            clock_txt = format_mmss(pomo.remaining);
            gtk_label_set_text(GTK_LABEL(lbl_pomo_phase_),
                ("󰏤 " + ph_txt + " (" + t("Pausa", "Paused") + ") #" + std::to_string(pomo.sessions)).c_str());
            gtk_button_set_label(GTK_BUTTON(btn_pomo_toggle_), t("󰐊 Reanudar", "󰐊 Resume").c_str());
            gtk_label_set_text(GTK_LABEL(lbl_hdr_pomo_), ("󰏤 " + clock_txt).c_str());
            new_frac = std::clamp(1.0 - pomo.remaining / pomo_total, 0.0, 1.0);
        } else {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%02d:00", pomo.work_min);
            clock_txt = buf;
            gtk_label_set_text(GTK_LABEL(lbl_pomo_phase_),
                ("󰔟 Pomodoro (" + t("Inactivo", "Idle") + ") #" + std::to_string(pomo.sessions)).c_str());
            gtk_button_set_label(GTK_BUTTON(btn_pomo_toggle_), t("󰐊 Iniciar", "󰐊 Start").c_str());
            gtk_label_set_text(GTK_LABEL(lbl_hdr_pomo_), "");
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
};

int run_gui(int argc, char** argv, bool start_expanded, const std::string& tab_override) {
    ::setenv("GDK_BACKEND", "wayland", 1);
    gtk_init(&argc, &argv);

    hypr::write_file_atomic(pid_file_path(), std::to_string(::getpid()));

    IslandApp app(start_expanded, tab_override);

    g_unix_signal_add(SIGUSR1, +[](gpointer d) -> gboolean {
        static_cast<IslandApp*>(d)->handle_toggle_signal();
        return G_SOURCE_CONTINUE;
    }, &app);
    g_unix_signal_add(SIGUSR2, +[](gpointer d) -> gboolean {
        static_cast<IslandApp*>(d)->handle_reload_signal();
        return G_SOURCE_CONTINUE;
    }, &app);
    g_unix_signal_add(SIGTERM, +[](gpointer d) -> gboolean {
        static_cast<IslandApp*>(d)->quit();
        return G_SOURCE_REMOVE;
    }, &app);
    g_unix_signal_add(SIGINT, +[](gpointer d) -> gboolean {
        static_cast<IslandApp*>(d)->quit();
        return G_SOURCE_REMOVE;
    }, &app);

    gtk_main();
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    curl_global_init(CURL_GLOBAL_DEFAULT);

    bool flag_check = false;
    bool flag_stop = false;
    bool flag_reload = false;
    bool flag_autostart = false;
    bool flag_start_collapsed = false;
    bool flag_toggle = false;
    std::string tab_override;

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (arg == "--check") flag_check = true;
        else if (arg == "--stop") flag_stop = true;
        else if (arg == "--reload") flag_reload = true;
        else if (arg == "--autostart") flag_autostart = true;
        else if (arg == "--start-collapsed") flag_start_collapsed = true;
        else if (arg == "--toggle") flag_toggle = true;
        else if (arg == "--tab" && i + 1 < argc) tab_override = argv[++i];
    }

    if (flag_check) {
        IslandConfig cfg = load_island_config();
        Palette pal = load_palette();
        std::cout << "island (C++20 native) OK | layer_shell="
                  << (gtk_layer_is_supported() ? "wayland" : "ready")
                  << " | primary=" << pal.primary
                  << " | hover=" << (cfg.hover_open ? "true" : "false")
                  << " | show_ms=" << cfg.show_delay_ms
                  << " | hide_ms=" << cfg.hide_delay_ms
                  << " | auto_hide_app=" << (cfg.auto_hide_on_app ? "true" : "false")
                  << " | style=" << cfg.collapsed_style
                  << " | width=" << cfg.width << "\n";
        curl_global_cleanup();
        return 0;
    }

    auto running_pid = get_running_pid();

    if (flag_stop) {
        if (running_pid) ::kill(*running_pid, SIGTERM);
        curl_global_cleanup();
        return 0;
    }

    if (flag_reload) {
        if (running_pid) ::kill(*running_pid, SIGUSR2);
        curl_global_cleanup();
        return 0;
    }

    if (flag_autostart) {
        IslandConfig cfg = load_island_config();
        if (!cfg.autostart || running_pid) {
            curl_global_cleanup();
            return 0;
        }
        int rc = run_gui(argc, argv, false, "");
        curl_global_cleanup();
        return rc;
    }

    if (flag_start_collapsed) {
        if (running_pid) {
            curl_global_cleanup();
            return 0;
        }
        int rc = run_gui(argc, argv, false, "");
        curl_global_cleanup();
        return rc;
    }

    if (flag_toggle || argc == 1) {
        if (running_pid) {
            std::error_code ec;
            if (!tab_override.empty()) {
                hypr::write_file_atomic(cmd_file_path(), tab_override);
            } else {
                fs::remove(cmd_file_path(), ec);
            }
            ::kill(*running_pid, SIGUSR1);
            curl_global_cleanup();
            return 0;
        }
        int rc = run_gui(argc, argv, true, tab_override);
        curl_global_cleanup();
        return rc;
    }

    int rc = run_gui(argc, argv, true, tab_override);
    curl_global_cleanup();
    return rc;
}
