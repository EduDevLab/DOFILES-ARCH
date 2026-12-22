// ==============================================================================
// telemetry.cpp - Zero-subprocess system telemetry, audio/brightness & clipboard
// ==============================================================================

#include "telemetry.hpp"

namespace island {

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

void launch_localsend(const std::vector<std::string>& files) {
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
    if (hypr::has_bin("powerprofilesctl")) {
        auto res = hypr::run_cmd({"powerprofilesctl", "get"});
        if (res.code == 0) {
            std::string prof = hypr::trim(res.out);
            if (prof == "performance" || prof == "balanced" || prof == "power-saver") {
                hw.power_profile = prof;
            }
        }
    }
    return hw;
}

using ClipItem = std::pair<std::string, std::string>;

std::vector<ClipItem> get_cliphist_recent(size_t limit) {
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

} // namespace island
