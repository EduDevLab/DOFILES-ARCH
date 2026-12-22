// ==============================================================================
// power-mode.cpp - Native C++20 Power Profile Switcher & Battery Alert Daemon
// Supports: performance (Máximo), balanced (Medio), power-saver (Ahorro)
// Daemon monitors /sys/class/power_supply/BAT* with zero subprocesses:
//   - Low battery alert at <= 25% while discharging
//   - Charge limit reminder at >= 79% (approaching 80%) while charging
// ==============================================================================

#include "common.hpp"
#include <chrono>
#include <csignal>
#include <nlohmann/json.hpp>
#include <regex>
#include <sys/file.h>
#include <thread>

using namespace hypr;
using json = nlohmann::json;

namespace {

volatile sig_atomic_t g_stop = 0;

void handle_signal(int) {
    g_stop = 1;
}

struct ProfileMeta {
    const char* id;
    const char* label;
    const char* icon;
    const char* short_tag;
};

constexpr std::array<ProfileMeta, 3> PROFILES = {{
    {"performance", "Máximo", "󰓅", "MAX"},
    {"balanced",    "Medio",  "󰾅", "MED"},
    {"power-saver", "Ahorro", "󰌪", "ECO"},
}};

const ProfileMeta& meta_for(std::string_view id) {
    for (const auto& p : PROFILES) {
        if (id == p.id) return p;
    }
    return PROFILES[1]; // balanced
}

std::string to_lower_trim(std::string_view sv) {
    std::string s = trim(sv);
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string canonical_profile(std::string_view raw) {
    std::string s = to_lower_trim(raw);
    if (s == "performance" || s == "maximo" || s == "máximo" || s == "max") {
        return "performance";
    }
    if (s == "balanced" || s == "medio" || s == "balanceado" || s == "med") {
        return "balanced";
    }
    if (s == "power-saver" || s == "ahorro" || s == "saver" || s == "eco" || s == "powersaver") {
        return "power-saver";
    }
    return {};
}

std::string get_profile() {
    if (!has_bin("powerprofilesctl")) return "balanced";
    auto res = run_cmd({"powerprofilesctl", "get"});
    if (res.code == 0) {
        std::string c = canonical_profile(res.out);
        if (!c.empty()) return c;
    }
    return "balanced";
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

void play_sound(const std::string& preferred) {
    std::string path = preferred;
    if (!fs::is_regular_file(path)) {
        path = "/usr/share/sounds/freedesktop/stereo/complete.oga";
    }
    if (!fs::is_regular_file(path)) return;
    std::string player = which_bin("pw-play");
    if (player.empty()) player = which_bin("paplay");
    if (!player.empty()) {
        spawn_detached({player, path});
    }
}

void notify_desktop(const std::string& app,
                    const std::string& title,
                    const std::string& body,
                    const std::string& urgency,
                    const std::string& icon,
                    int hypr_icon,
                    int hypr_ms,
                    const std::string& hex_rgb,
                    const std::string& sound_path = {}) {
    if (has_bin("notify-send")) {
        std::vector<std::string> args = {"notify-send", "-u", urgency, "-a", app};
        if (!icon.empty()) {
            args.push_back("-i");
            args.push_back(icon);
        }
        args.push_back(title);
        args.push_back(body);
        spawn_detached(args);
    }
    const char* sig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (sig && *sig && has_bin("hyprctl")) {
        std::string msg = body.empty() ? title : (title + ": " + body);
        spawn_detached({"hyprctl", "notify",
                        std::to_string(hypr_icon),
                        std::to_string(hypr_ms),
                        "rgb(" + hex_rgb + ")",
                        msg});
    }
    if (!sound_path.empty()) {
        play_sound(sound_path);
    }
}

void refresh_waybar() {
    if (has_bin("pkill")) {
        run_cmd({"pkill", "-RTMIN+9", "-x", "waybar"}, "", false);
    }
}

int cmd_set(std::string_view raw_prof, bool quiet) {
    std::string canon = canonical_profile(raw_prof);
    if (canon.empty()) {
        std::cerr << "Perfil invalido: " << raw_prof << "\n"
                  << "Usa: performance (maximo) | balanced (medio) | power-saver (ahorro)\n";
        return 1;
    }
    if (!has_bin("powerprofilesctl")) {
        std::cerr << "powerprofilesctl no esta disponible.\n";
        return 1;
    }
    auto res = run_cmd({"powerprofilesctl", "set", canon});
    if (res.code != 0) {
        std::cerr << "No se pudo cambiar el perfil de energia a " << canon << ".\n";
        return 1;
    }
    refresh_waybar();
    if (!quiet) {
        const auto& m = meta_for(canon);
        std::string title = std::string(m.icon) + "  Energía: " + m.label;
        notify_desktop("Energía", title, "", "low", "power-profile-" + canon + "-symbolic",
                       2, 2200, get_theme_primary_hex());
    }
    return 0;
}

int cmd_cycle(bool quiet) {
    std::string cur = get_profile();
    std::string next = "balanced";
    if (cur == "power-saver") next = "balanced";
    else if (cur == "balanced") next = "performance";
    else next = "power-saver";
    return cmd_set(next, quiet);
}

int cmd_menu() {
    if (!has_bin("fuzzel")) {
        std::cerr << "fuzzel no esta disponible.\n";
        return 1;
    }
    std::string cur = get_profile();
    std::ostringstream input;
    for (const auto& p : PROFILES) {
        const char* mark = (cur == p.id) ? "●" : "○";
        input << mark << "  " << p.icon << "  " << p.label << "  (" << p.short_tag << ")\n";
    }
    auto res = run_cmd({"fuzzel", "--dmenu", "--prompt", "Energía ❯ ", "--lines", "3"}, input.str());
    if (res.code != 0) return 0; // cancelled
    std::string choice = trim(res.out);
    if (choice.empty()) return 0;

    for (const auto& p : PROFILES) {
        if (choice.find(p.label) != std::string::npos || choice.find(p.short_tag) != std::string::npos) {
            return cmd_set(p.id, false);
        }
    }
    return 0;
}

int cmd_waybar() {
    std::string cur = get_profile();
    const auto& m = meta_for(cur);
    json out = {
        {"text", std::string(m.icon) + " " + m.short_tag},
        {"tooltip", std::string("Modo de energía: ") + m.label + "\nClic izq: Menú  |  Clic der: Cambiar"},
        {"class", m.id},
    };
    std::cout << out.dump() << "\n";
    return 0;
}

struct BatteryInfo {
    bool present = false;
    int capacity = -1;
    std::string status; // lowercased: "charging", "discharging", "full", "not charging", etc.
};

BatteryInfo read_battery() {
    BatteryInfo info;
    std::error_code ec;
    fs::path ps_dir("/sys/class/power_supply");
    if (!fs::is_directory(ps_dir, ec)) return info;
    for (const auto& entry : fs::directory_iterator(ps_dir, ec)) {
        std::string name = entry.path().filename().string();
        if (name.rfind("BAT", 0) == 0 && fs::is_regular_file(entry.path() / "capacity", ec)) {
            std::string cap_str = trim(read_file_fast(entry.path() / "capacity"));
            try {
                info.capacity = std::clamp(std::stoi(cap_str), 0, 100);
            } catch (...) {
                return info;
            }
            info.status = to_lower_trim(read_file_fast(entry.path() / "status"));
            info.present = true;
            break;
        }
    }
    return info;
}

fs::path lock_file_path() {
    if (const char* rt = std::getenv("XDG_RUNTIME_DIR"); rt && *rt) {
        return fs::path(rt) / "power-mode-daemon.lock";
    }
    return fs::path("/tmp/power-mode-daemon.lock");
}

int cmd_daemon() {
    fs::path lock_path = lock_file_path();
    int lock_fd = ::open(lock_path.c_str(), O_CREAT | O_RDWR, 0644);
    if (lock_fd < 0) {
        std::cerr << "No se pudo abrir el archivo de lock: " << lock_path << "\n";
        return 1;
    }
    if (::flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(lock_fd);
        return 0; // Another instance is already running
    }
    if (::ftruncate(lock_fd, 0) == 0) {
        std::string pid_str = std::to_string(::getpid()) + "\n";
        ssize_t ignored = ::write(lock_fd, pid_str.data(), pid_str.size());
        (void)ignored;
    }

    std::signal(SIGTERM, handle_signal);
    std::signal(SIGINT, handle_signal);

    bool first_poll = true;
    bool low_notified = false;
    bool high_notified = false;

    while (!g_stop) {
        BatteryInfo bat = read_battery();
        if (bat.present) {
            bool is_charging = (bat.status == "charging" || bat.status == "full");
            bool is_discharging = (bat.status == "discharging");

            if (first_poll) {
                // Avoid nagging when booting already plugged in well past 80%
                if (is_charging && bat.capacity >= 82) {
                    high_notified = true;
                }
                first_poll = false;
            }

            // Low battery alert (<= 25% while discharging)
            if (is_discharging && bat.capacity <= 25 && !low_notified) {
                low_notified = true;
                std::string title = "Batería baja (" + std::to_string(bat.capacity) + "%)";
                std::string body = "Conecta el cargador para evitar que se apague el equipo.";
                notify_desktop("Batería", title, body, "critical", "battery-caution",
                               0, 6000, "B86E78",
                               "/usr/share/sounds/freedesktop/stereo/dialog-warning.oga");
            } else if (is_charging || bat.capacity >= 28) {
                low_notified = false;
            }

            // Approaching 80% alert (>= 79% while charging)
            if (is_charging && bat.capacity >= 79 && !high_notified) {
                high_notified = true;
                std::string title = "Batería al " + std::to_string(bat.capacity) + "%";
                std::string body = (bat.capacity < 80)
                    ? "A punto de llegar al 80%. Puedes desconectar el cargador para cuidar la batería."
                    : "Llegó al 80%. Desconecta el cargador para cuidar la salud de la batería.";
                notify_desktop("Batería", title, body, "normal", "battery-good",
                               2, 5500, get_theme_primary_hex(),
                               "/usr/share/sounds/freedesktop/stereo/complete.oga");
            } else if (is_discharging || bat.capacity <= 75) {
                high_notified = false;
            }
        }

        // Sleep 10s in 200ms steps for responsive SIGTERM shutdown
        for (int i = 0; i < 50 && !g_stop; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    }

    ::flock(lock_fd, LOCK_UN);
    ::close(lock_fd);
    return 0;
}

void print_usage() {
    std::cout << "Uso: power-mode <comando> [--quiet]\n"
              << "  get             Muestra el perfil actual\n"
              << "  set <perfil>    Cambia perfil (performance|balanced|power-saver | maximo|medio|ahorro)\n"
              << "  cycle           Alterna entre Ahorro -> Medio -> Máximo\n"
              << "  menu            Abre selector interactivo con fuzzel\n"
              << "  waybar          Salida JSON para Waybar\n"
              << "  --daemon        Monitor de batería (alertas 25% y ~80%)\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cout << get_profile() << "\n";
        return 0;
    }

    bool quiet = false;
    std::vector<std::string_view> args;
    for (int i = 1; i < argc; ++i) {
        std::string_view a(argv[i]);
        if (a == "--quiet" || a == "-q") quiet = true;
        else args.push_back(a);
    }
    if (args.empty()) {
        std::cout << get_profile() << "\n";
        return 0;
    }

    std::string_view cmd = args[0];
    if (cmd == "get") {
        std::cout << get_profile() << "\n";
        return 0;
    }
    if (cmd == "set") {
        if (args.size() < 2) {
            print_usage();
            return 1;
        }
        return cmd_set(args[1], quiet);
    }
    if (cmd == "cycle") return cmd_cycle(quiet);
    if (cmd == "menu") return cmd_menu();
    if (cmd == "waybar") return cmd_waybar();
    if (cmd == "--daemon" || cmd == "daemon") return cmd_daemon();
    if (cmd == "-h" || cmd == "--help") {
        print_usage();
        return 0;
    }

    print_usage();
    return 1;
}
