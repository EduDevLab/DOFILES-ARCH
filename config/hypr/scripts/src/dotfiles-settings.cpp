// ==============================================================================
// dotfiles-settings.cpp - Native C++20 Minimalist Terminal Settings TUI
// Zero ncurses bloat: pure POSIX termios + ioctl(TIOCGWINSZ) + poll() (<3 MB RSS)
// ==============================================================================

#include "monitors.hpp"
#include <csignal>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>

using namespace hypr;
using json = nlohmann::json;

namespace {

constexpr const char* ALT_ON   = "\x1b[?1049h";
constexpr const char* ALT_OFF  = "\x1b[?1049l";
constexpr const char* HIDE_CUR = "\x1b[?25l";
constexpr const char* SHOW_CUR = "\x1b[?25h";
constexpr const char* CLEAR    = "\x1b[2J\x1b[H";
constexpr const char* RESET    = "\x1b[0m";
constexpr const char* BOLD     = "\x1b[1m";
constexpr const char* REV      = "\x1b[7m";
constexpr const char* ACCENT   = "\x1b[94m";
constexpr const char* TEAL     = "\x1b[96m";
constexpr const char* WARN     = "\x1b[93m";
constexpr const char* ERR      = "\x1b[91m";
constexpr const char* DIM      = "\x1b[90m";
constexpr const char* BRIGHT   = "\x1b[97m";

volatile sig_atomic_t g_resized = 0;
volatile sig_atomic_t g_running = 1;

void on_signal(int sig) {
    if (sig == SIGWINCH) g_resized = 1;
    else g_running = 0;
}

struct HyprSettings {
    std::string lang = "es";
    int gaps_in = 5;
    int gaps_out = 10;
    int border_size = 2;
    int rounding = 0;
    double active_opacity = 0.98;
    double inactive_opacity = 0.90;
    bool blur_enabled = true;
    bool shadow_enabled = true;
    bool animations_enabled = true;
    std::string layout = "dwindle";
    double sensitivity = 0.0;
    bool natural_scroll = true;
    double scroll_factor = 0.30;
};

struct IslandSettings {
    bool autostart = true;
    bool hover_open = true;
    bool auto_hide_leave = true;
    bool auto_hide_on_app = true;
    std::string collapsed_style = "bar";
    std::string monitor = "auto";
    int width = 500;
    int lyrics_height = 96;
    bool show_lyrics = true;
    std::string default_tab = "spotify";
    int margin_top = 6;
    int show_delay_ms = 1000;
    int hide_delay_ms = 2000;
};

fs::path settings_lua_path() { return xdg_config_home() / "hypr" / "settings.lua"; }
fs::path island_json_path() { return xdg_config_home() / "hypr" / "island.json"; }

std::string script_bin(const fs::path& dir, const std::string& base) {
    fs::path native = dir / base;
    if (::access(native.c_str(), X_OK) == 0) return native.string();
    fs::path py = dir / (base + ".py");
    if (::access(py.c_str(), X_OK) == 0) return py.string();
    return native.string();
}

void reload_island_live() {
    fs::path dir = xdg_config_home() / "hypr" / "scripts";
    if (!fs::is_directory(dir)) dir = self_dir();
    spawn_detached({script_bin(dir, "island"), "--reload"});
}

IslandSettings load_island_settings() {
    IslandSettings cfg;
    fs::path p = island_json_path();
    if (!fs::is_regular_file(p)) return cfg;
    try {
        auto j = json::parse(read_file_fast(p));
        if (j.is_object()) {
            cfg.autostart = j.value("autostart", cfg.autostart);
            cfg.hover_open = j.value("hover_open", cfg.hover_open);
            cfg.auto_hide_leave = j.value("auto_hide_leave", cfg.auto_hide_leave);
            cfg.auto_hide_on_app = j.value("auto_hide_on_app", cfg.auto_hide_on_app);
            cfg.collapsed_style = j.value("collapsed_style", cfg.collapsed_style);
            cfg.monitor = trim(j.value("monitor", cfg.monitor));
            if (cfg.monitor.empty()) cfg.monitor = "auto";
            cfg.width = j.value("width", cfg.width);
            cfg.lyrics_height = j.value("lyrics_height", cfg.lyrics_height);
            cfg.show_lyrics = j.value("show_lyrics", cfg.show_lyrics);
            cfg.default_tab = j.value("default_tab", cfg.default_tab);
            cfg.margin_top = j.value("margin_top", cfg.margin_top);
            cfg.show_delay_ms = j.value("show_delay_ms", cfg.show_delay_ms);
            cfg.hide_delay_ms = j.value("hide_delay_ms", cfg.hide_delay_ms);
        }
    } catch (...) {}
    return cfg;
}

void save_island_settings(const IslandSettings& cfg) {
    json j = {
        {"autostart", cfg.autostart},
        {"hover_open", cfg.hover_open},
        {"auto_hide_leave", cfg.auto_hide_leave},
        {"auto_hide_on_app", cfg.auto_hide_on_app},
        {"collapsed_style", cfg.collapsed_style},
        {"monitor", cfg.monitor.empty() ? std::string("auto") : cfg.monitor},
        {"width", cfg.width},
        {"lyrics_height", cfg.lyrics_height},
        {"show_lyrics", cfg.show_lyrics},
        {"default_tab", cfg.default_tab},
        {"margin_top", cfg.margin_top},
        {"show_delay_ms", cfg.show_delay_ms},
        {"hide_delay_ms", cfg.hide_delay_ms},
    };
    write_file_atomic(island_json_path(), j.dump(2));
    reload_island_live();
}

HyprSettings load_hypr_settings() {
    HyprSettings cfg;
    fs::path p = settings_lua_path();
    if (!fs::is_regular_file(p)) return cfg;
    std::string txt = read_file_fast(p);

    auto extract_int = [&](const std::string& k, int& dst) {
        std::regex re("\\b" + k + R"(\s*=\s*(-?\d+))");
        std::smatch m;
        if (std::regex_search(txt, m, re)) dst = std::stoi(m[1].str());
    };
    auto extract_dbl = [&](const std::string& k, double& dst) {
        std::regex re("\\b" + k + R"(\s*=\s*(-?\d+(?:\.\d+)?))");
        std::smatch m;
        if (std::regex_search(txt, m, re)) dst = std::round(std::stod(m[1].str()) * 100.0) / 100.0;
    };
    auto extract_bool = [&](const std::string& k, bool& dst) {
        std::regex re("\\b" + k + R"(\s*=\s*(true|false))");
        std::smatch m;
        if (std::regex_search(txt, m, re)) dst = (m[1].str() == "true");
    };
    auto extract_str = [&](const std::string& k, std::string& dst) {
        std::regex re("\\b" + k + R"(\s*=\s*\"([^\"]+)\")");
        std::smatch m;
        if (std::regex_search(txt, m, re)) dst = m[1].str();
    };

    extract_str("lang", cfg.lang);
    if (cfg.lang != "es" && cfg.lang != "en") cfg.lang = "es";
    extract_int("gaps_in", cfg.gaps_in);
    extract_int("gaps_out", cfg.gaps_out);
    extract_int("border_size", cfg.border_size);
    extract_int("rounding", cfg.rounding);
    extract_dbl("active_opacity", cfg.active_opacity);
    extract_dbl("inactive_opacity", cfg.inactive_opacity);
    extract_bool("blur_enabled", cfg.blur_enabled);
    extract_bool("shadow_enabled", cfg.shadow_enabled);
    extract_bool("animations_enabled", cfg.animations_enabled);
    extract_str("layout", cfg.layout);
    extract_dbl("sensitivity", cfg.sensitivity);
    extract_bool("natural_scroll", cfg.natural_scroll);
    extract_dbl("scroll_factor", cfg.scroll_factor);
    return cfg;
}

bool save_hypr_settings(const HyprSettings& cfg, bool reload_hypr = true) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2)
        << "-- ==============================================================================\n"
        << "-- HYPRLAND USER SETTINGS (Auto-generated by dotfiles-settings)\n"
        << "-- ==============================================================================\n"
        << "return {\n"
        << "    lang               = \"" << cfg.lang << "\",\n"
        << "    gaps_in            = " << cfg.gaps_in << ",\n"
        << "    gaps_out           = " << cfg.gaps_out << ",\n"
        << "    border_size        = " << cfg.border_size << ",\n"
        << "    rounding           = " << cfg.rounding << ",\n"
        << "    active_opacity     = " << cfg.active_opacity << ",\n"
        << "    inactive_opacity   = " << cfg.inactive_opacity << ",\n"
        << "    blur_enabled       = " << (cfg.blur_enabled ? "true" : "false") << ",\n"
        << "    shadow_enabled     = " << (cfg.shadow_enabled ? "true" : "false") << ",\n"
        << "    animations_enabled = " << (cfg.animations_enabled ? "true" : "false") << ",\n"
        << "    layout             = \"" << cfg.layout << "\",\n"
        << "    sensitivity        = " << cfg.sensitivity << ",\n"
        << "    natural_scroll     = " << (cfg.natural_scroll ? "true" : "false") << ",\n"
        << "    scroll_factor      = " << cfg.scroll_factor << ",\n"
        << "}\n";
    write_file_atomic(settings_lua_path(), oss.str());
    reload_island_live();
    if (!reload_hypr) return true;
    return run_cmd({"hyprctl", "reload"}, "", false).code == 0;
}

