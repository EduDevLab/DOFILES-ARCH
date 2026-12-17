// ==============================================================================
// main.cpp - CLI entry point & GTK main loop (namespace island::run_gui)
// ==============================================================================

#include "island_app.hpp"

namespace island {

int run_gui(int argc, char** argv, bool start_expanded, const std::string& tab_override, bool start_fullscreen) {
    ::setenv("GDK_BACKEND", "wayland", 1);
    gtk_init(&argc, &argv);

    hypr::write_file_atomic(pid_file_path(), std::to_string(::getpid()));

    IslandApp app(start_expanded, tab_override, start_fullscreen);

    g_unix_signal_add(SIGUSR1, +[](gpointer d) -> gboolean {
        static_cast<IslandApp*>(d)->handle_toggle_signal();
        return G_SOURCE_CONTINUE;
    }, &app);
    g_unix_signal_add(SIGUSR2, +[](gpointer d) -> gboolean {
        static_cast<IslandApp*>(d)->handle_reload_signal();
        return G_SOURCE_CONTINUE;
    }, &app);
    g_unix_signal_add(SIGTERM, +[](gpointer d) -> gboolean {
        static_cast<IslandApp*>(d)->quit();
        return G_SOURCE_REMOVE;
    }, &app);
    g_unix_signal_add(SIGINT, +[](gpointer d) -> gboolean {
        static_cast<IslandApp*>(d)->quit();
        return G_SOURCE_REMOVE;
    }, &app);

    gtk_main();
    return 0;
}

} // namespace island

using namespace island;

int main(int argc, char** argv) {
    curl_global_init(CURL_GLOBAL_DEFAULT);

    bool flag_check = false;
    bool flag_stop = false;
    bool flag_reload = false;
    bool flag_autostart = false;
    bool flag_start_collapsed = false;
    bool flag_toggle = false;
    bool flag_fullscreen = false;
    std::string tab_override;
    std::string monitor_cmd;

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (arg == "--check") flag_check = true;
        else if (arg == "--stop") flag_stop = true;
        else if (arg == "--reload") flag_reload = true;
        else if (arg == "--autostart") flag_autostart = true;
        else if (arg == "--start-collapsed") flag_start_collapsed = true;
        else if (arg == "--toggle") flag_toggle = true;
        else if (arg == "--fullscreen" || arg == "-f") flag_fullscreen = true;
        else if (arg == "--next-monitor") monitor_cmd = "next";
        else if (arg == "--prev-monitor") monitor_cmd = "prev";
        else if (arg == "--monitor" && i + 1 < argc) monitor_cmd = argv[++i];
        else if (arg == "--tab" && i + 1 < argc) tab_override = argv[++i];
    }

    if (flag_check) {
        IslandConfig cfg = load_island_config();
        Palette pal = load_palette();
        std::cout << "island (C++20 native) OK | layer_shell="
                  << (gtk_layer_is_supported() ? "wayland" : "ready")
                  << " | primary=" << pal.primary
                  << " | monitor=" << cfg.monitor
                  << " | hover=" << (cfg.hover_open ? "true" : "false")
                  << " | show_ms=" << cfg.show_delay_ms
                  << " | hide_ms=" << cfg.hide_delay_ms
                  << " | auto_hide_app=" << (cfg.auto_hide_on_app ? "true" : "false")
                  << " | style=" << cfg.collapsed_style
                  << " | width=" << cfg.width << "\n";
        curl_global_cleanup();
        return 0;
    }

    auto running_pid = get_running_pid();

    if (flag_stop) {
        if (running_pid) ::kill(*running_pid, SIGTERM);
        curl_global_cleanup();
        return 0;
    }

    if (flag_reload) {
        if (running_pid) ::kill(*running_pid, SIGUSR2);
        curl_global_cleanup();
        return 0;
    }

    if (flag_autostart) {
        IslandConfig cfg = load_island_config();
        if (!cfg.autostart || running_pid) {
            curl_global_cleanup();
            return 0;
        }
        int rc = run_gui(argc, argv, false, "");
        curl_global_cleanup();
        return rc;
    }

    if (flag_start_collapsed) {
        if (running_pid) {
            curl_global_cleanup();
            return 0;
        }
        int rc = run_gui(argc, argv, false, "");
        curl_global_cleanup();
        return rc;
    }

    if (!monitor_cmd.empty()) {
        if (running_pid) {
            hypr::write_file_atomic(cmd_file_path(), "monitor:" + monitor_cmd);
            ::kill(*running_pid, SIGUSR1);
            curl_global_cleanup();
            return 0;
        }
        if (monitor_cmd != "next" && monitor_cmd != "prev") {
            IslandConfig cfg = load_island_config();
            cfg.monitor = monitor_cmd;
            save_island_config(cfg);
        }
        int rc = run_gui(argc, argv, false, "");
        curl_global_cleanup();
        return rc;
    }

    if (flag_fullscreen) {
        if (running_pid) {
            hypr::write_file_atomic(cmd_file_path(), "fullscreen");
            ::kill(*running_pid, SIGUSR1);
            curl_global_cleanup();
            return 0;
        }
        int rc = run_gui(argc, argv, false, "spotify", true);
        curl_global_cleanup();
        return rc;
    }

    if (flag_toggle || argc == 1) {
        if (running_pid) {
            std::error_code ec;
            if (!tab_override.empty()) {
                hypr::write_file_atomic(cmd_file_path(), tab_override);
            } else {
                fs::remove(cmd_file_path(), ec);
            }
            ::kill(*running_pid, SIGUSR1);
            curl_global_cleanup();
            return 0;
        }
        int rc = run_gui(argc, argv, true, tab_override);
        curl_global_cleanup();
        return rc;
    }

    int rc = run_gui(argc, argv, true, tab_override);
    curl_global_cleanup();
    return rc;
}
