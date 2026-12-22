// ==============================================================================
// keybinds.cpp - Native C++20 Interactive Hyprland Keybinds Cheatsheet (Fuzzel)
// Dynamically parses ~/.config/hypr/hyprland.lua in <0.5ms.
// ==============================================================================

#include "common.hpp"
#include <regex>

using namespace hypr;

namespace {

const std::vector<std::pair<std::regex, std::string>> COMMAND_LABELS = {
    {std::regex(R"(^terminal$)"), "Abrir terminal Kitty (mosaico)"},
    {std::regex(R"(kitty --class kitty-floating)"), "Abrir terminal Kitty flotante"},
    {std::regex(R"(btop-floating)"), "Abrir monitor del sistema (Btop)"},
    {std::regex(R"(^fileManager$)"), "Abrir gestor de archivos (Yazi)"},
    {std::regex(R"(^browser$)"), "Abrir navegador (Chromium)"},
    {std::regex(R"(^editor$)"), "Abrir editor (Neovim)"},
    {std::regex(R"(^musicPlayer$)"), "Abrir reproductor de música (Spotify)"},
    {std::regex(R"(pwvucontrol)"), "Control de volumen (Audio)"},
    {std::regex(R"(switch-kb)"), "Cambiar idioma del teclado (US ⇄ LATAM)"},
    {std::regex(R"(pomodoro(\.py)? menu)"), "Menú Pomodoro (presets, pausar, saltar)"},
    {std::regex(R"(pomodoro(\.py)? toggle)"), "Iniciar / Pausar Pomodoro"},
    {std::regex(R"(keybinds(\.py)?)"), "Ver todos los atajos de teclado"},
    {std::regex(R"(dotfiles-settings(\.py)?)"), "Panel de Settings de Dotfiles (Terminal TUI)"},
    {std::regex(R"(hypr-displays(\.py)?)"), "Gestor de Monitores, Acomodo y Bordes/TV"},
    {std::regex(R"(power-mode(\s+menu)?)"), "Modo de energía (Máximo / Medio / Ahorro)"},
    {std::regex(R"(island(\.py)? --fullscreen)"), "Isla Interactiva: Modo Pantalla Completa (Canción y Letras)"},
    {std::regex(R"(island(\.py)? --next-monitor)"), "Isla Interactiva: Mover al siguiente monitor"},
    {std::regex(R"(island(\.py)? --toggle --tab localsend)"), "Isla Interactiva: Capa LocalSend (Overlay)"},
    {std::regex(R"(island(\.py)? --toggle --tab pomodoro)"), "Isla Interactiva: Temporizador Pomodoro"},
    {std::regex(R"(island(\.py)? --toggle --tab sys)"), "Isla Interactiva: Panel Rápido Sistema"},
    {std::regex(R"(island(\.py)? --toggle)"), "Isla Interactiva: Spotify, Letras y Pomodoro"},
    {std::regex(R"(^menu$)"), "Abrir lanzador de aplicaciones (Fuzzel)"},
    {std::regex(R"(clipmenu\.sh)"), "Historial del portapapeles"},
    {std::regex(R"(theme-switch\.sh --select)"), "Cambiar wallpaper y tema dinámico"},
    {std::regex(R"(theme-switch\.sh --random)"), "Wallpaper y tema aleatorio"},
    {std::regex(R"(theme-switch\.sh --menu)"), "Menú de modo de tema (Auto / Picker)"},
    {std::regex(R"(theme-switch\.sh --picker)"), "Color picker en pantalla (gotero)"},
    {std::regex(R"(wpctl set-volume .*5%\+)"), "Subir volumen (+5%)"},
    {std::regex(R"(wpctl set-volume .*5%-)"), "Bajar volumen (-5%)"},
    {std::regex(R"(wpctl set-mute @DEFAULT_AUDIO_SINK@)"), "Silenciar / activar audio"},
    {std::regex(R"(wpctl set-mute @DEFAULT_AUDIO_SOURCE@)"), "Silenciar / activar micrófono"},
    {std::regex(R"(brightnessctl set 5%\+)"), "Subir brillo (+5%)"},
    {std::regex(R"(brightnessctl set 5%-)"), "Bajar brillo (-5%)"},
    {std::regex(R"(playerctl play-pause)"), "Reproducir / Pausar multimedia"},
    {std::regex(R"(playerctl next)"), "Siguiente pista"},
    {std::regex(R"(playerctl previous)"), "Pista anterior"},
    {std::regex(R"(grim.*wl-copy)"), "Captura de región al portapapeles"},
    {std::regex(R"(grim.*Screenshots)"), "Captura de región (guardar PNG)"},
    {std::regex(R"(suspend-sddm\.sh --lock-only)"), "Bloquear pantalla (SDDM)"},
    {std::regex(R"(suspend-sddm\.sh)"), "Bloquear y suspender sistema"},
    {std::regex(R"(hyprctl reload)"), "Recargar configuración de Hyprland"},
};

const std::vector<std::pair<std::regex, std::string>> DISPATCHER_LABELS = {
    {std::regex(R"(window\.close\(\))"), "Cerrar ventana activa"},
    {std::regex(R"(fullscreen\(\{\s*mode\s*=\s*\"fullscreen\")"), "Pantalla completa"},
    {std::regex(R"(fullscreen\(\{\s*mode\s*=\s*\"maximized\")"), "Maximizar ventana"},
    {std::regex(R"(window\.float\(\))"), "Alternar ventana flotante"},
    {std::regex(R"(window\.pin\(\))"), "Fijar ventana en todos los escritorios"},
    {std::regex(R"(window\.resize\(\{\s*x\s*=\s*0,\s*y\s*=\s*-)"), "Reducir alto de ventana"},
    {std::regex(R"(window\.resize\(\{\s*x\s*=\s*0,\s*y\s*=\s*[1-9])"), "Aumentar alto de ventana"},
    {std::regex(R"(window\.resize\(\{\s*x\s*=\s*-)"), "Reducir ancho de ventana"},
    {std::regex(R"(window\.resize\(\{\s*x\s*=\s*[1-9])"), "Aumentar ancho de ventana"},
    {std::regex(R"(window\.cycle_next\(\{\s*next\s*=\s*false)"), "Ventana anterior (Alt+Shift+Tab)"},
    {std::regex(R"(window\.cycle_next\(\))"), "Siguiente ventana (Alt+Tab)"},
    {std::regex(R"(group\.toggle\(\))"), "Alternar grupo de ventanas"},
    {std::regex(R"(group\.lock\(\))"), "Bloquear grupo de ventanas"},
    {std::regex(R"(group\.next\(\))"), "Siguiente ventana del grupo"},
    {std::regex(R"(window\.drag\(\))"), "Mover ventana con ratón"},
    {std::regex(R"(window\.resize\(\))"), "Redimensionar ventana con ratón"},
    {std::regex(R"(focus\(\{\s*direction\s*=\s*\"left\")"), "Mover foco a la izquierda"},
    {std::regex(R"(focus\(\{\s*direction\s*=\s*\"right\")"), "Mover foco a la derecha"},
    {std::regex(R"(focus\(\{\s*direction\s*=\s*\"up\")"), "Mover foco arriba"},
    {std::regex(R"(focus\(\{\s*direction\s*=\s*\"down\")"), "Mover foco abajo"},
    {std::regex(R"(window\.move\(\{\s*direction\s*=\s*\"left\")"), "Mover ventana a la izquierda"},
    {std::regex(R"(window\.move\(\{\s*direction\s*=\s*\"right\")"), "Mover ventana a la derecha"},
    {std::regex(R"(window\.move\(\{\s*direction\s*=\s*\"up\")"), "Mover ventana arriba"},
    {std::regex(R"(window\.move\(\{\s*direction\s*=\s*\"down\")"), "Mover ventana abajo"},
    {std::regex(R"(focus\(\{\s*workspace\s*=\s*\"\+1\")"), "Siguiente workspace"},
    {std::regex(R"(focus\(\{\s*workspace\s*=\s*\"-1\")"), "Workspace anterior"},
    {std::regex(R"(toggle_special\(\"spotify\"\))"), "Espacio especial de Spotify (mostrar / ocultar)"},
    {std::regex(R"(toggle_special\()"), "Mostrar / ocultar workspace especial"},
    {std::regex(R"(window\.move\(\{\s*workspace\s*=\s*\"special:)"), "Enviar ventana al workspace especial"},
    {std::regex(R"(hl\.dsp\.exit\(\))"), "Cerrar sesión de Hyprland"},
};

void replace_all(std::string& s, std::string_view from, std::string_view to) {
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

std::string clean_key(const std::string& raw, const std::string& main_mod) {
    static const std::regex re_mod(R"(mainMod\s*\.\.\s*\")");
    static const std::regex re_plus(R"(\s*\+\s*)");
    std::string expr = trim(raw);
    expr = std::regex_replace(expr, re_mod, "\"" + main_mod);
    while (!expr.empty() && (expr.front() == '"' || expr.front() == '\'')) expr.erase(expr.begin());
    while (!expr.empty() && (expr.back() == '"' || expr.back() == '\'')) expr.pop_back();
    expr = std::regex_replace(expr, re_plus, " + ");

    const std::pair<std::string_view, std::string_view> reps[] = {
        {"mouse:272", "Clic Izq"},
        {"mouse:273", "Clic Der"},
        {"mouse_down", "Rueda Abajo"},
        {"mouse_up", "Rueda Arriba"},
        {"XF86AudioRaiseVolume", "Vol+"},
        {"XF86AudioLowerVolume", "Vol-"},
        {"XF86AudioMute", "Mute"},
        {"XF86AudioMicMute", "Mic Mute"},
        {"XF86MonBrightnessUp", "Brillo+"},
        {"XF86MonBrightnessDown", "Brillo-"},
        {"XF86AudioPlay", "Play"},
        {"XF86AudioPause", "Pause"},
        {"XF86AudioNext", "Next"},
        {"XF86AudioPrev", "Prev"},
    };
    for (const auto& [k, v] : reps) replace_all(expr, k, v);
    return expr;
}

std::string describe_action(const std::string& action) {
    for (const auto& [re, lbl] : DISPATCHER_LABELS) {
        if (std::regex_search(action, re)) return lbl;
    }
    static const std::regex re_exec(R"(exec_cmd\((.+)\))");
    std::smatch m;
    if (std::regex_search(action, m, re_exec)) {
        std::string inner = trim(m[1].str());
        for (const auto& [re, lbl] : COMMAND_LABELS) {
            if (std::regex_search(inner, re)) return lbl;
        }
        while (!inner.empty() && (inner.front() == '"' || inner.front() == '\'' || inner.front() == '[')) inner.erase(inner.begin());
        while (!inner.empty() && (inner.back() == '"' || inner.back() == '\'' || inner.back() == ']')) inner.pop_back();
        return inner;
    }
    return trim(action);
}

std::string shorten_section(const std::string& raw) {
    std::string s = trim(raw);
    while (!s.empty() && (s.front() == '-' || s.front() == ' ')) s.erase(s.begin());
    while (!s.empty() && (s.back() == '-' || s.back() == ' ')) s.pop_back();
    static const std::regex re_paren(R"(\s*\([^)]*\))");
    s = trim(std::regex_replace(s, re_paren, ""));
    if (s.size() > 24) {
        auto comma = s.find(',');
        if (comma != std::string::npos) s = trim(s.substr(0, comma));
    }
    return s;
}

struct Entry {
    std::string section;
    std::string key;
    std::string desc;
};

std::vector<Entry> parse_hyprland_lua(const fs::path& p) {
    std::string text = read_file_fast(p);
    std::string main_mod = "SUPER";
    static const std::regex re_main(R"(local\s+mainMod\s*=\s*\"([^\"]+)\")");
    std::smatch mm;
    if (std::regex_search(text, mm, re_main)) main_mod = mm[1].str();

    static const std::regex re_sec(R"(^--\s*---\s*(.+?)\s*---$)");
    static const std::regex re_for(R"(^for\s+i\s*=\s*1,\s*10\s+do$)");
    static const std::regex re_bind(R"(^hl\.bind\(\s*(.+?)\s*,\s*(hl\.dsp\..+)\)\s*$)");
    static const std::regex re_trail(R"(,\s*(repeating|locked|locked_repeating|mouse)\s*$)");

    std::vector<Entry> entries;
    std::string section = "General";
    bool in_ws_loop = false;

    for (const auto& line : split_lines(text)) {
        std::string st = trim(line);
        std::smatch m;
        if (std::regex_match(st, m, re_sec)) {
            section = shorten_section(m[1].str());
            continue;
        }
        if (std::regex_match(st, re_for)) {
            in_ws_loop = true;
            entries.push_back({section, main_mod + " + 1..0", "Cambiar al workspace 1–10"});
            entries.push_back({section, main_mod + " + SHIFT/ALT + 1..0", "Mover ventana al workspace 1–10"});
            continue;
        }
        if (in_ws_loop) {
            if (st == "end") in_ws_loop = false;
            continue;
        }
        if (std::regex_match(st, m, re_bind)) {
            std::string raw_key = m[1].str();
            std::string raw_action = std::regex_replace(m[2].str(), re_trail, "");
            entries.push_back({section, clean_key(raw_key, main_mod), describe_action(raw_action)});
        }
    }
    return entries;
}

size_t utf8_cp_len(std::string_view s) {
    size_t count = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++count;
    }
    return count;
}

} // namespace

