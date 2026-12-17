// ==============================================================================
// core.cpp - Time, GLib helpers, paths, config, language, palette & utilities
// ==============================================================================

#include "core.hpp"

namespace island {

double mono_now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

double wall_now() {
    using namespace std::chrono;
    return duration<double>(system_clock::now().time_since_epoch()).count();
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
                cfg.monitor         = hypr::trim(j.value("monitor", cfg.monitor));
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
    if (cfg.monitor.empty()) cfg.monitor = "auto";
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

void save_island_config(const IslandConfig& cfg) {
    json j = {
        {"autostart", cfg.autostart},
        {"hover_open", cfg.hover_open},
        {"auto_hide_leave", cfg.auto_hide_leave},
        {"auto_hide_on_app", cfg.auto_hide_on_app},
        {"collapsed_style", cfg.collapsed_style},
        {"monitor", cfg.monitor.empty() ? std::string("auto") : cfg.monitor},
        {"width", cfg.width},
        {"lyrics_height", cfg.lyrics_height},
        {"show_lyrics", cfg.show_lyrics},
        {"default_tab", cfg.default_tab},
        {"margin_top", cfg.margin_top},
        {"show_delay_ms", cfg.show_delay_ms},
        {"hide_delay_ms", cfg.hide_delay_ms},
    };
    hypr::write_file_atomic(island_cfg_file(), j.dump(2));
}

std::vector<ResolvedMonitor> resolve_gdk_monitors() {
    std::vector<ResolvedMonitor> out;
    GdkDisplay* disp = gdk_display_get_default();
    if (!disp) return out;
    int n_gdk = gdk_display_get_n_monitors(disp);
    if (n_gdk <= 0) return out;

    struct SavedOverscan { int t = 0, r = 0, b = 0, l = 0; };
    std::vector<std::pair<std::string, SavedOverscan>> overscans;
    {
        fs::path mp = hypr::xdg_config_home() / "hypr" / "monitors.lua";
        std::error_code ec;
        if (fs::is_regular_file(mp, ec)) {
            static const std::regex re_out(R"(output\s*=\s*\"([^\"]+)\")");
            static const std::regex re_top(R"(top\s*=\s*(\d+))");
            static const std::regex re_right(R"(right\s*=\s*(\d+))");
            static const std::regex re_bot(R"(bottom\s*=\s*(\d+))");
            static const std::regex re_left(R"(left\s*=\s*(\d+))");
            std::string cur_out;
            for (const auto& line : hypr::split_lines(hypr::read_file_fast(mp))) {
                std::smatch m;
                if (std::regex_search(line, m, re_out)) {
                    cur_out = m[1].str();
                } else if (!cur_out.empty() && line.find("reserved") != std::string::npos) {
                    SavedOverscan ov;
                    if (std::regex_search(line, m, re_top)) ov.t = std::stoi(m[1].str());
                    if (std::regex_search(line, m, re_right)) ov.r = std::stoi(m[1].str());
                    if (std::regex_search(line, m, re_bot)) ov.b = std::stoi(m[1].str());
                    if (std::regex_search(line, m, re_left)) ov.l = std::stoi(m[1].str());
                    overscans.emplace_back(cur_out, ov);
                }
            }
        }
    }

    struct HyprMon {
        std::string name;
        std::string model;
        int x = 0;
        int y = 0;
        bool focused = false;
        bool matched = false;
    };
    std::vector<HyprMon> hmons;
    if (hypr::has_bin("hyprctl")) {
        auto res = hypr::run_cmd({"hyprctl", "monitors", "-j"});
        if (res.code == 0 && !res.out.empty()) {
            try {
                auto arr = json::parse(res.out);
                if (arr.is_array()) {
                    for (const auto& it : arr) {
                        if (!it.is_object() || it.value("disabled", false)) continue;
                        HyprMon hm;
                        hm.name = it.value("name", "");
                        hm.model = it.value("model", "");
                        hm.x = it.value("x", 0);
                        hm.y = it.value("y", 0);
                        hm.focused = it.value("focused", false);
                        if (!hm.name.empty()) hmons.push_back(std::move(hm));
                    }
                }
            } catch (...) {}
        }
    }

    for (int i = 0; i < n_gdk; ++i) {
        GdkMonitor* gm = gdk_display_get_monitor(disp, i);
        if (!gm) continue;
        GdkRectangle geom{};
        gdk_monitor_get_geometry(gm, &geom);
        const char* gmodel_c = gdk_monitor_get_model(gm);
        std::string gmodel = gmodel_c ? gmodel_c : "";

        ResolvedMonitor rm;
        rm.gdk_mon = gm;
        rm.x = geom.x;
        rm.y = geom.y;

        HyprMon* best = nullptr;
        for (auto& hm : hmons) {
            if (!hm.matched && hm.x == geom.x && hm.y == geom.y) {
                best = &hm;
                break;
            }
        }
        if (!best && !gmodel.empty()) {
            for (auto& hm : hmons) {
                if (!hm.matched && (hm.name == gmodel || hm.model == gmodel)) {
                    best = &hm;
                    break;
                }
            }
        }
        if (best) {
            best->matched = true;
            rm.name = best->name;
            rm.focused = best->focused;
        } else if (!gmodel.empty()) {
            rm.name = gmodel;
        } else {
            rm.name = "MON-" + std::to_string(i + 1);
        }

        for (const auto& [oname, ov] : overscans) {
            if (oname == rm.name) {
                rm.pad_top = ov.t;
                rm.pad_right = ov.r;
                rm.pad_bottom = ov.b;
                rm.pad_left = ov.l;
                break;
            }
        }
        out.push_back(std::move(rm));
    }

    std::sort(out.begin(), out.end(), [](const ResolvedMonitor& a, const ResolvedMonitor& b) {
        if (a.x != b.x) return a.x < b.x;
        if (a.y != b.y) return a.y < b.y;
        return a.name < b.name;
    });
    return out;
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

std::string local_clock_hhmm() {
    std::time_t now = std::time(nullptr);
    std::tm tm_val{};
    localtime_r(&now, &tm_val);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", tm_val.tm_hour, tm_val.tm_min);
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

} // namespace island
