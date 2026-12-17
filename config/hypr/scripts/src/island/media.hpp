#pragma once
// ==============================================================================
// media.hpp - MPRIS / playerctl media state & Pomodoro state helpers
// ==============================================================================

#include "core.hpp"

namespace island {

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

hypr::CmdResult playerctl_cmd(const std::vector<std::string>& args, const std::string& player = "");
std::string pick_active_player();
MediaState get_media_state();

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

void run_pomodoro_cmd(const std::vector<std::string>& args);
PomoState read_pomodoro_fast();

} // namespace island
