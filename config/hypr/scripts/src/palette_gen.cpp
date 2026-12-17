// ==============================================================================
// palette_gen.cpp - Native C++20 Dynamic & Slate Palette Generator
// Generates cohesive matte charcoal-slate & muted mineral theme files across
// Hyprland, Waybar, Kitty, Yazi, Neovim, Fuzzel, Mako, GTK 3/4, Btop, and Cava.
// ==============================================================================

#include "common.hpp"
#include <iomanip>
#include <map>
#include <nlohmann/json.hpp>
#include <regex>
#include <set>

using namespace hypr;
using json = nlohmann::json;

namespace {

struct RGB { int r, g, b; };
struct HSV { double h, s, v; }; // h in [0, 360)

RGB hex_to_rgb(const std::string& hex_str) {
    std::string h = hex_str;
    if (!h.empty() && h[0] == '#') h.erase(h.begin());
    if (h.size() >= 6) {
        return {
            std::stoi(h.substr(0, 2), nullptr, 16),
            std::stoi(h.substr(2, 2), nullptr, 16),
            std::stoi(h.substr(4, 2), nullptr, 16),
        };
    }
    return {0, 255, 102};
}

std::string rgb_to_hex(int r, int g, int b) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X",
                  std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255));
    return buf;
}

std::string to_lower_str(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string to_upper_str(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

double wrap_deg(double h) {
    double r = std::fmod(h, 360.0);
    return r < 0.0 ? r + 360.0 : r;
}

std::string hsv_to_hex(double h_deg, double s, double v) {
    double h = wrap_deg(h_deg) / 60.0;
    s = std::clamp(s, 0.0, 1.0);
    v = std::clamp(v, 0.0, 1.0);
    int i = static_cast<int>(std::floor(h)) % 6;
    double f = h - std::floor(h);
    double p = v * (1.0 - s);
    double q = v * (1.0 - f * s);
    double t = v * (1.0 - (1.0 - f) * s);
    double r = 0, g = 0, b = 0;
    switch (i) {
        case 0: r = v; g = t; b = p; break;
        case 1: r = q; g = v; b = p; break;
        case 2: r = p; g = v; b = t; break;
        case 3: r = p; g = q; b = v; break;
        case 4: r = t; g = p; b = v; break;
        default: r = v; g = p; b = q; break;
    }
    return rgb_to_hex(static_cast<int>(r * 255.0), static_cast<int>(g * 255.0), static_cast<int>(b * 255.0));
}

HSV hex_to_hsv(const std::string& hex_str) {
    RGB c = hex_to_rgb(hex_str);
    double r = c.r / 255.0, g = c.g / 255.0, b = c.b / 255.0;
    double mx = std::max({r, g, b});
    double mn = std::min({r, g, b});
    double d = mx - mn;
    double h = 0.0;
    if (d > 1e-6) {
        if (mx == r) h = 60.0 * std::fmod(((g - b) / d), 6.0);
        else if (mx == g) h = 60.0 * (((b - r) / d) + 2.0);
        else h = 60.0 * (((r - g) / d) + 4.0);
    }
    if (h < 0.0) h += 360.0;
    double s = (mx <= 1e-6) ? 0.0 : (d / mx);
    return {h, s, mx};
}

std::string rgba_css(const std::string& hex_str, double alpha) {
    RGB c = hex_to_rgb(hex_str);
    std::ostringstream oss;
    oss << "rgba(" << c.r << ", " << c.g << ", " << c.b << ", " << alpha << ")";
    return oss.str();
}

std::string prepare_image_for_analysis(const std::string& image_path) {
    static const std::set<std::string> anim = {
        ".gif", ".webp", ".apng", ".avif", ".jxl",
        ".mp4", ".webm", ".mkv", ".avi", ".mov", ".flv", ".wmv", ".m4v", ".ts", ".ogv", ".3gp",
        ".mp3", ".flac", ".wav", ".ogg", ".opus", ".m4a", ".aac", ".wma"
    };
    std::string ext = to_lower_str(fs::path(image_path).extension().string());
    if (anim.find(ext) == anim.end()) return image_path;

    const std::string tmp_frame = "/tmp/hypr_dynamic_wal_frame.png";
    std::error_code rm_ec;
    fs::remove(tmp_frame, rm_ec);
    std::string ff = which_bin("ffmpeg");
    if (!ff.empty()) {
        // First try without seek (handles cover art in mp3/flac/m4a and webp/gif cleanly), then 1s seek for video
        for (const char* seek : {"00:00:01", "00:00:00"}) {
            auto r = run_cmd({ff, "-y", "-ss", seek, "-i", image_path, "-an", "-frames:v", "1", tmp_frame}, "", false);
            std::error_code ec;
            if (r.code == 0 && fs::is_regular_file(tmp_frame, ec) && fs::file_size(tmp_frame, ec) > 0) {
                return tmp_frame;
            }
        }
        auto r0 = run_cmd({ff, "-y", "-i", image_path, "-an", "-frames:v", "1", tmp_frame}, "", false);
        std::error_code ec0;
        if (r0.code == 0 && fs::is_regular_file(tmp_frame, ec0) && fs::file_size(tmp_frame, ec0) > 0) {
            return tmp_frame;
        }
    }
    std::string mg = which_bin("magick");
    if (mg.empty()) mg = which_bin("convert");
    if (!mg.empty()) {
        auto r = run_cmd({mg, image_path + "[0]", tmp_frame}, "", false);
        std::error_code ec;
        if (r.code == 0 && fs::is_regular_file(tmp_frame, ec) && fs::file_size(tmp_frame, ec) > 0) {
            return tmp_frame;
        }
    }
    return image_path;
}

bool extract_hue_matugen(const std::string& image_path, double& out_h, double& out_s) {
    std::string mat = which_bin("matugen");
    if (mat.empty()) return false;
    std::string target = prepare_image_for_analysis(image_path);
    auto r = run_cmd({mat, "image", target, "-j", "hex"});
    if (r.code != 0 || r.out.empty()) return false;
    try {
        auto data = json::parse(r.out);
        std::string phex;
        if (data.contains("colors")) {
            const auto& cols = data["colors"];
            if (cols.contains("dark") && cols["dark"].contains("primary") && cols["dark"]["primary"].is_string()) {
                phex = cols["dark"]["primary"].get<std::string>();
            } else if (cols.contains("primary") && cols["primary"].contains("dark") && cols["primary"]["dark"].is_string()) {
                phex = cols["primary"]["dark"].get<std::string>();
            }
        }
        if (!phex.empty()) {
            HSV hsv = hex_to_hsv(phex);
            out_h = hsv.h;
            out_s = std::clamp(hsv.s, 0.25, 0.55);
            return true;
        }
    } catch (...) {}
    return false;
}

std::pair<double, double> extract_dominant_hue_magick(const std::string& image_path) {
    std::string mg = which_bin("magick");
    if (mg.empty()) mg = which_bin("convert");
    if (mg.empty()) return {144.0, 0.95};

    std::string target = prepare_image_for_analysis(image_path);
    auto r = run_cmd({mg, target + "[0]", "-resize", "120x120!", "-quantize", "sRGB", "-colors", "32", "-format", "%c", "histogram:info:-"});
    if (r.code != 0 || r.out.empty()) return {144.0, 0.95};

    struct Bucket { double weight = 0.0, h_sum = 0.0, max_s = 0.0; };
    std::array<Bucket, 12> buckets{};
    static const std::regex re(R"(^\s*(\d+):.*#([0-9A-Fa-f]{6}))");

    for (const auto& line : split_lines(r.out)) {
        std::smatch m;
        if (!std::regex_search(line, m, re)) continue;
        double count = std::stod(m[1].str());
        HSV hsv = hex_to_hsv("#" + m[2].str());
        if (hsv.v < 0.20 || hsv.s < 0.25) continue;

        double vibrancy = std::pow(hsv.s, 3.8) * std::pow(hsv.v, 1.5);
        double w = count * vibrancy;
        int idx = static_cast<int>(hsv.h / 30.0) % 12;
        buckets[idx].weight += w;
        buckets[idx].h_sum += hsv.h * w;
        buckets[idx].max_s = std::max(buckets[idx].max_s, hsv.s);
    }

    const Bucket* best = &buckets[0];
    for (const auto& b : buckets) {
        if (b.weight > best->weight) best = &b;
    }
    if (best->weight <= 0.0) return {212.0, 0.34};

    double avg_h = wrap_deg(best->h_sum / best->weight);
    double muted_s = std::clamp(best->max_s * 0.55, 0.26, 0.50);
    return {avg_h, muted_s};
}

using Palette = std::map<std::string, std::string>;

// Signature "Graphite Fjord" palette: grey-forward matte charcoal-slate surfaces
// paired with desaturated steel grey-blue focus and chalky mineral accents.
Palette palette_graphite_fjord(double& hue_num_out) {
    hue_num_out = 210.5;
    Palette p;
    p["bg_deep"]         = "#20242C";
    p["bg"]              = "#262A33";
    p["bg_alt"]          = "#2C313C";
    p["bg_highlight"]    = "#343A46";
    p["bg_visual"]       = "#3E4656";
    p["cursor_line"]     = "#2D323D";

    p["border"]          = "#4D5566";
    p["border_glow"]     = "#687E96";
    p["border_active_1"] = "#64788F";
    p["border_active_2"] = "#464F5E";
    p["border_inactive"] = "#323742";

    p["fg"]              = "#D4D8E0";
    p["fg_dim"]          = "#858B98";
    p["fg_bright"]       = "#E6EAF0";
    p["fg_dark"]         = "#1D2129";

    p["primary"]         = "#7392B2";
    p["secondary"]       = "#56697E";
    p["tertiary"]        = "#9E86B0";

    p["neon_green"]      = "#7392B2";
    p["emerald"]         = "#61778F";
    p["mint"]            = "#8CA68B";
    p["lime"]            = "#9E86B0";
    p["teal"]            = "#789FA9";
    p["cyan"]            = "#88A5C2";
    p["yellow"]          = "#C7B697";
    p["gold"]            = "#C2B08B";
    p["error"]           = "#B86E78";
    p["warning"]         = "#C9A675";
    p["comment"]         = "#676F7E";

    p["color0"]          = "#20242C";
    p["color1"]          = "#B86E78";
    p["color2"]          = "#8CA68B";
    p["color3"]          = "#C7B697";
    p["color4"]          = "#7392B2";
    p["color5"]          = "#9E86B0";
    p["color6"]          = "#789FA9";
    p["color7"]          = "#C5CAD4";
    p["color8"]          = "#5C6370";
    p["color9"]          = "#C77F89";
    p["color10"]         = "#9EB89D";
    p["color11"]         = "#D4C5A9";
    p["color12"]         = "#88A5C2";
    p["color13"]         = "#B099C2";
    p["color14"]         = "#8CB1BA";
    p["color15"]         = "#E6EAF0";
    return p;
}

Palette palette_from_hue_sat(double h, double s_base, double& hue_num_out) {
    hue_num_out = std::round(h * 100.0) / 100.0;
    // Keep surfaces anchored in cool/tinted matte slate grey (never pitch-black)
    double surf_s = std::clamp(s_base * 0.58, 0.10, 0.25);
    double acc_s  = std::clamp(s_base, 0.18, 0.52);

    Palette p;
    p["bg_deep"]         = hsv_to_hex(h, surf_s, 0.17);
    p["bg"]              = hsv_to_hex(h, surf_s, 0.20);
    p["bg_alt"]          = hsv_to_hex(h, surf_s, 0.235);
    p["bg_highlight"]    = hsv_to_hex(h, surf_s, 0.275);
    p["bg_visual"]       = hsv_to_hex(h, std::clamp(surf_s * 1.15, 0.14, 0.30), 0.34);
    p["cursor_line"]     = hsv_to_hex(h, surf_s, 0.24);

    p["border"]          = hsv_to_hex(h, std::clamp(surf_s * 1.05, 0.12, 0.26), 0.40);
    p["border_glow"]     = hsv_to_hex(h, std::clamp(acc_s * 0.85, 0.16, 0.42), 0.59);
    p["border_active_1"] = hsv_to_hex(h, std::clamp(acc_s * 0.82, 0.16, 0.40), 0.56);
    p["border_active_2"] = hsv_to_hex(h, std::clamp(surf_s * 1.05, 0.12, 0.25), 0.37);
    p["border_inactive"] = hsv_to_hex(h, surf_s, 0.26);

    p["fg"]              = hsv_to_hex(h, 0.05, 0.88);
    p["fg_dim"]          = hsv_to_hex(h, 0.12, 0.60);
    p["fg_bright"]       = hsv_to_hex(h, 0.04, 0.94);
    p["fg_dark"]         = hsv_to_hex(h, surf_s, 0.16);

    p["primary"]         = hsv_to_hex(h, acc_s, 0.71);
    p["secondary"]       = hsv_to_hex(h + 4.0, std::clamp(acc_s * 0.88, 0.16, 0.44), 0.50);
    p["tertiary"]        = "#9E86B0";

    p["neon_green"]      = hsv_to_hex(h, acc_s, 0.71);
    p["emerald"]         = hsv_to_hex(h + 4.0, std::clamp(acc_s * 0.85, 0.16, 0.42), 0.56);
    p["mint"]            = "#8CA68B";
    p["lime"]            = "#9E86B0";
    p["teal"]            = "#789FA9";
    p["cyan"]            = hsv_to_hex(h - 6.0, std::clamp(acc_s * 0.80, 0.16, 0.38), 0.76);
    p["yellow"]          = "#C7B697";
    p["gold"]            = "#C2B08B";
    p["error"]           = "#B86E78";
    p["warning"]         = "#C9A675";
    p["comment"]         = hsv_to_hex(h, 0.16, 0.49);

    p["color0"]          = p["bg_deep"];
    p["color1"]          = "#B86E78";
    p["color2"]          = "#8CA68B";
    p["color3"]          = "#C7B697";
    p["color4"]          = p["primary"];
    p["color5"]          = "#9E86B0";
    p["color6"]          = "#789FA9";
    p["color7"]          = hsv_to_hex(h, 0.07, 0.83);
    p["color8"]          = hsv_to_hex(h, 0.16, 0.44);
    p["color9"]          = "#C77F89";
    p["color10"]         = "#9EB89D";
    p["color11"]         = "#D4C5A9";
    p["color12"]         = p["cyan"];
    p["color13"]         = "#B099C2";
    p["color14"]         = "#8CB1BA";
    p["color15"]         = p["fg_bright"];
    return p;
}

std::string strip_hash(const std::string& s) {
    return (!s.empty() && s[0] == '#') ? s.substr(1) : s;
}

void write_hyprland(const fs::path& cfg, const Palette& p) {
    std::string c_prim = strip_hash(p.at("primary"));
    std::string c_sec = strip_hash(p.at("secondary"));
    std::string c_act1 = strip_hash(p.count("border_active_1") ? p.at("border_active_1") : p.at("primary"));
    std::string c_act2 = strip_hash(p.count("border_active_2") ? p.at("border_active_2") : p.at("secondary"));
    std::string c_inact = strip_hash(p.at("border_inactive"));
    std::ostringstream oss;
    oss << "-- ==============================================================================\n"
        << "-- HYPRLAND DYNAMIC COLORS (Auto-generated - Matte Slate Architecture)\n"
        << "-- ==============================================================================\n"
        << "return {\n"
        << "    primary         = \"" << c_prim << "\",\n"
        << "    secondary       = \"" << c_sec << "\",\n"
        << "    active_border_1 = \"rgba(" << c_act1 << "ee)\",\n"
        << "    active_border_2 = \"rgba(" << c_act2 << "ee)\",\n"
        << "    inactive_border = \"rgba(" << c_inact << "cc)\",\n"
        << "    shadow_active   = \"rgba(11141a66)\",\n"
        << "    shadow_inactive = \"rgba(0e111677)\",\n"
        << "}\n";
    write_file_direct(cfg / "hypr" / "colors.lua", oss.str());
}

void write_waybar(const fs::path& cfg, const Palette& p) {
    const std::string& bg_deep = p.count("bg_deep") ? p.at("bg_deep") : p.at("color0");
    const std::string& fg_dark = p.count("fg_dark") ? p.at("fg_dark") : bg_deep;
    std::ostringstream css;
    css << "/* ==============================================================================\n"
        << "   WAYBAR DYNAMIC COLORS (Matte Slate & Chalky Mineral Palette)\n"
        << "   ============================================================================== */\n"
        << "@define-color bg_main " << rgba_css(p.at("bg"), 0.94) << ";\n"
        << "@define-color bg_tooltip " << rgba_css(p.at("bg_alt"), 0.97) << ";\n"
        << "@define-color bg_workspaces " << rgba_css(bg_deep, 0.82) << ";\n"
        << "@define-color bg_window " << rgba_css(p.at("bg_highlight"), 0.45) << ";\n"
        << "@define-color bg_clock " << rgba_css(p.at("bg_highlight"), 0.55) << ";\n"
        << "@define-color bg_module " << rgba_css(p.at("bg_highlight"), 0.45) << ";\n"
        << "@define-color bg_hover " << rgba_css(p.at("bg_visual"), 0.72) << ";\n\n"
        << "@define-color border_subtle " << rgba_css(p.at("border"), 0.45) << ";\n"
        << "@define-color border_clock " << rgba_css(p.at("border"), 0.55) << ";\n"
        << "@define-color glow_active " << rgba_css(p.at("primary"), 0.40) << ";\n"
        << "@define-color glow_hover " << rgba_css(p.at("primary"), 0.22) << ";\n\n"
        << "@define-color fg_main " << p.at("fg") << ";\n"
        << "@define-color fg_dim " << p.at("fg_dim") << ";\n"
        << "@define-color fg_dark " << fg_dark << ";\n"
        << "@define-color primary " << p.at("primary") << ";\n"
        << "@define-color secondary " << p.at("secondary") << ";\n"
        << "@define-color tertiary " << p.at("tertiary") << ";\n"
        << "@define-color mint " << p.at("mint") << ";\n"
        << "@define-color lime " << p.at("yellow") << ";\n"
        << "@define-color sand " << p.at("yellow") << ";\n"
        << "@define-color heather " << p.at("tertiary") << ";\n"
        << "@define-color teal " << p.at("teal") << ";\n"
        << "@define-color error " << p.at("error") << ";\n";
    write_file_direct(cfg / "waybar" / "colors.css", css.str());

    fs::path cfg_path = cfg / "waybar" / "config.jsonc";
    if (fs::is_regular_file(cfg_path)) {
        std::string text = read_file_fast(cfg_path);
        text = std::regex_replace(text, std::regex(R"((\"months\":\s*\"<span color=')#[0-9A-Fa-f]{6}('>(?:<b>)?\{\}(?:</b>)?</span>\"))"), "$1" + p.at("primary") + "$2");
        text = std::regex_replace(text, std::regex(R"((\"days\":\s*\"<span color=')#[0-9A-Fa-f]{6}('>(?:<b>)?\{\}(?:</b>)?</span>\"))"), "$1" + p.at("fg") + "$2");
        text = std::regex_replace(text, std::regex(R"((\"weeks\":\s*\"<span color=')#[0-9A-Fa-f]{6}('>(?:<b>)?W\{\}(?:</b>)?</span>\"))"), "$1" + p.at("fg_dim") + "$2");
        text = std::regex_replace(text, std::regex(R"((\"weekdays\":\s*\"<span color=')#[0-9A-Fa-f]{6}('>(?:<b>)?\{\}(?:</b>)?</span>\"))"), "$1" + p.at("primary") + "$2");
        text = std::regex_replace(text, std::regex(R"((\"today\":\s*\"<span color=')#[0-9A-Fa-f]{6}(' background=')#[0-9A-Fa-f]{6}('><b>\{\}</b></span>\"))"), "$1" + fg_dark + "$2" + p.at("primary") + "$3");
        write_file_direct(cfg_path, text);
    }
}

void write_kitty(const fs::path& cfg, const Palette& p) {
    const std::string& bg_deep = p.count("bg_deep") ? p.at("bg_deep") : p.at("color0");
    const std::string& fg_dark = p.count("fg_dark") ? p.at("fg_dark") : bg_deep;
    std::ostringstream oss;
    oss << "# ==============================================================================\n"
        << "# KITTY DYNAMIC THEME (Matte Slate & Chalky Mineral Palette)\n"
        << "# ==============================================================================\n"
        << "foreground " << p.at("fg") << "\n"
        << "background " << p.at("bg") << "\n"
        << "cursor " << p.at("primary") << "\n"
        << "cursor_text_color " << fg_dark << "\n"
        << "selection_foreground " << p.at("fg_bright") << "\n"
        << "selection_background " << p.at("bg_visual") << "\n\n";
    for (int i = 0; i < 16; ++i) {
        oss << "color" << i << " " << p.at("color" + std::to_string(i)) << "\n";
    }
    oss << "\nactive_tab_foreground " << fg_dark << "\n"
        << "active_tab_background " << p.at("primary") << "\n"
        << "inactive_tab_foreground " << p.at("fg_dim") << "\n"
        << "inactive_tab_background " << p.at("bg") << "\n"
        << "tab_bar_background " << bg_deep << "\n";
    write_file_direct(cfg / "kitty" / "current-theme.conf", oss.str());
}

void write_yazi(const fs::path& cfg, const Palette& p) {
    std::ostringstream oss;
    oss << "# ==============================================================================\n"
        << "# YAZI DYNAMIC THEME (Auto-generated from Wallpaper - Yazi 26.x Schema)\n"
        << "# ==============================================================================\n\n"
        << "[mgr]\n"
        << "cwd = { fg = \"" << p.at("primary") << "\", bold = true }\n\n"
        << "find_keyword  = { fg = \"" << p.at("warning") << "\", bold = true, italic = true, underline = true }\n"
        << "find_position = { fg = \"" << p.at("teal") << "\", bg = \"reset\", bold = true, italic = true }\n\n"
        << "symlink_target = { fg = \"" << p.at("teal") << "\", italic = true }\n\n"
        << "marker_copied   = { fg = \"" << p.at("mint") << "\", bg = \"" << p.at("mint") << "\" }\n"
        << "marker_cut      = { fg = \"" << p.at("error") << "\", bg = \"" << p.at("error") << "\" }\n"
        << "marker_marked   = { fg = \"" << p.at("teal") << "\", bg = \"" << p.at("teal") << "\" }\n"
        << "marker_selected = { fg = \"" << p.at("primary") << "\", bg = \"" << p.at("primary") << "\" }\n"
        << "marker_symbol   = \"│\"\n\n"
        << "count_copied   = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("mint") << "\" }\n"
        << "count_cut      = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("error") << "\" }\n"
        << "count_selected = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("primary") << "\" }\n\n"
        << "border_symbol = \"│\"\n"
        << "border_style  = { fg = \"" << p.at("border") << "\" }\n\n"
        << "[tabs]\n"
        << "active    = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("primary") << "\", bold = true }\n"
        << "inactive  = { fg = \"" << p.at("fg_dim") << "\", bg = \"" << p.at("bg_highlight") << "\" }\n"
        << "sep_inner = { open = \"\", close = \"\" }\n"
        << "sep_outer = { open = \"\", close = \"\" }\n\n"
        << "[mode]\n"
        << "normal_main = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("primary") << "\", bold = true }\n"
        << "normal_alt  = { fg = \"" << p.at("primary") << "\", bg = \"" << p.at("bg_highlight") << "\" }\n\n"
        << "select_main = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("teal") << "\", bold = true }\n"
        << "select_alt  = { fg = \"" << p.at("teal") << "\", bg = \"" << p.at("bg_highlight") << "\" }\n\n"
        << "unset_main  = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("warning") << "\", bold = true }\n"
        << "unset_alt   = { fg = \"" << p.at("warning") << "\", bg = \"" << p.at("bg_highlight") << "\" }\n\n"
        << "[indicator]\n"
        << "parent  = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("secondary") << "\", bold = true }\n"
        << "current = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("primary") << "\", bold = true }\n"
        << "preview = { underline = true }\n"
        << "padding = { open = \" \", close = \" \" }\n\n"
        << "[status]\n"
        << "overall   = { bg = \"" << p.at("bg_alt") << "\" }\n"
        << "sep_left  = { open = \"\", close = \"\" }\n"
        << "sep_right = { open = \"\", close = \"\" }\n\n"
        << "perm_sep   = { fg = \"" << p.at("fg_dim") << "\" }\n"
        << "perm_type  = { fg = \"" << p.at("primary") << "\" }\n"
        << "perm_read  = { fg = \"" << p.at("yellow") << "\" }\n"
        << "perm_write = { fg = \"" << p.at("error") << "\" }\n"
        << "perm_exec  = { fg = \"" << p.at("teal") << "\" }\n\n"
        << "progress_label  = { fg = \"" << p.at("fg") << "\", bold = true }\n"
        << "progress_normal = { fg = \"" << p.at("primary") << "\", bg = \"" << p.at("bg_highlight") << "\" }\n"
        << "progress_error  = { fg = \"" << p.at("error") << "\", bg = \"" << p.at("bg_highlight") << "\" }\n\n"
        << "[which]\n"
        << "border          = { fg = \"" << p.at("primary") << "\" }\n"
        << "cols            = 3\n"
        << "mask            = { bg = \"" << p.at("bg_alt") << "\" }\n"
        << "cand            = { fg = \"" << p.at("primary") << "\", bold = true }\n"
        << "rest            = { fg = \"" << p.at("fg_dim") << "\" }\n"
        << "desc            = { fg = \"" << p.at("mint") << "\" }\n"
        << "separator       = \"  \"\n"
        << "separator_style = { fg = \"" << p.at("comment") << "\" }\n\n"
        << "[confirm]\n"
        << "border     = { fg = \"" << p.at("primary") << "\" }\n"
        << "title      = { fg = \"" << p.at("primary") << "\", bold = true }\n"
        << "body       = { fg = \"" << p.at("fg") << "\" }\n"
        << "list       = { fg = \"" << p.at("fg") << "\" }\n"
        << "btn_yes    = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("primary") << "\", bold = true }\n"
        << "btn_no     = { fg = \"" << p.at("fg") << "\", bg = \"" << p.at("bg_highlight") << "\" }\n"
        << "btn_labels = [ \"  [Y]es  \", \"  (N)o  \" ]\n\n"
        << "[spot]\n"
        << "border   = { fg = \"" << p.at("primary") << "\" }\n"
        << "title    = { fg = \"" << p.at("primary") << "\", bold = true }\n"
        << "tbl_col  = { fg = \"" << p.at("teal") << "\" }\n"
        << "tbl_cell = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("primary") << "\", bold = true }\n\n"
        << "[notify]\n"
        << "title_info  = { fg = \"" << p.at("primary") << "\" }\n"
        << "title_warn  = { fg = \"" << p.at("warning") << "\" }\n"
        << "title_error = { fg = \"" << p.at("error") << "\" }\n"
        << "icon_info   = \"\"\n"
        << "icon_warn   = \"\"\n"
        << "icon_error  = \"\"\n\n"
        << "[pick]\n"
        << "border   = { fg = \"" << p.at("primary") << "\" }\n"
        << "active   = { fg = \"" << p.at("primary") << "\", bold = true }\n"
        << "inactive = { fg = \"" << p.at("fg") << "\" }\n\n"
        << "[input]\n"
        << "border   = { fg = \"" << p.at("primary") << "\" }\n"
        << "title    = { fg = \"" << p.at("primary") << "\", bold = true }\n"
        << "value    = { fg = \"" << p.at("fg") << "\" }\n"
        << "selected = { reversed = true }\n\n"
        << "[cmp]\n"
        << "border       = { fg = \"" << p.at("primary") << "\" }\n"
        << "active       = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("primary") << "\", bold = true }\n"
        << "inactive     = { fg = \"" << p.at("fg") << "\" }\n"
        << "icon_file    = \"\"\n"
        << "icon_folder  = \"\"\n"
        << "icon_command = \"\"\n\n"
        << "[tasks]\n"
        << "border  = { fg = \"" << p.at("primary") << "\" }\n"
        << "title   = { fg = \"" << p.at("primary") << "\", bold = true }\n"
        << "hovered = { fg = \"" << p.at("primary") << "\", bold = true, underline = true }\n\n"
        << "[help]\n"
        << "border  = { fg = \"" << p.at("primary") << "\" }\n"
        << "chord   = { fg = \"" << p.at("primary") << "\", bold = true }\n"
        << "action  = { fg = \"" << p.at("fg") << "\" }\n"
        << "hovered = { fg = \"" << p.at("bg") << "\", bg = \"" << p.at("primary") << "\", bold = true }\n\n"
        << "[filetype]\n"
        << "rules = [\n"
        << "    { mime = \"**/image/*\", fg = \"" << p.at("teal") << "\" },\n"
        << "    { mime = \"**/{audio,video}/*\", fg = \"" << p.at("yellow") << "\" },\n"
        << "    { mime = \"**/application/{zip,rar,7z*,tar,gzip,xz,zstd,bzip*,lzma,compress,archive,cpio,arj,xar,ms-cab*}\", fg = \"" << p.at("warning") << "\" },\n"
        << "    { mime = \"**/application/{pdf,doc,rtf}\", fg = \"" << p.at("mint") << "\" },\n"
        << "    { mime = \"vfs/{absent,stale}\", fg = \"" << p.at("fg_dim") << "\" },\n"
        << "    { url = \"*\", is = \"orphan\", fg = \"" << p.at("error") << "\" },\n"
        << "    { url = \"*\", is = \"exec\", fg = \"" << p.at("primary") << "\", bold = true },\n"
        << "    { url = \"*/\", fg = \"" << p.at("primary") << "\", bold = true },\n"
        << "    { url = \"*\", fg = \"" << p.at("fg") << "\" },\n"
        << "]\n";
    write_file_direct(cfg / "yazi" / "theme.toml", oss.str());
}

void write_nvim(const fs::path& cfg, const Palette& p) {
    std::ostringstream oss;
    oss << "-- ==============================================================================\n"
        << "-- NEOVIM DYNAMIC PALETTE (Auto-generated from Wallpaper)\n"
        << "-- ==============================================================================\n"
        << "return {\n"
        << "  bg            = \"" << p.at("bg") << "\",\n"
        << "  bg_alt        = \"" << p.at("bg_alt") << "\",\n"
        << "  bg_highlight  = \"" << p.at("bg_highlight") << "\",\n"
        << "  bg_visual     = \"" << p.at("bg_visual") << "\",\n"
        << "  cursor_line   = \"" << p.at("cursor_line") << "\",\n"
        << "  border        = \"" << p.at("border") << "\",\n"
        << "  border_glow   = \"" << p.at("border_glow") << "\",\n\n"
        << "  fg            = \"" << p.at("fg") << "\",\n"
        << "  fg_dim        = \"" << p.at("fg_dim") << "\",\n"
        << "  fg_bright     = \"" << p.at("fg_bright") << "\",\n\n"
        << "  neon_green    = \"" << p.at("neon_green") << "\",\n"
        << "  emerald       = \"" << p.at("emerald") << "\",\n"
        << "  mint          = \"" << p.at("mint") << "\",\n"
        << "  lime          = \"" << p.at("lime") << "\",\n"
        << "  teal          = \"" << p.at("teal") << "\",\n"
        << "  cyan          = \"" << p.at("cyan") << "\",\n"
        << "  yellow        = \"" << p.at("yellow") << "\",\n"
        << "  gold          = \"" << p.at("gold") << "\",\n"
        << "  error         = \"" << p.at("error") << "\",\n"
        << "  warning       = \"" << p.at("warning") << "\",\n"
        << "  comment       = \"" << p.at("comment") << "\",\n"
        << "}\n";
    write_file_direct(cfg / "nvim" / "lua" / "config" / "palette.lua", oss.str());
}

void write_fuzzel(const fs::path& cfg, const Palette& p) {
    std::string bg = to_lower_str(strip_hash(p.at("bg")));
    std::string fg = to_lower_str(strip_hash(p.at("fg")));
    std::string fg_br = to_lower_str(strip_hash(p.at("fg_bright")));
    std::string prim = to_lower_str(strip_hash(p.at("primary")));
    std::string match_c = to_lower_str(strip_hash(p.at("cyan")));
    std::string sel_bg = to_lower_str(strip_hash(p.at("bg_visual")));
    std::string bord = to_lower_str(strip_hash(p.at("border")));
    std::string comm = to_lower_str(strip_hash(p.at("comment")));

    std::ostringstream oss;
    oss << "[colors]\n"
        << "# Matte Slate Palette (RRGGBBAA)\n"
        << "background=" << bg << "f5\n"
        << "text=" << fg << "ff\n"
        << "prompt=" << prim << "ff\n"
        << "placeholder=" << comm << "ff\n"
        << "input=" << fg << "ff\n"
        << "match=" << match_c << "ff\n"
        << "selection=" << sel_bg << "ff\n"
        << "selection-text=" << fg_br << "ff\n"
        << "selection-match=" << match_c << "ff\n"
        << "counter=" << comm << "cc\n"
        << "border=" << bord << "ff\n";
    std::string block = oss.str();
    write_file_direct(cfg / "fuzzel" / "colors.ini", block);

    fs::path f_ini = cfg / "fuzzel" / "fuzzel.ini";
    if (fs::is_regular_file(f_ini)) {
        std::string txt = read_file_fast(f_ini);
        auto idx = txt.find("[colors]");
        if (idx != std::string::npos) {
            std::string head = trim(txt.substr(0, idx));
            write_file_direct(f_ini, head + "\n\n" + block);
        }
    }
}

void write_mako(const fs::path& cfg, const Palette& p) {
    std::string bg = to_upper_str(strip_hash(p.at("bg")));
    std::string fg = to_upper_str(strip_hash(p.at("fg")));
    std::string bord = to_upper_str(strip_hash(p.at("border_glow")));
    std::string prim = to_upper_str(strip_hash(p.at("primary")));
    std::string err = to_upper_str(strip_hash(p.at("error")));

    std::ostringstream oss;
    oss << "# ==============================================================================\n"
        << "# MAKO NOTIFICATIONS - SHARP MATTE SLATE (Auto-generated)\n"
        << "# ==============================================================================\n\n"
        << "font=JetBrainsMono Nerd Font 10.5\n"
        << "width=340\n"
        << "height=120\n"
        << "margin=10\n"
        << "padding=12,16\n"
        << "border-size=1\n"
        << "border-radius=0\n"
        << "icons=1\n"
        << "max-icon-size=32\n"
        << "default-timeout=4500\n"
        << "anchor=top-right\n"
        << "max-visible=4\n"
        << "layer=overlay\n\n"
        << "background-color=#" << bg << "F5\n"
        << "text-color=#" << fg << "\n"
        << "border-color=#" << bord << "\n"
        << "progress-color=over #" << prim << "33\n\n"
        << "[urgency=high]\n"
        << "border-color=#" << err << "\n"
        << "default-timeout=0\n";
    write_file_direct(cfg / "mako" / "config", oss.str());
}

void write_gtk(const fs::path& cfg, const Palette& p) {
    const std::string& bg_deep = p.count("bg_deep") ? p.at("bg_deep") : p.at("color0");
    const std::string& fg_dark = p.count("fg_dark") ? p.at("fg_dark") : bg_deep;
    std::ostringstream oss;
    oss << "@define-color accent_color " << p.at("primary") << ";\n"
        << "@define-color accent_fg_color " << fg_dark << ";\n"
        << "@define-color accent_bg_color " << p.at("primary") << ";\n"
        << "@define-color window_bg_color " << p.at("bg") << ";\n"
        << "@define-color window_fg_color " << p.at("fg") << ";\n"
        << "@define-color headerbar_bg_color " << bg_deep << ";\n"
        << "@define-color headerbar_fg_color " << p.at("fg") << ";\n"
        << "@define-color popover_bg_color " << p.at("bg_alt") << ";\n"
        << "@define-color popover_fg_color " << p.at("fg") << ";\n"
        << "@define-color view_bg_color " << p.at("bg") << ";\n"
        << "@define-color view_fg_color " << p.at("fg") << ";\n"
        << "@define-color card_bg_color " << p.at("bg_alt") << ";\n"
        << "@define-color card_fg_color " << p.at("fg") << ";\n"
        << "@define-color sidebar_bg_color " << bg_deep << ";\n"
        << "@define-color sidebar_fg_color @window_fg_color;\n"
        << "@define-color sidebar_border_color " << p.at("border_inactive") << ";\n"
        << "@define-color sidebar_backdrop_color " << bg_deep << ";\n"
        << "@define-color theme_selected_bg_color alpha(@accent_color, 0.18);\n"
        << "@define-color theme_selected_fg_color @accent_color;\n\n"
        << "@import \"thunar.css\";\n";
    std::string gtk_css = oss.str();

    for (const char* ver : {"gtk-3.0", "gtk-4.0"}) {
        fs::path gdir = cfg / ver;
        write_file_direct(gdir / "gtk.css", gtk_css);
        fs::path thunar_path = gdir / "thunar.css";
        if (fs::is_regular_file(thunar_path)) {
            std::string tt = read_file_fast(thunar_path);
            tt = std::regex_replace(tt, std::regex("#6cdd83", std::regex::icase), "@accent_color");
            tt = std::regex_replace(tt, std::regex("#020503", std::regex::icase), "@window_bg_color");
            tt = std::regex_replace(tt, std::regex("#050805", std::regex::icase), "@headerbar_bg_color");
            tt = std::regex_replace(tt, std::regex("#dee4da", std::regex::icase), "@window_fg_color");
            write_file_direct(thunar_path, tt);
        }
    }
}

void write_btop_and_cava(const fs::path& cfg, const Palette& p) {
    std::ostringstream bt;
    bt << "# Dynamic Wallpaper Theme for btop\n"
       << "theme[main_bg]=\"" << p.at("bg") << "\"\n"
       << "theme[main_fg]=\"" << p.at("fg") << "\"\n"
       << "theme[title]=\"" << p.at("primary") << "\"\n"
       << "theme[hi_fg]=\"" << p.at("primary") << "\"\n"
       << "theme[selected_bg]=\"" << p.at("bg_visual") << "\"\n"
       << "theme[selected_fg]=\"" << p.at("fg_bright") << "\"\n"
       << "theme[inactive_fg]=\"" << p.at("fg_dim") << "\"\n"
       << "theme[proc_misc]=\"" << p.at("teal") << "\"\n"
       << "theme[cpu_box]=\"" << p.at("border") << "\"\n"
       << "theme[mem_box]=\"" << p.at("border") << "\"\n"
       << "theme[net_box]=\"" << p.at("border") << "\"\n"
       << "theme[proc_box]=\"" << p.at("border") << "\"\n"
       << "theme[div_line]=\"" << p.at("bg_highlight") << "\"\n"
       << "theme[temp_start]=\"" << p.at("mint") << "\"\n"
       << "theme[temp_mid]=\"" << p.at("warning") << "\"\n"
       << "theme[temp_end]=\"" << p.at("error") << "\"\n"
       << "theme[cpu_start]=\"" << p.at("secondary") << "\"\n"
       << "theme[cpu_mid]=\"" << p.at("teal") << "\"\n"
       << "theme[cpu_end]=\"" << p.at("primary") << "\"\n"
       << "theme[free_start]=\"" << p.at("secondary") << "\"\n"
       << "theme[free_mid]=\"" << p.at("mint") << "\"\n"
       << "theme[free_end]=\"" << p.at("primary") << "\"\n"
       << "theme[cached_start]=\"" << p.at("secondary") << "\"\n"
       << "theme[cached_mid]=\"" << p.at("teal") << "\"\n"
       << "theme[cached_end]=\"" << p.at("primary") << "\"\n"
       << "theme[available_start]=\"" << p.at("secondary") << "\"\n"
       << "theme[available_mid]=\"" << p.at("mint") << "\"\n"
       << "theme[available_end]=\"" << p.at("primary") << "\"\n"
       << "theme[used_start]=\"" << p.at("secondary") << "\"\n"
       << "theme[used_mid]=\"" << p.at("teal") << "\"\n"
       << "theme[used_end]=\"" << p.at("primary") << "\"\n"
       << "theme[download_start]=\"" << p.at("secondary") << "\"\n"
       << "theme[download_mid]=\"" << p.at("teal") << "\"\n"
       << "theme[download_end]=\"" << p.at("primary") << "\"\n"
       << "theme[upload_start]=\"" << p.at("secondary") << "\"\n"
       << "theme[upload_mid]=\"" << p.at("mint") << "\"\n"
       << "theme[upload_end]=\"" << p.at("primary") << "\"\n";
    write_file_direct(cfg / "btop" / "themes" / "dynamic.theme", bt.str());

    fs::path btop_conf = cfg / "btop" / "btop.conf";
    if (fs::is_regular_file(btop_conf)) {
        std::string btxt = read_file_fast(btop_conf);
        btxt = std::regex_replace(btxt, std::regex(R"(color_theme\s*=\s*\"[^\"]*\")"), "color_theme = \"dynamic\"");
        write_file_direct(btop_conf, btxt);
    }

    fs::path cava_conf = cfg / "cava" / "config";
    if (fs::is_regular_file(cava_conf)) {
        std::string ctxt = read_file_fast(cava_conf);
        const std::string grads[8] = {
            p.at("border"), p.at("secondary"), p.at("emerald"), p.at("teal"),
            p.at("primary"), p.at("cyan"), p.at("mint"), p.at("color7"),
        };
        for (int i = 0; i < 8; ++i) {
            std::string idx = std::to_string(i + 1);
            ctxt = std::regex_replace(
                ctxt,
                std::regex("gradient_color_" + idx + R"(\s*=\s*'#[0-9A-Fa-f]{6}')"),
                "gradient_color_" + idx + " = '" + to_lower_str(grads[i]) + "'"
            );
        }
        write_file_direct(cava_conf, ctxt);
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: palette_gen <path_to_wallpaper> | --slate | --color <#HEX>\n";
        return 1;
    }

    double hue_num = 210.5;
    Palette pal;
    std::string source_desc;

    std::string_view arg1(argv[1]);
    if (arg1 == "--slate" || (arg1 == "--color" && argc >= 3 && to_lower_str(argv[2]) == "slate")) {
        pal = palette_graphite_fjord(hue_num);
        source_desc = "Graphite Fjord (Grey-Blue Slate)";
    } else if (arg1 == "--color" && argc >= 3) {
        std::string c = argv[2];
        if (!c.empty() && c[0] != '#') c = "#" + c;
        if (to_upper_str(c) == "#7392B2") {
            pal = palette_graphite_fjord(hue_num);
            source_desc = "Graphite Fjord (" + c + ")";
        } else {
            HSV hsv = hex_to_hsv(c);
            double sb = std::clamp(hsv.s > 0.04 ? hsv.s : 0.28, 0.18, 0.55);
            pal = palette_from_hue_sat(hsv.h, sb, hue_num);
            source_desc = "Color " + c;
        }
    } else {
        std::string wp = argv[1];
        if (!fs::is_regular_file(wp)) {
            std::cerr << "Error: Wallpaper file not found: " << wp << "\n";
            return 1;
        }
        double h = 210.5, sb = 0.35;
        if (!extract_hue_matugen(wp, h, sb)) {
            auto [mh, ms] = extract_dominant_hue_magick(wp);
            h = mh;
            sb = ms;
        }
        pal = palette_from_hue_sat(h, sb, hue_num);
        source_desc = fs::path(wp).filename().string();
    }

    fs::path cfg = xdg_config_home();
    fs::path cache = xdg_cache_home();
    json j;
    j["hue"] = hue_num;
    for (const auto& [k, v] : pal) j[k] = v;
    write_file_atomic(cache / "wal_palette.json", j.dump(2));

    write_hyprland(cfg, pal);
    write_waybar(cfg, pal);
    write_kitty(cfg, pal);
    write_yazi(cfg, pal);
    write_nvim(cfg, pal);
    write_fuzzel(cfg, pal);
    write_mako(cfg, pal);
    write_gtk(cfg, pal);
    write_btop_and_cava(cfg, pal);

    std::cout << "[palette_gen] Generated dynamic theme from " << source_desc
              << " (Primary: " << pal["primary"] << ", Secondary: " << pal["secondary"]
              << ", Hue: " << hue_num << "°)\n";
    return 0;
}