int main(int argc, char** argv) {
    bool list_only = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--list") list_only = true;
    }

    fs::path lua_path = xdg_config_home() / "hypr" / "hyprland.lua";
    if (!fs::is_regular_file(lua_path)) {
        lua_path = self_dir().parent_path() / "hyprland.lua";
    }
    if (!fs::is_regular_file(lua_path)) {
        std::cerr << "Error: hyprland.lua not found at " << lua_path << "\n";
        return 1;
    }

    auto entries = parse_hyprland_lua(lua_path);
    std::vector<std::string> lines;
    if (entries.empty()) {
        lines.emplace_back("No se encontraron atajos en hyprland.lua");
    } else {
        size_t key_w = 18;
        for (const auto& e : entries) key_w = std::max(key_w, utf8_cp_len(e.key));
        key_w = std::min<size_t>(key_w, 28);
        for (const auto& e : entries) {
            size_t len = utf8_cp_len(e.key);
            std::string pad(key_w > len ? (key_w - len) : 0, ' ');
            lines.push_back(e.key + pad + "  │  " + e.desc + "  [" + e.section + "]");
        }
    }

    if (list_only || !has_bin("fuzzel")) {
        for (const auto& l : lines) std::cout << l << "\n";
        return 0;
    }

    std::string joined;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) joined.push_back('\n');
        joined += lines[i];
    }
    run_cmd({"fuzzel", "--dmenu", "--prompt=󰘳 Atajos: ", "--width=78", "--lines=18"}, joined, false);
    return 0;
}