size_t utf8_cols(std::string_view s) {
    size_t n = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++n;
    }
    return n;
}

std::string utf8_trunc(std::string_view s, size_t max_cols) {
    size_t cols = 0;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t clen = 1;
        if ((c & 0x80) == 0) clen = 1;
        else if ((c & 0xE0) == 0xC0) clen = 2;
        else if ((c & 0xF0) == 0xE0) clen = 3;
        else if ((c & 0xF8) == 0xF0) clen = 4;
        if (cols + 1 > max_cols) break;
        i += clen;
        ++cols;
    }
    return std::string(s.substr(0, i));
}

std::string utf8_pad_right(std::string_view s, size_t width) {
    std::string tr = utf8_trunc(s, width);
    size_t c = utf8_cols(tr);
    if (c < width) tr.append(width - c, ' ');
    return tr;
}

std::string utf8_center(std::string_view s, size_t width) {
    std::string tr = utf8_trunc(s, width);
    size_t c = utf8_cols(tr);
    if (c >= width) return tr;
    size_t left = (width - c) / 2;
    size_t right = width - c - left;
    return std::string(left, ' ') + tr + std::string(right, ' ');
}

std::string repeat_str(std::string_view unit, int count) {
    std::string out;
    if (count <= 0) return out;
    out.reserve(unit.size() * static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) out += unit;
    return out;
}

struct Item {
    std::string label;
    std::string kind;
    std::string key;
    std::string act;
    std::string desc;
    std::string unit;
    double min_v = 0.0;
    double max_v = 100.0;
    double step_v = 1.0;
    std::vector<std::string> choices;
};

class SettingsApp {
    HyprSettings cfg_;
    IslandSettings isl_;
    std::vector<MonitorInfo> mons_;
    int sel_mon_ = 0;
    int active_cat_ = 0;
    int active_item_ = 0;
    int focus_pane_ = 1;
    bool dirty_hypr_ = false;
    bool dirty_mon_ = false;
    bool dirty_isl_ = false;
    bool raw_active_ = false;
    termios orig_term_{};
    std::string status_;

public:
    SettingsApp() {
        cfg_ = load_hypr_settings();
        isl_ = load_island_settings();
        mons_ = load_monitors();
        status_ = t("↑↓/jk navegar · ←→/hl ajustar · Enter ejecutar · s aplicar y guardar",
                    "↑↓/jk move · ←→/hl adjust · Enter run · s apply & save");
    }

    ~SettingsApp() { disable_raw(); }

    std::string t(const std::string& es, const std::string& en) const {
        return (cfg_.lang == "en") ? en : es;
    }

    void enable_raw() {
        if (!::isatty(STDIN_FILENO) || raw_active_) return;
        ::tcgetattr(STDIN_FILENO, &orig_term_);
        termios raw = orig_term_;
        ::cfmakeraw(&raw);
        ::tcsetattr(STDIN_FILENO, TCSADRAIN, &raw);
        std::cout << ALT_ON << HIDE_CUR << std::flush;
        raw_active_ = true;
    }

    void disable_raw() {
        if (!raw_active_) return;
        ::tcsetattr(STDIN_FILENO, TCSADRAIN, &orig_term_);
        std::cout << RESET << SHOW_CUR << ALT_OFF << std::flush;
        raw_active_ = false;
    }

    void run_inline(const std::string& cmd, bool wait_key) {
        disable_raw();
        std::cout << CLEAR << std::flush;
        int rc = std::system(cmd.c_str());
        (void)rc;
        if (wait_key) {
            std::cout << "\n" << ACCENT << t("Presiona Enter para volver...", "Press Enter to return...") << RESET << std::flush;
            std::string dummy;
            std::getline(std::cin, dummy);
        }
        enable_raw();
    }

    MonitorInfo* current_monitor() {
        if (mons_.empty()) return nullptr;
        sel_mon_ = std::clamp(sel_mon_, 0, static_cast<int>(mons_.size()) - 1);
        return &mons_[static_cast<size_t>(sel_mon_)];
    }

    std::vector<std::pair<std::string, std::string>> categories() const {
        return {
            {"󰍹", t("Monitores", "Monitors")},
            {"󰀻", t("Isla", "Island")},
            {"󰏘", t("Tema", "Theme")},
            {"󱂬", "Hyprland"},
            {"󰌌", t("Entrada", "Input")},
            {"󰔟", t("Barra / Pomo", "Bar / Pomo")},
            {"󰕾", t("Audio / Red", "Audio / Net")},
            {"󰒓", t("Sistema", "System")},
        };
    }

