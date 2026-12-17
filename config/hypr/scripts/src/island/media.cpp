// ==============================================================================
// media.cpp - MPRIS / playerctl & Pomodoro helpers
// ==============================================================================

#include "media.hpp"

namespace island {

hypr::CmdResult playerctl_cmd(const std::vector<std::string>& args, const std::string& player) {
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

} // namespace island
