// ==============================================================================
// hypr-displays.cpp - Native C++20 Hyprland Monitor & TV Overscan Manager
// ==============================================================================

#include "monitors.hpp"

using namespace hypr;

namespace {

const std::vector<std::string> TRANSFORM_LABELS = {
    "0 - Normal (0°)",
    "1 - 90°",
    "2 - 180°",
    "3 - 270°",
    "4 - Volteado (Flip)",
    "5 - Flip + 90°",
    "6 - Flip + 180°",
    "7 - Flip + 270°",
};

void notify_mon(const std::string& title, const std::string& body) {
    if (has_bin("notify-send")) {
        spawn_detached({"notify-send", "-u", "low", "-a", "Monitores", title, body});
    }
}

bool is_digits(const std::string& s) {
    if (s.empty()) return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); });
}

void menu_borders(std::vector<MonitorInfo>& monitors, size_t idx) {
    while (true) {
        auto& m = monitors[idx];
        const auto& b = m.borders;
        std::vector<std::string> opts = {
            "󰆟  Bordes actuales: Arriba=" + std::to_string(b.top) + "  Der=" + std::to_string(b.right) +
                "  Abajo=" + std::to_string(b.bottom) + "  Izq=" + std::to_string(b.left) + " px",
            "󰜉  Sin bordes (0 px)",
            "󰆟  Uniforme: 16 px (4 lados)",
            "󰆟  Uniforme: 24 px (4 lados)",
            "󰆟  Uniforme: 32 px (4 lados)",
            "󰆟  Uniforme: 44 px (4 lados)",
            "󰆟  Uniforme: 56 px (4 lados)",
            "󰏫  Uniforme personalizado (escribir px)",
            "󰏫  Ajuste individual: Arriba (Top)",
            "󰏫  Ajuste individual: Abajo (Bottom)",
            "󰏫  Ajuste individual: Izquierda (Left)",
            "󰏫  Ajuste individual: Derecha (Right)",
            "󰏫  Escribir los 4 bordes (Arriba Der Abajo Izq)",
            "󰁍  Volver",
        };
        std::string choice = fuzzel_pick("󰆟 Bordes " + m.name + ": ", opts, 60);
        if (choice.empty() || choice.find("Volver") != std::string::npos) return;

        bool changed = false;
        if (choice.find("Sin bordes") != std::string::npos) {
            m.borders = {0, 0, 0, 0};
            changed = true;
        } else if (choice.find("Uniforme: ") != std::string::npos) {
            static const std::regex re_px(R"((\d+)\s*px)");
            std::smatch sm;
            if (std::regex_search(choice, sm, re_px)) {
                int v = std::stoi(sm[1].str());
                m.borders = {v, v, v, v};
                changed = true;
            }
        } else if (choice.find("Uniforme personalizado") != std::string::npos) {
            std::string raw = fuzzel_input("Px uniforme para " + m.name + " (ej. 28): ");
            if (is_digits(raw)) {
                int v = std::clamp(std::stoi(raw), 0, 300);
                m.borders = {v, v, v, v};
                changed = true;
            }
        } else if (choice.find("Arriba (Top)") != std::string::npos) {
            std::string raw = fuzzel_input("Borde Arriba px (actual " + std::to_string(b.top) + "): ");
            if (is_digits(raw)) { m.borders.top = std::clamp(std::stoi(raw), 0, 300); changed = true; }
        } else if (choice.find("Abajo (Bottom)") != std::string::npos) {
            std::string raw = fuzzel_input("Borde Abajo px (actual " + std::to_string(b.bottom) + "): ");
            if (is_digits(raw)) { m.borders.bottom = std::clamp(std::stoi(raw), 0, 300); changed = true; }
        } else if (choice.find("Izquierda (Left)") != std::string::npos) {
            std::string raw = fuzzel_input("Borde Izquierda px (actual " + std::to_string(b.left) + "): ");
            if (is_digits(raw)) { m.borders.left = std::clamp(std::stoi(raw), 0, 300); changed = true; }
        } else if (choice.find("Derecha (Right)") != std::string::npos) {
            std::string raw = fuzzel_input("Borde Derecha px (actual " + std::to_string(b.right) + "): ");
            if (is_digits(raw)) { m.borders.right = std::clamp(std::stoi(raw), 0, 300); changed = true; }
        } else if (choice.find("Escribir los 4 bordes") != std::string::npos) {
            std::string raw = fuzzel_input("4 valores (Arriba Der Abajo Izq, ej. 20 35 20 35): ");
            static const std::regex re_num(R"(\d+)");
            std::vector<int> vals;
            for (auto it = std::sregex_iterator(raw.begin(), raw.end(), re_num); it != std::sregex_iterator(); ++it) {
                vals.push_back(std::clamp(std::stoi(it->str()), 0, 300));
            }
            if (vals.size() == 4) {
                m.borders = {vals[0], vals[1], vals[2], vals[3]};
                changed = true;
            }
        }

        if (changed) {
            save_and_apply_monitors(monitors);
            notify_mon("Bordes " + m.name,
                       "Arriba:" + std::to_string(m.borders.top) + " Der:" + std::to_string(m.borders.right) +
                       " Abajo:" + std::to_string(m.borders.bottom) + " Izq:" + std::to_string(m.borders.left) + " px");
        }
    }
}