    std::vector<Item> get_items(int cat) {
        if (cat == 0) {
            MonitorInfo* m = current_monitor();
            if (!m) {
                return {{t("Recargar monitores", "Reload monitors"), "action", "", "mon_reload",
                         t("Vuelve a consultar hyprctl monitors all -j", "Re-query hyprctl monitors all -j"), "", 0, 0, 0, {}}};
            }
            const auto& b = m->borders;
            double avg_b = std::round((b.top + b.right + b.bottom + b.left) / 4.0);
            std::string mdesc = (m->description.empty() ? m->name : m->description) + " (" + t("←→ cambia de pantalla", "←→ switch display") + ")";
            return {
                {t("Monitor activo", "Active monitor"), "mon_select", "", "", mdesc, "", 0, 0, 0, {}},
                {t("Habilitado", "Enabled"), "mon_bool", "", "", t("Activa o desactiva esta salida de video", "Enable or disable this video output"), "", 0, 0, 0, {}},
                {t("Resolución / Hz", "Resolution / Hz"), "mon_mode", "", "", t("Recorre los modos soportados con ←→", "Cycle supported display modes with ←→"), "", 0, 0, 0, {}},
                {t("Escala", "Scale"), "mon_scale", "", "", t("Factor de escala HiDPI (0.75x a 2.00x)", "HiDPI scaling factor (0.75x to 2.00x)"), "", 0, 0, 0, {}},
                {t("Rotación", "Rotation"), "mon_transform", "", "", t("Orientación de pantalla (0°, 90°, 180°, 270°)", "Display orientation (0°, 90°, 180°, 270°)"), "", 0, 0, 0, {}},
                {t("Acomodo rápido", "Quick arrangement"), "mon_arrange", "", "", t("Coloca este monitor a Der / Izq / Arriba / Abajo / Espejo", "Place monitor Right / Left / Above / Below / Mirror"), "", 0, 0, 0, {}},
                {t("Posición X", "Position X"), "mon_pos", "x", "", t("Ajuste fino horizontal en píxeles (paso 20px)", "Fine horizontal position in pixels (20px step)"), "", 0, 0, 20, {}},
                {t("Posición Y", "Position Y"), "mon_pos", "y", "", t("Ajuste fino vertical en píxeles (paso 20px)", "Fine vertical position in pixels (20px step)"), "", 0, 0, 20, {}},
                {t("Bordes / Overscan (4 lados)", "Borders / Overscan (all 4)"), "mon_border_all", "", "", t("Recorta todos los bordes a la vez (TV HDMI)", "Trim all 4 screen edges at once (HDMI TV)"), "px", avg_b, 200, 4, {}},
                {t("  Borde Arriba (Top)", "  Top border"), "mon_border", "top", "", t("Margen superior reservado para overscan (px)", "Top reserved overscan inset (px)"), "px", 0, 300, 4, {}},
                {t("  Borde Abajo (Bottom)", "  Bottom border"), "mon_border", "bottom", "", t("Margen inferior reservado para overscan (px)", "Bottom reserved overscan inset (px)"), "px", 0, 300, 4, {}},
                {t("  Borde Izquierda (Left)", "  Left border"), "mon_border", "left", "", t("Margen izquierdo reservado para overscan (px)", "Left reserved overscan inset (px)"), "px", 0, 300, 4, {}},
                {t("  Borde Derecha (Right)", "  Right border"), "mon_border", "right", "", t("Margen derecho reservado para overscan (px)", "Right reserved overscan inset (px)"), "px", 0, 300, 4, {}},
                {t("Aplicar y Guardar monitores (s)", "Apply & Save monitors (s)"), "action", "", "mon_save", t("Escribe ~/.config/hypr/monitors.lua y recarga Hyprland", "Write ~/.config/hypr/monitors.lua & reload Hyprland"), "", 0, 0, 0, {}},
                {t("Abrir menú rápido Fuzzel", "Open Fuzzel quick menu"), "action", "", "mon_fuzzel", t("Lanza hypr-displays en Fuzzel (SUPER + SHIFT + M)", "Launch hypr-displays in Fuzzel (SUPER + SHIFT + M)"), "", 0, 0, 0, {}},
                {t("Restablecer a automático", "Reset to automatic"), "action", "", "mon_auto", t("Vuelve a preferred / auto / scale 1 sin bordes", "Restore preferred / auto / scale 1 with 0 borders"), "", 0, 0, 0, {}},
            };
        }
        if (cat == 1) {
            std::vector<std::string> mon_choices = {"auto"};
            for (const auto& m : mons_) {
                if (!m.disabled && !m.name.empty() &&
                    std::find(mon_choices.begin(), mon_choices.end(), m.name) == mon_choices.end()) {
                    mon_choices.push_back(m.name);
                }
            }
            if (!isl_.monitor.empty() &&
                std::find(mon_choices.begin(), mon_choices.end(), isl_.monitor) == mon_choices.end()) {
                mon_choices.push_back(isl_.monitor);
            }
            return {
                {t("Expandir / Ocultar Isla", "Expand / Collapse Island"), "action", "", "island_media", t("Alterna la isla en vivo (SUPER + TAB)", "Toggle interactive island live (SUPER + TAB)"), "", 0, 0, 0, {}},
                {t("Modo Pantalla Completa", "Fullscreen Song Mode"), "action", "", "island_fullscreen", t("Canción a la izquierda y letras animadas a la derecha (island --fullscreen)", "Song on left & animated lyrics on right (island --fullscreen)"), "", 0, 0, 0, {}},
                {t("Mover Isla al otro monitor", "Move Island to next monitor"), "action", "", "island_next_mon", t("Cambia la isla de pantalla al instante (tecla M o botón 󰍹)", "Move island to the next screen live (key M or 󰍹 button)"), "", 0, 0, 0, {}},
                {t("Monitor de la Isla", "Island monitor"), "isl_choice", "monitor", "", t("auto = monitor enfocado · o fija un monitor (ej. eDP-1, HDMI-A-1)", "auto = focused monitor · or pin a specific output"), "", 0, 0, 0, mon_choices},
                {t("Iniciar en modo Hover", "Start in Hover mode"), "action", "", "island_start_collapsed", t("Deja la barra de hover lista arriba sin desplegar", "Keep collapsed hover trigger ready at top center"), "", 0, 0, 0, {}},
                {t("Detener Isla (0 MB RAM)", "Stop Island (0 MB RAM)"), "action", "", "island_stop", t("Cierra completamente el proceso de la isla", "Terminate the island process completely"), "", 0, 0, 0, {}},
                {t("Iniciar con Hyprland", "Autostart with Hyprland"), "isl_bool", "autostart", "", t("Arranca la isla en modo hover al iniciar sesión", "Launch island in hover mode on login"), "", 0, 0, 0, {}},
                {t("Abrir al pasar el cursor", "Open on hover"), "isl_bool", "hover_open", "", t("Despliega la isla al pasar el puntero por la barra superior", "Expand island when hovering the top trigger"), "", 0, 0, 0, {}},
                {t("Ocultar al salir el cursor", "Hide on pointer leave"), "isl_bool", "auto_hide_leave", "", t("Se colapsa sola cuando sacas el cursor de la isla", "Auto-collapse when cursor leaves the island"), "", 0, 0, 0, {}},
                {t("Ocultar al abrir programa", "Hide when app opens"), "isl_bool", "auto_hide_on_app", "", t("Se oculta automáticamente cuando se abre cualquier ventana", "Auto-collapse whenever any new window opens"), "", 0, 0, 0, {}},
                {t("Estilo colapsado", "Collapsed style"), "isl_choice", "collapsed_style", "", t("bar = línea fina minimalista · mini = cápsula con canción/pomo", "bar = thin minimal line · mini = compact track/pomo pill"), "", 0, 0, 0, {"bar", "mini"}},
                {t("Pestaña por defecto", "Default tab"), "isl_choice", "default_tab", "", t("Pestaña inicial al lanzar la isla", "Initial tab when opening the island"), "", 0, 0, 0, {"spotify", "pomodoro", "localsend", "sys"}},
                {t("Mostrar letras por defecto", "Show lyrics by default"), "isl_bool", "show_lyrics", "", t("Muestra u oculta las letras sincronizadas en Spotify", "Show or hide synced lyrics in Spotify tab"), "", 0, 0, 0, {}},
                {t("Ancho de la isla", "Island width"), "isl_int", "width", "", t("Ancho total de la isla desplegada", "Total width of the expanded island"), "px", 340, 680, 10, {}},
                {t("Alto caja de letras", "Lyrics box height"), "isl_int", "lyrics_height", "", t("Altura del panel desplazable de letras sincronizadas", "Height of the scrollable synced lyrics panel"), "px", 70, 260, 10, {}},
                {t("Margen superior", "Top margin"), "isl_int", "margin_top", "", t("Distancia desde la parte inferior de Waybar", "Gap below Waybar"), "px", 0, 50, 2, {}},
                {t("Retraso al aparecer", "Show delay (hover)"), "isl_int", "show_delay_ms", "", t("Cooldown al mantener el cursor arriba antes de abrir la isla", "Dwell cooldown on top bar before expanding the island"), "ms", 0, 5000, 250, {}},
                {t("Retraso al ocultar", "Hide delay"), "isl_int", "hide_delay_ms", "", t("Cooldown tras quitar el cursor antes de ocultarse (si no está fijada)", "Grace cooldown after cursor leaves before collapsing (unless pinned)"), "ms", 200, 6000, 250, {}},
                {t("Aplicar y Guardar Isla (s)", "Apply & Save Island (s)"), "action", "", "island_save", t("Guarda ~/.config/hypr/island.json y recarga en vivo", "Save ~/.config/hypr/island.json & live-reload"), "", 0, 0, 0, {}},
                {t("Restaurar defaults Isla", "Reset Island defaults"), "action", "", "island_reset", t("Restaura la configuración por defecto de la isla", "Restore default island settings"), "", 0, 0, 0, {}},
            };
        }
        if (cat == 2) {
            return {
                {t("Tema Gris-Azul (Graphite Fjord)", "Grey-Blue Slate (Graphite Fjord)"), "action", "", "theme_slate", t("Aplica la paleta mate gris-azul con acentos minerales suaves", "Apply matte grey-blue slate palette with chalky mineral accents"), "", 0, 0, 0, {}},
                {t("Elegir wallpaper y tema", "Choose wallpaper & theme"), "action", "", "theme_select", t("Selector de wallpapers estáticos y video en Fuzzel", "Pick static or video wallpaper in Fuzzel"), "", 0, 0, 0, {}},
                {t("Wallpaper aleatorio", "Random wallpaper"), "action", "", "theme_random", t("Aplica un fondo al azar y actualiza toda la paleta", "Apply a random wallpaper & refresh all themes"), "", 0, 0, 0, {}},
                {t("Color picker en pantalla", "Screen color picker"), "action", "", "theme_picker", t("Gotero: haz clic en cualquier píxel para teñir el tema", "Eyedropper: click any pixel on screen to theme system"), "", 0, 0, 0, {}},
                {t("Paleta de colores", "Color wheel palette"), "action", "", "theme_palette", t("Selector visual de color hexadecimal", "Pick a custom hex color visually"), "", 0, 0, 0, {}},
                {t("Regenerar tema automático", "Regenerate auto theme"), "action", "", "theme_auto", t("Recalcula la paleta desde el wallpaper activo", "Re-extract palette from current wallpaper"), "", 0, 0, 0, {}},
            };
        }
        if (cat == 3) {
            return {
                {t("Gaps internos", "Inner gaps"), "int", "gaps_in", "", t("Espacio entre ventanas tileadas", "Gap between tiled windows"), "px", 0, 30, 1, {}},
                {t("Gaps externos", "Outer gaps"), "int", "gaps_out", "", t("Margen hacia los bordes del monitor", "Margin to monitor edges"), "px", 0, 40, 2, {}},
                {t("Grosor de borde", "Border size"), "int", "border_size", "", t("Ancho del borde activo e inactivo", "Active & inactive window border width"), "px", 0, 6, 1, {}},
                {t("Redondeo de esquinas", "Corner rounding"), "int", "rounding", "", t("0 px = bordes rectos minimalistas", "0 px = sharp minimalist corners"), "px", 0, 16, 1, {}},
                {t("Opacidad activa", "Active opacity"), "float", "active_opacity", "", t("Transparencia de la ventana enfocada", "Opacity of the focused window"), "", 0.50, 1.00, 0.02, {}},
                {t("Opacidad inactiva", "Inactive opacity"), "float", "inactive_opacity", "", t("Transparencia de ventanas sin foco", "Opacity of unfocused windows"), "", 0.50, 1.00, 0.02, {}},
                {t("Blur (desenfoque)", "Background blur"), "bool", "blur_enabled", "", t("Desenfoque detrás de ventanas traslúcidas", "Blur behind translucent windows"), "", 0, 0, 0, {}},
                {t("Sombras", "Window shadows"), "bool", "shadow_enabled", "", t("Resplandor/sombra dinámica alrededor de ventanas", "Dynamic glow/shadow around windows"), "", 0, 0, 0, {}},
                {t("Animaciones", "Animations"), "bool", "animations_enabled", "", t("Transiciones suaves al mover y abrir ventanas", "Smooth window open & workspace transitions"), "", 0, 0, 0, {}},
                {t("Layout de mosaico", "Tiling layout"), "layout", "layout", "", t("Alterna entre dwindle y master", "Switch between dwindle and master layout"), "", 0, 0, 0, {}},
                {t("Aplicar y Guardar (s)", "Apply & Save (s)"), "action", "", "hypr_save", t("Guarda ~/.config/hypr/settings.lua y recarga Hyprland", "Save ~/.config/hypr/settings.lua & reload Hyprland"), "", 0, 0, 0, {}},
                {t("Restaurar defaults", "Restore defaults"), "action", "", "hypr_reset", t("Restaura los valores originales minimalistas", "Restore default minimalist Hyprland values"), "", 0, 0, 0, {}},
            };
        }
        if (cat == 4) {
            return {
                {t("Ver todos los atajos", "View all keybinds"), "action", "", "keybinds", t("Abre el visor buscable de atajos en Fuzzel (SUPER + F1)", "Open searchable Fuzzel keybind cheatsheet (SUPER + F1)"), "", 0, 0, 0, {}},
                {t("Cambiar idioma del teclado", "Switch keyboard layout"), "action", "", "switch_kb", t("Alterna US ⇄ LATAM ahora mismo (ALT + SPACE)", "Toggle US ⇄ LATAM keyboard layout (ALT + SPACE)"), "", 0, 0, 0, {}},
                {t("Sensibilidad del mouse", "Mouse sensitivity"), "float", "sensitivity", "", t("Sensibilidad del puntero (-1.00 a +1.00)", "Pointer sensitivity (-1.00 to +1.00)"), "", -1.0, 1.0, 0.05, {}},
                {t("Touchpad scroll natural", "Touchpad natural scroll"), "bool", "natural_scroll", "", t("Invierte la dirección de desplazamiento táctil", "Invert touchpad scroll direction"), "", 0, 0, 0, {}},
                {t("Velocidad scroll touchpad", "Touchpad scroll factor"), "float", "scroll_factor", "", t("Multiplicador de velocidad del touchpad", "Touchpad scroll speed multiplier"), "x", 0.10, 1.50, 0.05, {}},
                {t("Aplicar cambios de entrada (s)", "Apply input changes (s)"), "action", "", "hypr_save", t("Guarda settings.lua y recarga Hyprland", "Save settings.lua & reload Hyprland"), "", 0, 0, 0, {}},
            };
        }
        if (cat == 5) {
            return {
                {t("Isla Interactiva (Spotify)", "Interactive Island (Spotify)"), "action", "", "island_media", t("Mostrar / ocultar isla de Spotify y letras (SUPER + TAB)", "Toggle Spotify & lyrics island (SUPER + TAB)"), "", 0, 0, 0, {}},
                {t("Isla: Modo Pantalla Completa", "Island: Fullscreen Song Mode"), "action", "", "island_fullscreen", t("Canción a la izquierda y letras animadas a la derecha", "Song on left & animated lyrics on right"), "", 0, 0, 0, {}},
                {t("Isla: Mover al otro monitor", "Island: Move to next monitor"), "action", "", "island_next_mon", t("Mueve la isla entre tus monitores conectados", "Move the island across connected monitors"), "", 0, 0, 0, {}},
                {t("Isla: Temporizador Pomodoro", "Island: Pomodoro Timer"), "action", "", "island_pomo", t("Abre la isla directo en Pomodoro (SUPER + SHIFT + P)", "Open island directly on Pomodoro tab (SUPER + SHIFT + P)"), "", 0, 0, 0, {}},
                {t("Isla: Capa LocalSend", "Island: LocalSend Layer"), "action", "", "island_localsend", t("Abre la isla en LocalSend (SUPER + SHIFT + TAB)", "Open island on LocalSend overlay (SUPER + SHIFT + TAB)"), "", 0, 0, 0, {}},
                {t("Iniciar / Pausar Pomodoro", "Start / Pause Pomodoro"), "action", "", "pomo_toggle", t("Control rápido del temporizador (SUPER + ALT + P)", "Quick toggle Pomodoro countdown (SUPER + ALT + P)"), "", 0, 0, 0, {}},
                {t("Recargar Waybar", "Reload Waybar"), "action", "", "waybar_reload", t("Recarga config.jsonc y style.css en vivo (SIGUSR2)", "Live-reload Waybar config & CSS (SIGUSR2)"), "", 0, 0, 0, {}},
                {t("Mostrar / Ocultar Waybar", "Show / Hide Waybar"), "action", "", "waybar_toggle", t("Alterna visibilidad de la barra superior (SIGUSR1)", "Toggle top statusbar visibility (SIGUSR1)"), "", 0, 0, 0, {}},
            };
        }
        if (cat == 6) {
            return {
                {t("Control de volumen", "Volume control"), "action", "", "audio", t("Abre pwvucontrol o pavucontrol (PipeWire)", "Launch pwvucontrol or pavucontrol (PipeWire)"), "", 0, 0, 0, {}},
                {t("Wi-Fi y Red (nmtui)", "Wi-Fi & Network (nmtui)"), "action", "", "nmtui", t("Configura redes dentro de esta misma terminal", "Configure networks inline inside this terminal"), "", 0, 0, 0, {}},
                {"Bluetooth (Blueman)", "action", "", "bluetooth", t("Empareja y administra dispositivos Bluetooth", "Pair and manage Bluetooth devices"), "", 0, 0, 0, {}},
            };
        }
        return {
            {t("Idioma / Language", "Language / Idioma"), "lang", "lang", "", t("Cambia el idioma de Settings y de la Isla (ES ⇄ EN) al instante", "Switch Settings & Island UI language (ES ⇄ EN) live"), "", 0, 0, 0, {}},
            {t("Monitor de recursos (btop)", "System monitor (btop)"), "action", "", "btop", t("CPU, RAM, red y procesos inline", "CPU, RAM, network & processes inline"), "", 0, 0, 0, {}},
            {t("Info del sistema (fastfetch)", "System info (fastfetch)"), "action", "", "fastfetch", t("Resumen de hardware, kernel y entorno", "Hardware, kernel & desktop summary"), "", 0, 0, 0, {}},
            {t("Estado Git de ~/dotfiles", "Git status of ~/dotfiles"), "action", "", "git_status", t("Muestra rama activa y archivos modificados", "Show active branch and modified files"), "", 0, 0, 0, {}},
            {t("Re-desplegar y compilar", "Re-deploy & compile"), "action", "", "deploy", t("Ejecuta ~/dotfiles/install.sh --no-packages", "Run ~/dotfiles/install.sh --no-packages"), "", 0, 0, 0, {}},
            {t("Recargar Hyprland", "Reload Hyprland"), "action", "", "hypr_reload", t("Ejecuta hyprctl reload inmediatamente", "Run hyprctl reload immediately"), "", 0, 0, 0, {}},
        };
    }

