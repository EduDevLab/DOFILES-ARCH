// ==============================================================================
// pomodoro.cpp - Native C++20 Pomodoro Timer for Hyprland + Island + Fuzzel
// Atomic flock() state in ~/.cache/pomodoro_state.json (<1ms execution).
// ==============================================================================

#include "common.hpp"
#include <chrono>
#include <nlohmann/json.hpp>
#include <regex>
#include <sys/file.h>

using namespace hypr;
using json = nlohmann::json;

namespace {

struct PomoState {
    std::string status = "idle";   // "idle" | "running" | "paused"
    std::string phase = "work";    // "work" | "short_break" | "long_break"
    int work_min = 25;
    int short_break_min = 5;
    int long_break_min = 15;
    int long_break_every = 4;
    int sessions = 0;
    double end_time = 0.0;
    int remaining = 25 * 60;
};

double now_epoch() {
    using namespace std::chrono;
    return duration<double>(system_clock::now().time_since_epoch()).count();
}

fs::path state_file_path() { return xdg_cache_home() / "pomodoro_state.json"; }
fs::path lock_file_path() { return xdg_cache_home() / "pomodoro_state.lock"; }

int phase_duration(const PomoState& st, const std::string& ph = "") {
    const std::string& p = ph.empty() ? st.phase : ph;
    if (p == "short_break") return st.short_break_min * 60;
    if (p == "long_break") return st.long_break_min * 60;
    return st.work_min * 60;
}

std::string phase_label(const std::string& ph) {
    if (ph == "short_break") return "Descanso corto";
    if (ph == "long_break") return "Descanso largo";
    return "Enfoque";
}

std::string format_mmss(double seconds) {
    int secs = std::max(0, static_cast<int>(std::lround(seconds)));
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", secs / 60, secs % 60);
    return buf;
}

PomoState load_state() {
    PomoState st;
    fs::path p = state_file_path();
    if (!fs::is_regular_file(p)) return st;
    try {
        auto j = json::parse(read_file_fast(p));
        if (j.is_object()) {
            st.status = j.value("status", st.status);
            st.phase = j.value("phase", st.phase);
            st.work_min = std::max(1, j.value("work_min", st.work_min));
            st.short_break_min = std::max(1, j.value("short_break_min", st.short_break_min));
            st.long_break_min = std::max(1, j.value("long_break_min", st.long_break_min));
            st.long_break_every = std::max(1, j.value("long_break_every", st.long_break_every));
            st.sessions = std::max(0, j.value("sessions", st.sessions));
            st.end_time = j.value("end_time", st.end_time);
            st.remaining = j.value("remaining", st.remaining);
        }
    } catch (...) {}
    return st;
}

void save_state(const PomoState& st) {
    json j = {
        {"status", st.status},
        {"phase", st.phase},
        {"work_min", st.work_min},
        {"short_break_min", st.short_break_min},
        {"long_break_min", st.long_break_min},
        {"long_break_every", st.long_break_every},
        {"sessions", st.sessions},
        {"end_time", st.end_time},
        {"remaining", st.remaining},
    };
    write_file_atomic(state_file_path(), j.dump(2));
}

void refresh_waybar() {
    if (has_bin("pkill")) {
        run_cmd({"pkill", "-RTMIN+8", "-x", "waybar"}, "", false);
    }
}

std::string get_theme_primary_hex() {
    fs::path c = xdg_config_home() / "hypr" / "colors.lua";
    if (fs::is_regular_file(c)) {
        static const std::regex re(R"(primary\s*=\s*\"([0-9A-Fa-f]{6})\")");
        std::string txt = read_file_fast(c);
        std::smatch m;
        if (std::regex_search(txt, m, re)) return m[1].str();
    }
    return "7392B2";
}

void notify(const std::string& title, const std::string& body, const std::string& urgency = "normal", bool play_sound = false) {
    if (has_bin("notify-send")) {
        spawn_detached({"notify-send", "-u", urgency, "-a", "Pomodoro", title, body});
    }
    const char* sig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (sig && *sig && has_bin("hyprctl")) {
        std::string col = get_theme_primary_hex();
        spawn_detached({"hyprctl", "notify", "2", "3500", "rgb(" + col + ")", title + ": " + body});
    }
    if (play_sound) {
        const std::string sound = "/usr/share/sounds/freedesktop/stereo/complete.oga";
        if (fs::is_regular_file(sound)) {
            std::string player = which_bin("pw-play");
            if (player.empty()) player = which_bin("paplay");
            if (!player.empty()) spawn_detached({player, sound});
        }
    }
}

bool advance_if_finished(PomoState& st, double now) {
    if (st.status != "running") return false;
    if (st.end_time - now > 0.0) return false;

    if (st.phase == "work") {
        st.sessions += 1;
        int every = std::max(1, st.long_break_every);
        std::string next_phase;
        std::string msg;
        if (st.sessions % every == 0) {
            next_phase = "long_break";
            msg = "Sesión #" + std::to_string(st.sessions) + " completada. Descanso largo de " + std::to_string(st.long_break_min) + " min.";
        } else {
            next_phase = "short_break";
            msg = "Sesión #" + std::to_string(st.sessions) + " completada. Descanso corto de " + std::to_string(st.short_break_min) + " min.";
        }
        st.phase = next_phase;
        int dur = phase_duration(st, next_phase);
        st.remaining = dur;
        st.end_time = now + dur;
        st.status = "running";
        notify("Pomodoro completado", msg, "normal", true);
    } else {
        st.phase = "work";
        int dur = phase_duration(st, "work");
        st.remaining = dur;
        st.end_time = 0.0;
        st.status = "paused";
        notify("Descanso terminado",
               "Listo para otro Pomodoro de " + std::to_string(st.work_min) + " min. Haz clic o pulsa SUPER+ALT+P.",
               "normal", true);
    }
    return true;
}

class FileLock {
    int fd_ = -1;
public:
    FileLock() {
        std::error_code ec;
        fs::create_directories(xdg_cache_home(), ec);
        fd_ = ::open(lock_file_path().c_str(), O_CREAT | O_RDWR, 0644);
        if (fd_ >= 0) ::flock(fd_, LOCK_EX);
    }
    ~FileLock() {
        if (fd_ >= 0) {
            ::flock(fd_, LOCK_UN);
            ::close(fd_);
        }
    }
};

void cmd_status() {
    FileLock lk;
    double now = now_epoch();
    PomoState st = load_state();
    if (advance_if_finished(st, now)) save_state(st);

    std::string preset_str = std::to_string(st.work_min) + "/" + std::to_string(st.short_break_min) + "/" + std::to_string(st.long_break_min) + "m";
    std::string text, css_class, state_desc;
    if (st.status == "running") {
        double rem = std::max(0.0, st.end_time - now);
        std::string t_str = format_mmss(rem);
        if (st.phase == "work") {
            text = "󰔟 " + t_str;
            css_class = "work";
        } else {
            text = "󰅶 " + t_str;
            css_class = "break";
        }
        state_desc = phase_label(st.phase) + " (activo)";
    } else if (st.status == "paused") {
        text = "󰏤 " + format_mmss(st.remaining);
        css_class = "paused";
        state_desc = phase_label(st.phase) + " (en pausa)";
    } else {
        text = "󰔟";
        css_class = "idle";
        state_desc = "Inactivo";
    }

    std::string tooltip = "Pomodoro · " + state_desc + "\nPreset: " + preset_str +
                          "  |  Sesiones: " + std::to_string(st.sessions) +
                          "\n\nClic izq: Iniciar / Pausar\nClic der: Menú Fuzzel\nClic medio: Reiniciar";
    json payload = {{"text", text}, {"tooltip", tooltip}, {"class", css_class}, {"alt", css_class}};
    std::cout << payload.dump() << "\n";
}

void cmd_toggle() {
    FileLock lk;
    double now = now_epoch();
    PomoState st = load_state();
    advance_if_finished(st, now);

    if (st.status == "running") {
        st.remaining = std::max(1, static_cast<int>(std::lround(st.end_time - now)));
        st.end_time = 0.0;
        st.status = "paused";
        save_state(st);
        notify("Pomodoro en pausa", phase_label(st.phase) + ": " + format_mmss(st.remaining), "low");
    } else if (st.status == "paused") {
        int rem = st.remaining > 0 ? st.remaining : phase_duration(st);
        st.end_time = now + rem;
        st.status = "running";
        save_state(st);
        notify("Pomodoro reanudado", phase_label(st.phase) + ": " + format_mmss(rem), "low");
    } else {
        st.phase = "work";
        int dur = phase_duration(st, "work");
        st.remaining = dur;
        st.end_time = now + dur;
        st.status = "running";
        save_state(st);
        notify("Pomodoro iniciado", "Enfoque: " + std::to_string(st.work_min) + " min", "low");
    }
    refresh_waybar();
}

void cmd_reset() {
    FileLock lk;
    PomoState st = load_state();
    st.phase = "work";
    st.remaining = phase_duration(st, "work");
    st.end_time = 0.0;
    st.status = "idle";
    save_state(st);
    notify("Pomodoro reiniciado", "Listo (" + std::to_string(st.work_min) + " min)", "low");
    refresh_waybar();
}

void cmd_stop() {
    FileLock lk;
    PomoState st = load_state();
    st.status = "idle";
    st.phase = "work";
    st.remaining = phase_duration(st, "work");
    st.end_time = 0.0;
    save_state(st);
    refresh_waybar();
}

void cmd_skip() {
    FileLock lk;
    double now = now_epoch();
    PomoState st = load_state();
    std::string next_phase = (st.phase == "work") ? "short_break" : "work";
    int dur = phase_duration(st, next_phase);
    st.phase = next_phase;
    st.remaining = dur;
    st.end_time = now + dur;
    st.status = "running";
    save_state(st);
    notify("Fase cambiada", phase_label(next_phase) + ": " + format_mmss(dur), "low");
    refresh_waybar();
}

void cmd_reset_sessions() {
    FileLock lk;
    PomoState st = load_state();
    st.sessions = 0;
    save_state(st);
    notify("Pomodoro", "Contador de sesiones reiniciado a 0", "low");
    refresh_waybar();
}

void cmd_preset(int w, int s, int l) {
    FileLock lk;
    double now = now_epoch();
    PomoState st = load_state();
    st.work_min = std::max(1, w);
    st.short_break_min = std::max(1, s);
    st.long_break_min = std::max(1, l);
    st.phase = "work";
    int dur = st.work_min * 60;
    st.remaining = dur;
    st.status = "running";
    st.end_time = now + dur;
    save_state(st);
    notify("Preset Pomodoro", "Modo " + std::to_string(st.work_min) + "/" + std::to_string(st.short_break_min) + "/" + std::to_string(st.long_break_min) + " min iniciado", "low");
    refresh_waybar();
}

void cmd_menu() {
    if (!has_bin("fuzzel")) {
        cmd_toggle();
        return;
    }
    PomoState st = load_state();
    std::string toggle_item;
    if (st.status == "running") toggle_item = "󰏤 Pausar temporizador";
    else if (st.status == "paused") toggle_item = "󰐊 Reanudar temporizador";
    else toggle_item = "󰐊 Iniciar Pomodoro (" + std::to_string(st.work_min) + " min)";

    std::vector<std::string> opts = {
        toggle_item,
        "󰒭 Saltar fase (Enfoque ⇄ Descanso)",
        "󰜉 Reiniciar temporizador",
        "󰔟 Modo Clásico (25 / 5 / 15 min)",
        "󰔟 Modo Deep Work (50 / 10 / 20 min)",
        "󰔟 Modo Sprint (15 / 3 / 10 min)",
        "󰑐 Reiniciar sesiones (" + std::to_string(st.sessions) + " completadas)",
        "󰅖 Detener (Inactivo)",
    };
    std::string choice = fuzzel_pick("󰔟 Pomodoro: ", opts, 42, static_cast<int>(opts.size()));
    if (choice.empty()) return;

    if (choice.rfind("󰏤", 0) == 0 || choice.rfind("󰐊", 0) == 0) cmd_toggle();
    else if (choice.find("Saltar fase") != std::string::npos) cmd_skip();
    else if (choice.find("Reiniciar temporizador") != std::string::npos) cmd_reset();
    else if (choice.find("Clásico") != std::string::npos) cmd_preset(25, 5, 15);
    else if (choice.find("Deep Work") != std::string::npos) cmd_preset(50, 10, 20);
    else if (choice.find("Sprint") != std::string::npos) cmd_preset(15, 3, 10);
    else if (choice.find("Reiniciar sesiones") != std::string::npos) cmd_reset_sessions();
    else if (choice.find("Detener") != std::string::npos) cmd_stop();
}

} // namespace

int main(int argc, char** argv) {
    std::string cmd = (argc > 1) ? argv[1] : "status";
    if (cmd == "menu") cmd_menu();
    else if (cmd == "status") cmd_status();
    else if (cmd == "toggle") cmd_toggle();
    else if (cmd == "reset") cmd_reset();
    else if (cmd == "stop") cmd_stop();
    else if (cmd == "skip") cmd_skip();
    else if (cmd == "reset-sessions") cmd_reset_sessions();
    else if (cmd == "preset" && argc >= 5) {
        cmd_preset(std::atoi(argv[2]), std::atoi(argv[3]), std::atoi(argv[4]));
    } else {
        std::cerr << "Unknown command: " << cmd << "\n";
        return 1;
    }
    return 0;
}