void menu_position(std::vector<MonitorInfo>& monitors, size_t idx) {
    auto& m = monitors[idx];
    std::vector<size_t> others;
    std::vector<std::string> opts;
    for (size_t i = 0; i < monitors.size(); ++i) {
        if (i != idx && !monitors[i].disabled) {
            others.push_back(i);
            const auto& on = monitors[i].name;
            opts.push_back("󰁔  A la derecha de " + on);
            opts.push_back("󰁍  A la izquierda de " + on);
            opts.push_back("󰁝  Arriba de " + on);
            opts.push_back("󰁅  Abajo de " + on);
            opts.push_back("󰹑  Espejar (Mirror) de " + on);
        }
    }
    if (m.mirror_of != "none") opts.push_back("󰍺  Quitar espejo (Modo extendido)");
    opts.push_back("󰏫  Posición manual (escribir XxY)");
    opts.push_back("󰁍  Volver");

    std::string choice = fuzzel_pick("󰆾 Acomodo " + m.name + ": ", opts, 54);
    if (choice.empty() || choice.find("Volver") != std::string::npos) return;

    auto [mw, mh] = logical_size(m);
    bool changed = false;

    if (choice.find("Quitar espejo") != std::string::npos) {
        m.mirror_of = "none";
        changed = true;
    } else if (choice.find("Posición manual") != std::string::npos) {
        std::string raw = fuzzel_input("Posición XxY (actual " + std::to_string(m.x) + "x" + std::to_string(m.y) + "): ");
        static const std::regex re_xy(R"((-?\d+)\s*[x, ]\s*(-?\d+))");
        std::smatch pm;
        if (std::regex_match(raw, pm, re_xy)) {
            m.x = std::stoi(pm[1].str());
            m.y = std::stoi(pm[2].str());
            m.mirror_of = "none";
            changed = true;
        }
    } else {
        for (size_t oi : others) {
            const auto& o = monitors[oi];
            if (choice.size() < o.name.size() || choice.substr(choice.size() - o.name.size()) != o.name) continue;
            auto [ow, oh] = logical_size(o);
            if (choice.find("A la derecha de") != std::string::npos) {
                m.x = o.x + ow; m.y = o.y; m.mirror_of = "none"; changed = true;
            } else if (choice.find("A la izquierda de") != std::string::npos) {
                m.x = o.x - mw; m.y = o.y; m.mirror_of = "none"; changed = true;
            } else if (choice.find("Arriba de") != std::string::npos) {
                m.x = o.x; m.y = o.y - mh; m.mirror_of = "none"; changed = true;
            } else if (choice.find("Abajo de") != std::string::npos) {
                m.x = o.x; m.y = o.y + oh; m.mirror_of = "none"; changed = true;
            } else if (choice.find("Espejar") != std::string::npos) {
                m.mirror_of = o.name; changed = true;
            }
            break;
        }
    }

    if (changed) {
        save_and_apply_monitors(monitors);
        notify_mon("Acomodo " + m.name, "Posición (" + std::to_string(m.x) + "," + std::to_string(m.y) + ") · Espejo: " + m.mirror_of);
    }
}