    int& hypr_int_ref(const std::string& k) {
        if (k == "gaps_in") return cfg_.gaps_in;
        if (k == "gaps_out") return cfg_.gaps_out;
        if (k == "border_size") return cfg_.border_size;
        return cfg_.rounding;
    }
    double& hypr_dbl_ref(const std::string& k) {
        if (k == "active_opacity") return cfg_.active_opacity;
        if (k == "inactive_opacity") return cfg_.inactive_opacity;
        if (k == "sensitivity") return cfg_.sensitivity;
        return cfg_.scroll_factor;
    }
    bool& hypr_bool_ref(const std::string& k) {
        if (k == "blur_enabled") return cfg_.blur_enabled;
        if (k == "shadow_enabled") return cfg_.shadow_enabled;
        if (k == "animations_enabled") return cfg_.animations_enabled;
        return cfg_.natural_scroll;
    }
    bool& isl_bool_ref(const std::string& k) {
        if (k == "autostart") return isl_.autostart;
        if (k == "hover_open") return isl_.hover_open;
        if (k == "auto_hide_leave") return isl_.auto_hide_leave;
        if (k == "auto_hide_on_app") return isl_.auto_hide_on_app;
        return isl_.show_lyrics;
    }
    int& isl_int_ref(const std::string& k) {
        if (k == "width") return isl_.width;
        if (k == "lyrics_height") return isl_.lyrics_height;
        if (k == "margin_top") return isl_.margin_top;
        if (k == "show_delay_ms") return isl_.show_delay_ms;
        return isl_.hide_delay_ms;
    }
    std::string& isl_str_ref(const std::string& k) {
        if (k == "collapsed_style") return isl_.collapsed_style;
        if (k == "monitor") return isl_.monitor;
        return isl_.default_tab;
    }

