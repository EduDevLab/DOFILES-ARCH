#pragma once
// ==============================================================================
// telemetry.hpp - System telemetry (CPU/RAM/battery), audio/brightness, clips
// ==============================================================================

#include "core.hpp"

namespace island {

struct SysTelemetry {
    int cpu_pct = 0;
    int mem_pct = 0;
    std::string mem_str = "0.0/0G";
    int bat_pct = -1;
    bool bat_charging = false;
};

SysTelemetry read_sys_telemetry_fast();

bool localsend_is_running();
void launch_localsend(const std::vector<std::string>& files = {});

struct HwState {
    int vol = 0;
    bool muted = false;
    int bright = -1;
    std::string power_profile = "balanced";
};

HwState get_audio_brightness_state();

using ClipItem = std::pair<std::string, std::string>;
std::vector<ClipItem> get_cliphist_recent(size_t limit = 3);

} // namespace island
