#pragma once
// ==============================================================================
// monitors.hpp - Shared Hyprland monitor & TV overscan/border manager logic
// ==============================================================================

#include "common.hpp"
#include <iomanip>
#include <map>
#include <nlohmann/json.hpp>
#include <regex>

namespace hypr {

struct MonitorBorders {
    int top = 0;
    int right = 0;
    int bottom = 0;
    int left = 0;

    bool any() const { return top > 0 || right > 0 || bottom > 0 || left > 0; }
};

struct MonitorInfo {
    std::string name;
    std::string description;
    int width = 1920;
    int height = 1080;
    double refresh = 60.0;
    int x = 0;
    int y = 0;
    double scale = 1.0;
    int transform = 0;
    bool disabled = false;
    std::string mirror_of = "none";
    std::vector<std::string> modes;
    std::string selected_mode = "preferred";
    MonitorBorders borders;
};

inline void parse_mode_dims(const std::string& mode_str, int& w, int& h, double& hz) {
    static const std::regex re(R"((\d+)x(\d+)(?:@([0-9.]+))?)");
    std::smatch m;
    if (std::regex_match(mode_str, m, re)) {
        w = std::stoi(m[1].str());
        h = std::stoi(m[2].str());
        hz = m[3].matched ? std::stod(m[3].str()) : 60.0;
    } else {
        w = 1920;
        h = 1080;
        hz = 60.0;
    }
}

inline std::pair<int, int> logical_size(const MonitorInfo& mon) {
    int w = mon.width;
    int h = mon.height;
    double hz = 60.0;
    if (mon.selected_mode != "preferred") {
        parse_mode_dims(mon.selected_mode, w, h, hz);
    }
    double sc = mon.scale > 0.05 ? mon.scale : 1.0;
    int rw = std::max(1, static_cast<int>(std::lround(w / sc)));
    int rh = std::max(1, static_cast<int>(std::lround(h / sc)));
    if (mon.transform % 2 == 1) std::swap(rw, rh);
    return {rw, rh};
}

inline fs::path monitors_lua_path() {
    return xdg_config_home() / "hypr" / "monitors.lua";
}

inline std::map<std::string, MonitorBorders> load_saved_borders() {
    std::map<std::string, MonitorBorders> saved;
    fs::path p = monitors_lua_path();
    if (!fs::is_regular_file(p)) return saved;

    static const std::regex re_out(R"(output\s*=\s*\"([^\"]+)\")");
    static const std::regex re_top(R"(top\s*=\s*(\d+))");
    static const std::regex re_right(R"(right\s*=\s*(\d+))");
    static const std::regex re_bot(R"(bottom\s*=\s*(\d+))");
    static const std::regex re_left(R"(left\s*=\s*(\d+))");

    std::string cur_out;
    for (const auto& line : split_lines(read_file_fast(p))) {
        std::smatch m;
        if (std::regex_search(line, m, re_out)) {
            cur_out = m[1].str();
        } else if (!cur_out.empty() && line.find("reserved") != std::string::npos) {
            MonitorBorders b;
            if (std::regex_search(line, m, re_top)) b.top = std::stoi(m[1].str());
            if (std::regex_search(line, m, re_right)) b.right = std::stoi(m[1].str());
            if (std::regex_search(line, m, re_bot)) b.bottom = std::stoi(m[1].str());
            if (std::regex_search(line, m, re_left)) b.left = std::stoi(m[1].str());
            saved[cur_out] = b;
        }
    }
    return saved;
}

inline std::vector<MonitorInfo> load_monitors() {
    std::vector<MonitorInfo> out;
    auto res = run_cmd({"hyprctl", "monitors", "all", "-j"});
    if (res.code != 0 || trim(res.out).empty()) return out;

    nlohmann::json arr;
    try {
        arr = nlohmann::json::parse(res.out);
    } catch (...) {
        return out;
    }
    if (!arr.is_array()) return out;

    auto saved_borders = load_saved_borders();
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        MonitorInfo mi;
        mi.name = item.value("name", "");
        mi.description = item.value("description", "");
        mi.width = item.value("width", 1920);
        mi.height = item.value("height", 1080);
        mi.refresh = item.value("refreshRate", 60.0);
        mi.x = item.value("x", 0);
        mi.y = item.value("y", 0);
        mi.scale = std::round(item.value("scale", 1.0) * 100.0) / 100.0;
        mi.transform = item.value("transform", 0);
        mi.disabled = item.value("disabled", false);
        mi.mirror_of = item.value("mirrorOf", std::string("none"));
        if (mi.mirror_of.empty()) mi.mirror_of = "none";

        if (item.contains("availableModes") && item["availableModes"].is_array()) {
            for (const auto& mv : item["availableModes"]) {
                if (!mv.is_string()) continue;
                std::string ms = mv.get<std::string>();
                if (std::find(mi.modes.begin(), mi.modes.end(), ms) == mi.modes.end()) {
                    mi.modes.push_back(ms);
                }
            }
        }

        std::string best_mode = "preferred";
        double best_diff = 1e9;
        for (const auto& ms : mi.modes) {
            int mw = 0, mh = 0;
            double mhz = 0.0;
            parse_mode_dims(ms, mw, mh, mhz);
            if (mw == mi.width && mh == mi.height) {
                double d = std::abs(mhz - mi.refresh);
                if (d < best_diff) {
                    best_diff = d;
                    best_mode = ms;
                }
            }
        }
        mi.selected_mode = best_mode;
        if (auto it = saved_borders.find(mi.name); it != saved_borders.end()) {
            mi.borders = it->second;
        }
        out.push_back(std::move(mi));
    }
    return out;
}