    void cycle_monitor_arrangement(int dir) {
        if (mons_.size() < 2) {
            status_ = t("Se necesitan 2+ monitores para cambiar el acomodo", "2+ monitors required to change arrangement");
            return;
        }
        MonitorInfo* m = current_monitor();
        const MonitorInfo* other = nullptr;
        for (size_t i = 0; i < mons_.size(); ++i) {
            if (static_cast<int>(i) != sel_mon_ && !mons_[i].disabled) { other = &mons_[i]; break; }
        }
        if (!m || !other) return;
        auto [mw, mh] = logical_size(*m);
        auto [ow, oh] = logical_size(*other);
        struct Preset { std::string lbl; int x, y; std::string mir; };
        std::vector<Preset> presets = {
            {t("Derecha", "Right"), other->x + ow, other->y, "none"},
            {t("Izquierda", "Left"), other->x - mw, other->y, "none"},
            {t("Arriba", "Above"), other->x, other->y - mh, "none"},
            {t("Abajo", "Below"), other->x, other->y + oh, "none"},
            {t("Espejo", "Mirror"), other->x, other->y, other->name},
        };
        int cur = 0;
        if (m->mirror_of == other->name) cur = 4;
        else if (m->x < other->x) cur = 1;
        else if (m->y < other->y) cur = 2;
        else if (m->y > other->y) cur = 3;
        int n = static_cast<int>(presets.size());
        const auto& p = presets[((cur + dir) % n + n) % n];
        m->x = p.x; m->y = p.y; m->mirror_of = p.mir;
        dirty_mon_ = true;
        status_ = m->name + ": " + p.lbl + " (" + other->name + ") · " + t("pulsa s para aplicar", "press s to apply");
    }

    void adjust_item(const Item& it, int dir) {
        if (it.kind == "lang") {
            cfg_.lang = (cfg_.lang == "es") ? "en" : "es";
            save_hypr_settings(cfg_, false);
            status_ = t("Idioma cambiado a Español (Settings e Isla actualizados)",
                        "Language switched to English (Settings & Island updated)");
        } else if (it.kind == "int") {
            int& ref = hypr_int_ref(it.key);
            int nv = std::clamp(ref + dir * static_cast<int>(it.step_v), static_cast<int>(it.min_v), static_cast<int>(it.max_v));
            if (nv != ref) { ref = nv; dirty_hypr_ = true; status_ = t("Ajuste modificado · pulsa 's' para aplicar y guardar", "Setting modified · press 's' to apply & save"); }
        } else if (it.kind == "float") {
            double& ref = hypr_dbl_ref(it.key);
            double nv = std::round(std::clamp(ref + dir * it.step_v, it.min_v, it.max_v) * 100.0) / 100.0;
            if (std::abs(nv - ref) > 1e-4) { ref = nv; dirty_hypr_ = true; status_ = t("Ajuste modificado · pulsa 's' para aplicar y guardar", "Setting modified · press 's' to apply & save"); }
        } else if (it.kind == "bool") {
            bool& ref = hypr_bool_ref(it.key);
            ref = !ref; dirty_hypr_ = true;
            status_ = t("Ajuste modificado · pulsa 's' para aplicar y guardar", "Setting modified · press 's' to apply & save");
        } else if (it.kind == "layout") {
            cfg_.layout = (cfg_.layout == "dwindle") ? "master" : "dwindle";
            dirty_hypr_ = true;
            status_ = "Layout: " + cfg_.layout + " · " + t("pulsa 's' para aplicar", "press 's' to apply");
        } else if (it.kind == "isl_bool") {
            bool& ref = isl_bool_ref(it.key);
            ref = !ref; dirty_isl_ = true;
            status_ = t("Configuración de Isla modificada · pulsa 's' para aplicar", "Island setting modified · press 's' to apply");
        } else if (it.kind == "isl_int") {
            int& ref = isl_int_ref(it.key);
            int nv = std::clamp(ref + dir * static_cast<int>(it.step_v), static_cast<int>(it.min_v), static_cast<int>(it.max_v));
            if (nv != ref) { ref = nv; dirty_isl_ = true; status_ = t("Configuración de Isla modificada · pulsa 's' para aplicar", "Island setting modified · press 's' to apply"); }
        } else if (it.kind == "isl_choice") {
            std::string& ref = isl_str_ref(it.key);
            auto f = std::find(it.choices.begin(), it.choices.end(), ref);
            int cur = (f != it.choices.end()) ? static_cast<int>(f - it.choices.begin()) : 0;
            int n = static_cast<int>(it.choices.size());
            ref = it.choices[((cur + dir) % n + n) % n];
            dirty_isl_ = true;
            status_ = it.key + ": " + ref + " · " + t("pulsa 's' para aplicar", "press 's' to apply");
        } else if (it.kind == "mon_select" && !mons_.empty()) {
            int n = static_cast<int>(mons_.size());
            sel_mon_ = ((sel_mon_ + dir) % n + n) % n;
            status_ = t("Monitor seleccionado: ", "Selected monitor: ") + mons_[static_cast<size_t>(sel_mon_)].name;
        } else if (MonitorInfo* m = current_monitor(); m != nullptr) {
            if (it.kind == "mon_bool") {
                m->disabled = !m->disabled; dirty_mon_ = true;
                status_ = m->name + " · " + t("pulsa s para aplicar", "press s to apply");
            } else if (it.kind == "mon_mode") {
                std::vector<std::string> modes = {"preferred"};
                modes.insert(modes.end(), m->modes.begin(), m->modes.end());
                auto f = std::find(modes.begin(), modes.end(), m->selected_mode);
                int cur = (f != modes.end()) ? static_cast<int>(f - modes.begin()) : 0;
                int n = static_cast<int>(modes.size());
                m->selected_mode = modes[((cur + dir) % n + n) % n];
                dirty_mon_ = true;
                status_ = m->name + ": " + m->selected_mode + " · " + t("pulsa s para aplicar", "press s to apply");
            } else if (it.kind == "mon_scale") {
                const std::array<double, 6> sc = {0.75, 1.0, 1.25, 1.5, 1.75, 2.0};
                int cur = 1;
                double bd = 1e9;
                for (int i = 0; i < 6; ++i) {
                    if (std::abs(sc[i] - m->scale) < bd) { bd = std::abs(sc[i] - m->scale); cur = i; }
                }
                m->scale = sc[std::clamp(cur + dir, 0, 5)];
                dirty_mon_ = true;
                status_ = m->name + " · " + t("pulsa s para aplicar", "press s to apply");
            } else if (it.kind == "mon_transform") {
                m->transform = ((m->transform + dir) % 4 + 4) % 4;
                dirty_mon_ = true;
                status_ = m->name + ": " + std::to_string(m->transform * 90) + "° · " + t("pulsa s para aplicar", "press s to apply");
            } else if (it.kind == "mon_arrange") {
                cycle_monitor_arrangement(dir);
            } else if (it.kind == "mon_pos") {
                if (it.key == "x") m->x += dir * 20;
                else m->y += dir * 20;
                m->mirror_of = "none";
                dirty_mon_ = true;
                status_ = m->name + ": (" + std::to_string(m->x) + ", " + std::to_string(m->y) + ")";
            } else if (it.kind == "mon_border_all") {
                int cur = static_cast<int>(std::lround((m->borders.top + m->borders.right + m->borders.bottom + m->borders.left) / 4.0));
                int nv = std::clamp(cur + dir * 4, 0, 260);
                m->borders = {nv, nv, nv, nv};
                dirty_mon_ = true;
                status_ = "Bordes " + m->name + ": " + std::to_string(nv) + "px · " + t("pulsa 's'", "press 's'");
            } else if (it.kind == "mon_border") {
                int* side = &m->borders.top;
                if (it.key == "right") side = &m->borders.right;
                else if (it.key == "bottom") side = &m->borders.bottom;
                else if (it.key == "left") side = &m->borders.left;
                *side = std::clamp(*side + dir * 4, 0, 300);
                dirty_mon_ = true;
                status_ = "Borde " + it.key + ": " + std::to_string(*side) + "px · " + t("pulsa 's'", "press 's'");
            }
        }
    }