void menu_single_monitor(std::vector<MonitorInfo>& monitors, size_t idx) {
    while (true) {
        auto& m = monitors[idx];
        const auto& b = m.borders;
        char sc_buf[32];
        std::snprintf(sc_buf, sizeof(sc_buf), "%.2fx", m.scale);
        int tr = std::clamp(m.transform, 0, 7);
        std::vector<std::string> opts = {
            "󰍺  Resolución y Hz        [" + m.selected_mode + "]",
            "󰆾  Acomodo / Posición     [(" + std::to_string(m.x) + "," + std::to_string(m.y) + ") · " + m.mirror_of + "]",
            "󰆟  Ajuste de Bordes/TV    [" + std::to_string(b.top) + "/" + std::to_string(b.right) + "/" +
                std::to_string(b.bottom) + "/" + std::to_string(b.left) + " px]",
            std::string("󰹑  Escala                 [") + sc_buf + "]",
            "󰑵  Rotación               [" + TRANSFORM_LABELS[tr] + "]",
            std::string("󰶐  ") + (!m.disabled ? "Deshabilitar monitor" : "Habilitar monitor"),
            "󰁍  Volver a monitores",
        };
        std::string choice = fuzzel_pick("󰍹 " + m.name + ": ", opts, 62);
        if (choice.empty() || choice.find("Volver") != std::string::npos) return;

        if (choice.find("Resolución") != std::string::npos) {
            std::vector<std::string> mode_opts = {"preferred"};
            mode_opts.insert(mode_opts.end(), m.modes.begin(), m.modes.end());
            std::string picked = fuzzel_pick("󰍺 Modo " + m.name + ": ", mode_opts, 42);
            if (!picked.empty()) {
                m.selected_mode = picked;
                save_and_apply_monitors(monitors);
                notify_mon("Resolución " + m.name, picked);
            }
        } else if (choice.find("Acomodo") != std::string::npos) {
            menu_position(monitors, idx);
        } else if (choice.find("Bordes/TV") != std::string::npos) {
            menu_borders(monitors, idx);
        } else if (choice.find("Escala") != std::string::npos) {
            std::vector<std::string> scales = {"0.75", "1.00", "1.25", "1.50", "1.75", "2.00"};
            std::string picked = fuzzel_pick("󰹑 Escala " + m.name + ": ", scales, 30);
            if (!picked.empty()) {
                m.scale = std::stod(picked);
                save_and_apply_monitors(monitors);
                notify_mon("Escala " + m.name, picked + "x");
            }
        } else if (choice.find("Rotación") != std::string::npos) {
            std::string picked = fuzzel_pick("󰑵 Rotación " + m.name + ": ", TRANSFORM_LABELS, 34);
            if (!picked.empty() && std::isdigit(static_cast<unsigned char>(picked[0]))) {
                m.transform = picked[0] - '0';
                save_and_apply_monitors(monitors);
                notify_mon("Rotación " + m.name, picked);
            }
        } else if (choice.find("monitor") != std::string::npos) {
            m.disabled = !m.disabled;
            save_and_apply_monitors(monitors);
            notify_mon(m.name, m.disabled ? "Deshabilitado" : "Habilitado");
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--dump") {
            for (const auto& m : load_monitors()) std::cout << format_monitor_line(m) << "\n";
            return 0;
        }
        if (arg == "--reset-auto") {
            save_and_apply_monitors({}, true);
            std::cout << "Monitors reset to preferred/auto.\n";
            return 0;
        }
    }

    if (!has_bin("fuzzel")) {
        std::cerr << "Error: fuzzel no está instalado.\n";
        return 1;
    }

    while (true) {
        auto monitors = load_monitors();
        if (monitors.empty()) {
            notify_mon("Monitores", "No se detectaron monitores en Hyprland");
            return 1;
        }
        std::vector<std::string> opts;
        for (const auto& m : monitors) opts.push_back(format_monitor_line(m));
        opts.push_back("󰜉  Restablecer todos a modo automático (preferred / auto)");

        std::string choice = fuzzel_pick("󰍹 Monitores: ", opts, 72);
        if (choice.empty()) return 0;

        if (choice.find("Restablecer todos") != std::string::npos) {
            save_and_apply_monitors(monitors, true);
            notify_mon("Monitores", "Restablecidos a modo automático");
            continue;
        }
        std::string padded = " " + choice + " ";
        for (size_t i = 0; i < monitors.size(); ++i) {
            if (padded.find(" " + monitors[i].name + " ") != std::string::npos) {
                menu_single_monitor(monitors, i);
                break;
            }
        }
    }
}