inline void normalize_positions(std::vector<MonitorInfo>& monitors) {
    bool found = false;
    int min_x = 0, min_y = 0;
    for (const auto& m : monitors) {
        if (m.disabled) continue;
        if (!found) {
            min_x = m.x;
            min_y = m.y;
            found = true;
        } else {
            min_x = std::min(min_x, m.x);
            min_y = std::min(min_y, m.y);
        }
    }
    if (!found) return;
    for (auto& m : monitors) {
        if (!m.disabled) {
            m.x -= min_x;
            m.y -= min_y;
        }
    }
}

inline bool save_and_apply_monitors(std::vector<MonitorInfo> monitors, bool reset_auto = false) {
    std::ostringstream oss;
    oss << "-- ==============================================================================\n"
        << "-- HYPRLAND MONITOR CONFIGURATION (Auto-generated by hypr-displays)\n"
        << "-- ==============================================================================\n\n";

    if (!reset_auto) {
        normalize_positions(monitors);
        for (const auto& m : monitors) {
            if (m.disabled) {
                oss << "hl.monitor({\n"
                    << "    output   = \"" << m.name << "\",\n"
                    << "    disabled = true,\n"
                    << "})\n\n";
                continue;
            }
            oss << "hl.monitor({\n"
                << "    output    = \"" << m.name << "\",\n"
                << "    mode      = \"" << m.selected_mode << "\",\n"
                << "    position  = \"" << m.x << "x" << m.y << "\",\n"
                << "    scale     = " << std::fixed << std::setprecision(2) << m.scale << ",\n";
            if (m.transform != 0) {
                oss << "    transform = " << m.transform << ",\n";
            }
            if (!m.mirror_of.empty() && m.mirror_of != "none" && m.mirror_of != m.name) {
                oss << "    mirror    = \"" << m.mirror_of << "\",\n";
            }
            if (m.borders.any()) {
                oss << "    reserved  = { top = " << m.borders.top
                    << ", right = " << m.borders.right
                    << ", bottom = " << m.borders.bottom
                    << ", left = " << m.borders.left << " },\n";
            }
            oss << "})\n\n";
        }
    }

    oss << "-- Fallback automático para cualquier monitor nuevo conectado\n"
        << "hl.monitor({\n"
        << "    output   = \"\",\n"
        << "    mode     = \"preferred\",\n"
        << "    position = \"auto\",\n"
        << "    scale    = 1,\n"
        << "})\n";

    write_file_atomic(monitors_lua_path(), oss.str());
    return run_cmd({"hyprctl", "reload"}, "", false).code == 0;
}

inline std::string format_monitor_line(const MonitorInfo& m) {
    char buf[512];
    if (m.disabled) {
        std::snprintf(buf, sizeof(buf), "󰶐  %-10s  DESHABILITADO", m.name.c_str());
        return buf;
    }
    auto [lw, lh] = logical_size(m);
    std::string mir = (m.mirror_of != "none") ? (" · Espejo de " + m.mirror_of) : "";
    std::string b_str;
    if (m.borders.any()) {
        char bb[128];
        std::snprintf(bb, sizeof(bb), " · Bordes %d/%d/%d/%d",
                      m.borders.top, m.borders.right, m.borders.bottom, m.borders.left);
        b_str = bb;
    }
    std::snprintf(buf, sizeof(buf), "󰍹  %-10s  %dx%d@%.0fHz · (%d,%d) · %.2fx%s%s",
                  m.name.c_str(), lw, lh, m.refresh, m.x, m.y, m.scale, mir.c_str(), b_str.c_str());
    return buf;
}

} // namespace hypr