    void save_all_dirty() {
        std::vector<std::string> msgs;
        if (dirty_mon_ || active_cat_ == 0) {
            if (!mons_.empty() && save_and_apply_monitors(mons_)) {
                dirty_mon_ = false;
                mons_ = load_monitors();
                msgs.emplace_back("monitors.lua");
            }
        }
        if (dirty_isl_ || active_cat_ == 1) {
            save_island_settings(isl_);
            dirty_isl_ = false;
            msgs.emplace_back("island.json");
        }
        if (dirty_hypr_ || active_cat_ == 3 || active_cat_ == 4) {
            if (save_hypr_settings(cfg_)) {
                dirty_hypr_ = false;
                msgs.emplace_back("settings.lua");
            }
        }
        if (!msgs.empty()) {
            std::string joined;
            for (size_t i = 0; i < msgs.size(); ++i) { if (i > 0) joined += ", "; joined += msgs[i]; }
            status_ = t("Aplicado y guardado (", "Applied & saved (") + joined + ")";
        } else {
            run_cmd({"hyprctl", "reload"}, "", false);
            status_ = t("Hyprland recargado", "Hyprland reloaded");
        }
    }

    void run_action(const std::string& act) {
        fs::path scripts = xdg_config_home() / "hypr" / "scripts";
        if (!fs::is_directory(scripts)) scripts = self_dir();

        if (act == "mon_reload") {
            mons_ = load_monitors();
            status_ = std::to_string(mons_.size()) + t(" monitores detectados", " monitors detected");
        } else if (act == "mon_save") {
            save_and_apply_monitors(mons_); dirty_mon_ = false; mons_ = load_monitors();
            status_ = t("Guardado en monitors.lua y aplicado", "Saved to monitors.lua & applied");
        } else if (act == "mon_auto") {
            save_and_apply_monitors({}, true); dirty_mon_ = false; mons_ = load_monitors();
            status_ = t("Monitores restablecidos a preferred / auto", "Monitors reset to preferred / auto");
        } else if (act == "mon_fuzzel") {
            spawn_detached({script_bin(scripts, "hypr-displays")});
            status_ = t("Selector de monitores abierto en Fuzzel", "Monitor picker opened in Fuzzel");
        } else if (act == "theme_slate") {
            spawn_detached({(scripts / "theme-switch.sh").string(), "--slate"});
            status_ = t("Paleta Gris-Azul (Graphite Fjord) aplicada", "Grey-Blue Slate (Graphite Fjord) palette applied");
        } else if (act == "theme_select") {
            spawn_detached({(scripts / "theme-switch.sh").string(), "--select"});
            status_ = t("Selector de wallpaper abierto en Fuzzel", "Wallpaper picker opened in Fuzzel");
        } else if (act == "theme_random") {
            spawn_detached({(scripts / "theme-switch.sh").string(), "--random"});
            status_ = t("Aplicando wallpaper y tema aleatorio...", "Applying random wallpaper & theme...");
        } else if (act == "theme_picker") {
            spawn_detached({(scripts / "theme-switch.sh").string(), "--picker"});
            status_ = t("Gotero activado: haz clic en la pantalla", "Eyedropper active: click anywhere on screen");
        } else if (act == "theme_palette") {
            spawn_detached({(scripts / "theme-switch.sh").string(), "--palette"});
            status_ = t("Selector de paleta abierto", "Color wheel opened");
        } else if (act == "theme_auto") {
            spawn_detached({(scripts / "theme-switch.sh").string(), "--auto"});
            status_ = t("Regenerando tema automático...", "Regenerating automatic theme...");
        } else if (act == "hypr_save") {
            save_hypr_settings(cfg_); dirty_hypr_ = false;
            status_ = t("Guardado en settings.lua y recargado", "Saved to settings.lua & reloaded");
        } else if (act == "hypr_reset") {
            std::string cur_lang = cfg_.lang;
            cfg_ = HyprSettings{};
            cfg_.lang = cur_lang;
            save_hypr_settings(cfg_); dirty_hypr_ = false;
            status_ = t("Valores por defecto restaurados", "Default values restored");
        } else if (act == "keybinds") {
            spawn_detached({script_bin(scripts, "keybinds")});
            status_ = t("Visor de atajos abierto en Fuzzel", "Keybinds viewer opened in Fuzzel");
        } else if (act == "switch_kb") {
            spawn_detached({(scripts / "switch-kb.sh").string()});
            status_ = t("Idioma del teclado alternado (US ⇄ LATAM)", "Keyboard layout toggled (US ⇄ LATAM)");
        } else if (act == "island_media") {
            spawn_detached({script_bin(scripts, "island"), "--toggle"});
            status_ = t("Isla Interactiva alternada", "Interactive Island toggled");
        } else if (act == "island_fullscreen") {
            spawn_detached({script_bin(scripts, "island"), "--fullscreen"});
            status_ = t("Modo pantalla completa de canción alternado", "Fullscreen song mode toggled");
        } else if (act == "island_next_mon") {
            spawn_detached({script_bin(scripts, "island"), "--next-monitor"});
            status_ = t("Isla movida al siguiente monitor", "Island moved to next monitor");
        } else if (act == "island_pomo") {
            spawn_detached({script_bin(scripts, "island"), "--toggle", "--tab", "pomodoro"});
            status_ = t("Isla abierta en Pomodoro", "Island toggled on Pomodoro tab");
        } else if (act == "island_localsend") {
            spawn_detached({script_bin(scripts, "island"), "--toggle", "--tab", "localsend"});
            status_ = t("Isla alternada en LocalSend", "Island toggled on LocalSend tab");
        } else if (act == "island_start_collapsed") {
            spawn_detached({script_bin(scripts, "island"), "--start-collapsed"});
            status_ = t("Isla lista en modo Hover arriba al centro", "Island ready in top-center Hover mode");
        } else if (act == "island_stop") {
            spawn_detached({script_bin(scripts, "island"), "--stop"});
            status_ = t("Isla detenida (0 MB RAM)", "Island stopped (0 MB RAM)");
        } else if (act == "island_save") {
            save_island_settings(isl_); dirty_isl_ = false;
            status_ = t("Guardado en island.json y recargado en vivo", "Saved to island.json & reloaded live");
        } else if (act == "island_reset") {
            isl_ = IslandSettings{};
            save_island_settings(isl_); dirty_isl_ = false;
            status_ = t("Configuración por defecto de la Isla restaurada", "Island defaults restored");
        } else if (act == "pomo_toggle") {
            spawn_detached({script_bin(scripts, "pomodoro"), "toggle"});
            status_ = t("Pomodoro alternado", "Pomodoro toggled");
        } else if (act == "waybar_reload") {
            spawn_shell_detached("pkill -SIGUSR2 -x waybar || waybar");
            status_ = t("Waybar recargada", "Waybar reloaded");
        } else if (act == "waybar_toggle") {
            spawn_shell_detached("pkill -SIGUSR1 -x waybar");
            status_ = t("Visibilidad de Waybar alternada", "Waybar visibility toggled");
        } else if (act == "audio") {
            spawn_shell_detached("pwvucontrol || pavucontrol");
            status_ = t("Control de audio abierto", "Audio mixer opened");
        } else if (act == "nmtui") {
            run_inline("nmtui", false);
            status_ = t("Configuración de red cerrada", "Network configuration closed");
        } else if (act == "bluetooth") {
            spawn_shell_detached("blueman-manager || kitty -e bluetoothctl");
            status_ = t("Gestor Bluetooth abierto", "Bluetooth manager opened");
        } else if (act == "btop") {
            run_inline("btop", false);
            status_ = t("Monitor btop cerrado", "btop monitor closed");
        } else if (act == "fastfetch") {
            run_inline("fastfetch", true);
            status_ = t("Información del sistema consultada", "System info viewed");
        } else if (act == "git_status") {
            run_inline("git -C ~/dotfiles branch -vv && echo && git -C ~/dotfiles status -sb", true);
            status_ = t("Estado Git consultado", "Git status viewed");
        } else if (act == "deploy") {
            run_inline("~/dotfiles/install.sh --no-packages", true);
            status_ = t("Dotfiles re-desplegados y compilados", "Dotfiles re-deployed & compiled");
        } else if (act == "hypr_reload") {
            spawn_detached({"hyprctl", "reload"});
            status_ = t("Hyprland recargado", "Hyprland reloaded");
        }
    }

    std::string bar_str(double val, double mn, double mx, int w = 12) const {
        double ratio = (mx <= mn) ? 0.0 : std::clamp((val - mn) / (mx - mn), 0.0, 1.0);
        int fill = static_cast<int>(std::lround(ratio * w));
        return std::string(ACCENT) + repeat_str("━", fill) + DIM + repeat_str("─", w - fill) + RESET;
    }

    std::string format_value(const Item& it, bool sel) {
        char buf[128];
        if (it.kind == "action") {
            return sel ? (std::string(ACCENT) + "[ Enter ]" + RESET) : (std::string(DIM) + "[ " + t("Ejecutar", "Run") + " ]" + RESET);
        }
        if (it.kind == "lang") {
            std::string lbl = (cfg_.lang == "es") ? "Español (ES)" : "English (EN)";
            return std::string(BOLD) + ACCENT + "◀ " + lbl + " ▶" + RESET;
        }
        if (it.kind == "bool") {
            bool v = hypr_bool_ref(it.key);
            return v ? (std::string(BOLD) + ACCENT + "[ ON  ]" + RESET) : (std::string(DIM) + "[ OFF ]" + RESET);
        }
        if (it.kind == "layout") return std::string(BOLD) + TEAL + "[ " + cfg_.layout + " ]" + RESET;
        if (it.kind == "int") {
            int v = hypr_int_ref(it.key);
            std::snprintf(buf, sizeof(buf), "%3d%s", v, it.unit.c_str());
            return bar_str(v, it.min_v, it.max_v) + " " + BOLD + buf + RESET;
        }
        if (it.kind == "float") {
            double v = hypr_dbl_ref(it.key);
            std::snprintf(buf, sizeof(buf), "%5.2f%s", v, it.unit.c_str());
            return bar_str(v, it.min_v, it.max_v) + " " + BOLD + buf + RESET;
        }
        if (it.kind == "isl_bool") {
            bool v = isl_bool_ref(it.key);
            return v ? (std::string(BOLD) + ACCENT + "[ ON  ]" + RESET) : (std::string(DIM) + "[ OFF ]" + RESET);
        }
        if (it.kind == "isl_choice") return std::string(BOLD) + TEAL + "◀ " + isl_str_ref(it.key) + " ▶" + RESET;
        if (it.kind == "isl_int") {
            int v = isl_int_ref(it.key);
            std::snprintf(buf, sizeof(buf), "%4d%s", v, it.unit.c_str());
            return bar_str(v, it.min_v, it.max_v) + " " + BOLD + buf + RESET;
        }

        MonitorInfo* m = current_monitor();
        if (!m) return "";
        if (it.kind == "mon_select") {
            return std::string(BOLD) + ACCENT + "◀ " + m->name + " (" + std::to_string(sel_mon_ + 1) + "/" + std::to_string(mons_.size()) + ") ▶" + RESET;
        }
        if (it.kind == "mon_bool") return m->disabled ? (std::string(DIM) + "[ OFF ]" + RESET) : (std::string(BOLD) + ACCENT + "[ ON  ]" + RESET);
        if (it.kind == "mon_mode") return std::string(BOLD) + BRIGHT + "◀ " + m->selected_mode + " ▶" + RESET;
        if (it.kind == "mon_scale") {
            std::snprintf(buf, sizeof(buf), "%.2fx", m->scale);
            return std::string(BOLD) + TEAL + "◀ " + buf + " ▶" + RESET;
        }
        if (it.kind == "mon_transform") return std::string(BOLD) + TEAL + "◀ " + std::to_string(m->transform * 90) + "° ▶" + RESET;
        if (it.kind == "mon_arrange") {
            if (m->mirror_of != "none") return std::string(BOLD) + TEAL + "◀ " + t("Espejo", "Mirror") + ": " + m->mirror_of + " ▶" + RESET;
            return std::string(BOLD) + TEAL + "◀ (" + std::to_string(m->x) + ", " + std::to_string(m->y) + ") · ←→ ▶" + RESET;
        }
        if (it.kind == "mon_pos") {
            int v = (it.key == "x") ? m->x : m->y;
            std::snprintf(buf, sizeof(buf), "%5d px", v);
            return std::string(BOLD) + buf + RESET;
        }
        if (it.kind == "mon_border_all" || it.kind == "mon_border") {
            int v = static_cast<int>(it.min_v);
            if (it.kind == "mon_border") {
                if (it.key == "top") v = m->borders.top;
                else if (it.key == "right") v = m->borders.right;
                else if (it.key == "bottom") v = m->borders.bottom;
                else v = m->borders.left;
            }
            std::snprintf(buf, sizeof(buf), "%3dpx", v);
            return bar_str(v, 0, 200) + " " + BOLD + (v > 0 ? ERR : BRIGHT) + buf + RESET;
        }
        return "";
    }

    int render_monitor_map(std::ostringstream& out, int start_r, int x0, int max_w) {
        if (mons_.empty() || max_w < 30) return start_r;
        int box_w = std::min(24, std::max(16, (max_w - 4) / std::max(1, static_cast<int>(mons_.size()))));
        std::vector<size_t> order(mons_.size());
        for (size_t i = 0; i < mons_.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return std::tie(mons_[a].x, mons_[a].y) < std::tie(mons_[b].x, mons_[b].y);
        });

        std::string r0, r1, r2, r3;
        int inner = box_w - 2;
        for (size_t idx : order) {
            const auto& m = mons_[idx];
            bool sel = (static_cast<int>(idx) == sel_mon_);
            const char* col = sel ? ACCENT : DIM;
            auto [lw, lh] = logical_size(m);
            bool hb = m.borders.any();
            std::string title = m.name + (sel ? " *" : "");
            std::string sub;
            if (m.disabled) sub = "OFF";
            else if (hb) sub = "B:" + std::to_string(m.borders.top) + "/" + std::to_string(m.borders.right) + "/" + std::to_string(m.borders.bottom) + "/" + std::to_string(m.borders.left);
            else sub = std::to_string(lw) + "x" + std::to_string(lh) + " (" + std::to_string(m.x) + "," + std::to_string(m.y) + ")";

            r0 += std::string(col) + "┌" + repeat_str("─", inner) + "┐" + RESET + " ";
            r1 += std::string(col) + "│" + (sel ? BOLD : "") + utf8_center(title, static_cast<size_t>(inner)) + RESET + col + "│" + RESET + " ";
            const char* scol = hb ? ERR : (sel ? BRIGHT : DIM);
            r2 += std::string(col) + "│" + scol + utf8_center(sub, static_cast<size_t>(inner)) + RESET + col + "│" + RESET + " ";
            r3 += std::string(col) + "└" + repeat_str("─", inner) + "┘" + RESET + " ";
        }
        out << "\x1b[" << start_r << ";" << x0 << "H" << r0
            << "\x1b[" << (start_r + 1) << ";" << x0 << "H" << r1
            << "\x1b[" << (start_r + 2) << ";" << x0 << "H" << r2
            << "\x1b[" << (start_r + 3) << ";" << x0 << "H" << r3;
        return start_r + 5;
    }

    void render() {
        winsize ws{};
        int cols = 90, rows = 28;
        if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col >= 40 && ws.ws_row >= 14) {
            cols = ws.ws_col;
            rows = ws.ws_row;
        }
        int side_w = (cols >= 68) ? 20 : 15;
        int right_x = side_w + 4;
        int right_w = std::max(24, cols - right_x - 2);

        std::ostringstream out;
        out << CLEAR << DIM << "\x1b[1;1H┌" << repeat_str("─", cols - 2) << "┐";
        for (int r = 2; r < rows; ++r) {
            out << "\x1b[" << r << ";1H│\x1b[" << r << ";" << cols << "H│";
        }
        out << "\x1b[" << rows << ";1H└" << repeat_str("─", cols - 2) << "┘";

        std::string lbadge = (cfg_.lang == "en") ? "EN" : "ES";
        out << "\x1b[2;3H" << BOLD << ACCENT << "󰒓 DOTFILES SETTINGS" << RESET << DIM << "  //  Arch + Hyprland (C++)  [" << lbadge << "]" << RESET;
        if (dirty_hypr_ || dirty_mon_ || dirty_isl_) {
            std::string tag = t("● SIN GUARDAR [s]", "● UNSAVED [s]");
            int tx = std::max(3, cols - static_cast<int>(utf8_cols(tag)) - 2);
            out << "\x1b[2;" << tx << "H" << BOLD << WARN << tag << RESET;
        }

        out << DIM << "\x1b[3;1H├" << repeat_str("─", side_w) << "┬" << repeat_str("─", cols - side_w - 3) << "┤";
        for (int r = 4; r < rows - 2; ++r) {
            out << "\x1b[" << r << ";" << (side_w + 2) << "H│";
        }
        out << "\x1b[" << (rows - 2) << ";1H├" << repeat_str("─", side_w) << "┴" << repeat_str("─", cols - side_w - 3) << "┤" << RESET;

        auto cats = categories();
        for (size_t i = 0; i < cats.size(); ++i) {
            int r = 5 + static_cast<int>(i) * 2;
            if (r >= rows - 3) break;
            bool sel = (static_cast<int>(i) == active_cat_);
            std::string lbl = utf8_trunc(cats[i].first + " " + cats[i].second, static_cast<size_t>(side_w - 3));
            if (sel && focus_pane_ == 0) {
                out << "\x1b[" << r << ";3H" << BOLD << REV << ACCENT << " " << utf8_pad_right(lbl, static_cast<size_t>(side_w - 4)) << " " << RESET;
            } else if (sel) {
                out << "\x1b[" << r << ";3H" << BOLD << ACCENT << "▸ " << lbl << RESET;
            } else {
                out << "\x1b[" << r << ";3H" << DIM << "  " << lbl << RESET;
            }
        }

        out << "\x1b[4;" << right_x << "H" << BOLD << ACCENT << cats[static_cast<size_t>(active_cat_)].first << "  " << cats[static_cast<size_t>(active_cat_)].second << RESET;

        int list_start_r = 6;
        if (active_cat_ == 0 && rows >= 22) {
            list_start_r = render_monitor_map(out, 6, right_x, right_w);
        }

        auto items = get_items(active_cat_);
        if (!items.empty()) active_item_ = std::clamp(active_item_, 0, static_cast<int>(items.size()) - 1);
        int max_vis = std::max(3, (rows - 4) - list_start_r);
        int scroll = (active_item_ >= max_vis) ? (active_item_ - max_vis + 1) : 0;

        int lbl_w = std::min(29, std::max(18, right_w - 28));
        for (int i = scroll; i < std::min(static_cast<int>(items.size()), scroll + max_vis); ++i) {
            int r = list_start_r + (i - scroll);
            bool sel = (i == active_item_ && focus_pane_ == 1);
            out << "\x1b[" << r << ";" << right_x << "H"
                << (sel ? (std::string(BOLD) + ACCENT + "▸ " + BRIGHT) : (std::string("  ") + RESET))
                << utf8_pad_right(items[static_cast<size_t>(i)].label, static_cast<size_t>(lbl_w))
                << RESET << " " << format_value(items[static_cast<size_t>(i)], sel);
        }

        if (!items.empty()) {
            out << "\x1b[" << (rows - 3) << ";" << right_x << "H" << TEAL << "▪ " << DIM
                << utf8_trunc(items[static_cast<size_t>(active_item_)].desc, static_cast<size_t>(std::max(4, right_w - 3))) << RESET;
        }

        out << "\x1b[" << (rows - 1) << ";3H" << ACCENT << "■ " << RESET << utf8_trunc(status_, static_cast<size_t>(std::max(4, cols - 6)));
        std::string hints = t("↑↓/jk mover · ←→/hl ajustar · Tab panel · Enter · s guardar · q salir",
                              "↑↓/jk move · ←→/hl adjust · Tab pane · Enter · s save · q quit");
        int hcols = static_cast<int>(utf8_cols(hints));
        int scols = static_cast<int>(utf8_cols(status_));
        if (cols > hcols + 12 && scols < cols - hcols - 10) {
            out << "\x1b[" << (rows - 1) << ";" << (cols - hcols - 2) << "H" << DIM << hints << RESET;
        }
        std::cout << out.str() << std::flush;
    }

    std::string read_key() {
        char ch = 0;
        ssize_t n = ::read(STDIN_FILENO, &ch, 1);
        if (n <= 0) return "";
        if (ch == '\x1b') {
            pollfd pfd{STDIN_FILENO, POLLIN, 0};
            if (::poll(&pfd, 1, 25) <= 0) return "ESC";
            char seq[2] = {0, 0};
            if (::read(STDIN_FILENO, seq, 2) >= 2 && seq[0] == '[') {
                if (seq[1] == 'A') return "UP";
                if (seq[1] == 'B') return "DOWN";
                if (seq[1] == 'C') return "RIGHT";
                if (seq[1] == 'D') return "LEFT";
            }
            return "";
        }
        return std::string(1, ch);
    }

    int run() {
        std::signal(SIGWINCH, on_signal);
        std::signal(SIGINT, on_signal);
        std::signal(SIGTERM, on_signal);

        enable_raw();
        while (g_running) {
            g_resized = 0;
            render();
            std::string key = read_key();
            if (g_resized || key.empty()) continue;

            auto cats = categories();
            auto items = get_items(active_cat_);
            int ncats = static_cast<int>(cats.size());
            int nitems = static_cast<int>(items.size());

            if (key == "q" || key == "Q" || key == "ESC" || key == "\x03") break;
            else if (key == "\t") focus_pane_ = 1 - focus_pane_;
            else if (key == "s" || key == "S") save_all_dirty();
            else if (key == "UP" || key == "k") {
                if (focus_pane_ == 0) { active_cat_ = (active_cat_ - 1 + ncats) % ncats; active_item_ = 0; }
                else if (nitems > 0) active_item_ = (active_item_ - 1 + nitems) % nitems;
            } else if (key == "DOWN" || key == "j") {
                if (focus_pane_ == 0) { active_cat_ = (active_cat_ + 1) % ncats; active_item_ = 0; }
                else if (nitems > 0) active_item_ = (active_item_ + 1) % nitems;
            } else if (key == "LEFT" || key == "h" || key == "-") {
                if (focus_pane_ == 1 && nitems > 0) {
                    const auto& it = items[static_cast<size_t>(active_item_)];
                    if (it.kind == "action") focus_pane_ = 0;
                    else adjust_item(it, -1);
                }
            } else if (key == "RIGHT" || key == "l" || key == "+" || key == "=") {
                if (focus_pane_ == 0) focus_pane_ = 1;
                else if (nitems > 0) {
                    const auto& it = items[static_cast<size_t>(active_item_)];
                    if (it.kind != "action") adjust_item(it, +1);
                }
            } else if (key == "\r" || key == "\n" || key == " ") {
                if (focus_pane_ == 0) focus_pane_ = 1;
                else if (nitems > 0) {
                    const auto& it = items[static_cast<size_t>(active_item_)];
                    if (it.kind == "action") run_action(it.act);
                    else adjust_item(it, +1);
                }
            } else if (key.size() == 1 && key[0] >= '1' && key[0] <= '8') {
                int idx = key[0] - '1';
                if (idx < ncats) { active_cat_ = idx; active_item_ = 0; focus_pane_ = 1; }
            }
        }
        disable_raw();
        return 0;
    }
};

} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--check") {
            auto cfg = load_hypr_settings();
            auto mons = load_monitors();
            std::cout << "dotfiles-settings OK | lang=" << cfg.lang
                      << " | monitors=" << mons.size()
                      << " | rounding=" << cfg.rounding
                      << " | gaps=" << cfg.gaps_in << "/" << cfg.gaps_out << "\n";
            return 0;
        }
    }
    return SettingsApp().run();
}
