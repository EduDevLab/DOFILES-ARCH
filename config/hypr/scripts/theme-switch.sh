#!/usr/bin/env bash
# ==============================================================================
# DYNAMIC WALLPAPER & SYSTEM THEME SWITCHER (Arch Linux + Hyprland)
# Supports: Static (.png, .jpg, .jpeg, .webp) & Animated (.gif, .mp4, .webm, .mkv)
# Targets: System (Hyprland, Fuzzel, GTK 3/4), Kitty, Waybar, Yazi, Neovim, Btop, Cava
# ==============================================================================

set -euo pipefail

WALLPAPER_DIR="${WALLPAPER_DIR:-$HOME/Pictures/Wallpapers}"
CACHE_FILE="$HOME/.cache/current_wallpaper"
COLOR_CACHE_FILE="$HOME/.cache/current_theme_color"
SCRIPTS_DIR="$HOME/.config/hypr/scripts"
PALETTE_GEN="$SCRIPTS_DIR/palette_gen"
DEFAULT_WALLPAPER="$WALLPAPER_DIR/mi_wallpaper.png"

mkdir -p "$WALLPAPER_DIR" "$HOME/.cache"

ensure_native_bins() {
    if [ ! -x "$PALETTE_GEN" ] && [ -f "$SCRIPTS_DIR/Makefile" ]; then
        make -C "$SCRIPTS_DIR" -j"$(nproc)" >/dev/null 2>&1 || true
    fi
}

usage() {
    cat <<EOF
Usage: $(basename "$0") [OPTIONS] [WALLPAPER_PATH]

Supported Formats:
  Static:   .png, .jpg, .jpeg, .webp
  Animated: .gif, .mp4, .webm, .mkv

Options:
  --init          Restore last wallpaper and theme on session startup
  --random        Pick a random wallpaper from $WALLPAPER_DIR
  --select        Open interactive fuzzel menu to choose a wallpaper (default if no args)
  --auto          Regenerate dynamic theme automatically from the current wallpaper
  --slate         Apply the signature Matte Grey-Blue Slate palette
  --picker        Pick a color from screen with hyprpicker and apply theme
  --palette       Choose a color with GUI color wheel (zenity) and apply theme
  --color <HEX>   Apply a specific hex color to the dynamic theme
  --menu          Open interactive menu to choose between Automatic or Color Picker
  -h, --help      Show this help message
EOF
}

find_wallpapers() {
    find "$WALLPAPER_DIR" -maxdepth 2 -type f \( \
        -iname "*.png" -o -iname "*.jpg" -o -iname "*.jpeg" -o -iname "*.webp" \
        -o -iname "*.gif" -o -iname "*.apng" -o -iname "*.avif" -o -iname "*.jxl" \
        -o -iname "*.svg" -o -iname "*.bmp" -o -iname "*.mp4" -o -iname "*.webm" \
        -o -iname "*.mkv" -o -iname "*.mov" -o -iname "*.avi" -o -iname "*.m4v" \
        -o -iname "*.flv" -o -iname "*.wmv" -o -iname "*.ts" -o -iname "*.mp3" \
        -o -iname "*.flac" -o -iname "*.wav" -o -iname "*.ogg" -o -iname "*.opus" \
        -o -iname "*.m4a" -o -iname "*.aac" \
    \) | sort
}

select_wallpaper_menu() {
    mapfile -t files < <(find_wallpapers)
    if [ "${#files[@]}" -eq 0 ]; then
        notify-send "Dynamic Theme" "No wallpapers found in $WALLPAPER_DIR" 2>/dev/null || true
        exit 1
    fi

    local choices=""
    for f in "${files[@]}"; do
        choices+="${f#"$WALLPAPER_DIR"/}"$'\n'
    done

    local selected
    selected=$(printf "%s" "$choices" | fuzzel --dmenu --prompt="󰸉 Wallpaper: " --lines=10 --width=45) || exit 0
    if [ -z "$selected" ]; then
        exit 0
    fi
    echo "$WALLPAPER_DIR/$selected"
}

pick_random_wallpaper() {
    find_wallpapers | shuf -n 1
}

stop_video_daemons() {
    pkill -x mpvpaper >/dev/null 2>&1 || true
    pkill -x wal-video >/dev/null 2>&1 || true
    pkill -f "ffmpeg -nostdin -loglevel quiet -stream_loop -1" >/dev/null 2>&1 || true
}

start_video_wallpaper() {
    local wp="$1"

    # Build native wal-video C++20 layer-shell daemon on the fly if not yet compiled
    if [ ! -x "$SCRIPTS_DIR/wal-video" ] && [ -f "$SCRIPTS_DIR/Makefile" ]; then
        make -C "$SCRIPTS_DIR" wal-video >/dev/null 2>&1 || true
    fi

    if [ -x "$SCRIPTS_DIR/wal-video" ]; then
        nohup "$SCRIPTS_DIR/wal-video" "$wp" >/dev/null 2>&1 &
        disown
        return 0
    fi

    if command -v mpvpaper >/dev/null 2>&1; then
        mpvpaper -f -o "no-audio loop hwdec=auto panscan=1.0" '*' "$wp" >/dev/null 2>&1 || true
        return 0
    fi

    return 1
}

apply_wallpaper() {
    local wp="$1"
    local ext="${wp##*.}"
    ext="${ext,,}"

    case "$ext" in
        mp4|webm|mkv|avi|mov|flv|wmv|m4v|ts|ogv|3gp|webp|apng|avif|jxl|mp3|flac|wav|ogg|opus|m4a|aac|wma)
            # Video, animated/static WebP/AVIF/APNG/JXL, or Audio visualizer -> native wal-video daemon
            pkill -x swaybg >/dev/null 2>&1 || true
            pkill -x swww-daemon >/dev/null 2>&1 || true
            stop_video_daemons
            if ! start_video_wallpaper "$wp"; then
                if [ -f "/tmp/hypr_dynamic_wal_frame.png" ] && command -v swaybg >/dev/null 2>&1; then
                    nohup swaybg -i "/tmp/hypr_dynamic_wal_frame.png" -m fill >/dev/null 2>&1 &
                    disown
                fi
            fi
            ;;
        gif)
            # Animated GIF -> prefer swww if installed, otherwise native wal-video, then swaybg
            pkill -x swaybg >/dev/null 2>&1 || true
            stop_video_daemons
            if command -v swww >/dev/null 2>&1; then
                if ! pgrep -x "swww-daemon" >/dev/null 2>&1; then
                    swww-daemon --format xrgb >/dev/null 2>&1 &
                    sleep 0.3
                fi
                swww img "$wp" \
                    --transition-type grow \
                    --transition-pos 0.85,0.85 \
                    --transition-step 90 \
                    --transition-fps 60 >/dev/null 2>&1 || true
            elif ! start_video_wallpaper "$wp"; then
                if command -v swaybg >/dev/null 2>&1; then
                    nohup swaybg -i "$wp" -m fill >/dev/null 2>&1 &
                    disown
                fi
            fi
            ;;
        *)
            # Static image (.png, .jpg, .jpeg, .bmp, .svg) -> kill video daemons to save RAM
            stop_video_daemons
            if command -v swww >/dev/null 2>&1; then
                pkill -x swaybg >/dev/null 2>&1 || true
                if ! pgrep -x "swww-daemon" >/dev/null 2>&1; then
                    swww-daemon --format xrgb >/dev/null 2>&1 &
                    sleep 0.3
                fi
                swww img "$wp" \
                    --transition-type grow \
                    --transition-pos 0.85,0.85 \
                    --transition-step 90 \
                    --transition-fps 60 >/dev/null 2>&1 || true
            elif command -v swaybg >/dev/null 2>&1; then
                pkill -x swaybg >/dev/null 2>&1 || true
                nohup swaybg -i "$wp" -m fill >/dev/null 2>&1 &
                disown
            else
                start_video_wallpaper "$wp" || true
            fi
            ;;
    esac
}

reload_apps() {
    # 1. Hyprland borders & shadows
    if command -v hyprctl >/dev/null 2>&1 && [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ]; then
        hyprctl reload >/dev/null 2>&1 || true
    fi

    # 2. Kitty terminals (SIGUSR1 reloads config & colors live without closing windows)
    if pgrep -x kitty >/dev/null 2>&1; then
        pkill -USR1 -x kitty >/dev/null 2>&1 || true
    fi

    # 3. Waybar (SIGUSR2 reloads style.css live)
    if pgrep -x waybar >/dev/null 2>&1; then
        pkill -USR2 -x waybar >/dev/null 2>&1 || true
    fi

    # 4. Neovim (SIGUSR1 triggers Signal autocmd in lua/config/autocmds.lua)
    if pgrep -x nvim >/dev/null 2>&1; then
        pkill -USR1 -x nvim >/dev/null 2>&1 || true
    fi

    # 5. Cava audio visualizer (SIGUSR1 reloads colors live)
    if pgrep -x cava >/dev/null 2>&1; then
        pkill -USR1 -x cava >/dev/null 2>&1 || true
    fi

    # 6. Mako notifications
    if command -v makoctl >/dev/null 2>&1 && pgrep -x mako >/dev/null 2>&1; then
        makoctl reload >/dev/null 2>&1 || true
    fi

    # 7. Interactive Island (SIGUSR2 reloads palette & config live)
    if [ -x "$SCRIPTS_DIR/island" ]; then
        "$SCRIPTS_DIR/island" --reload >/dev/null 2>&1 || true
    fi
}

apply_auto_theme() {
    local current_wp
    if [ -f "$CACHE_FILE" ] && [ -f "$(cat "$CACHE_FILE")" ]; then
        current_wp="$(cat "$CACHE_FILE")"
    else
        current_wp="$DEFAULT_WALLPAPER"
    fi
    rm -f "$COLOR_CACHE_FILE"
    ensure_native_bins
    "$PALETTE_GEN" "$current_wp"
    reload_apps
    if command -v notify-send >/dev/null 2>&1; then
        local icon_path="$current_wp"
        if [ -f "/tmp/hypr_dynamic_wal_frame.png" ]; then
            icon_path="/tmp/hypr_dynamic_wal_frame.png"
        fi
        notify-send -u low -i "$icon_path" "Tema Dinámico" "Tema generado automáticamente desde el wallpaper" 2>/dev/null || true
    fi
}

apply_picker_theme() {
    if ! command -v hyprpicker >/dev/null 2>&1; then
        if command -v notify-send >/dev/null 2>&1; then
            notify-send -u critical "Color Picker" "hyprpicker no está instalado" 2>/dev/null || true
        fi
        return 1
    fi

    if command -v notify-send >/dev/null 2>&1; then
        notify-send -u low -t 2000 -i color-picker "Color Picker" "Haz clic en el color deseado en la pantalla..." 2>/dev/null || true
    fi

    local picked
    picked=$(hyprpicker -a -f hex) || return 0
    if [ -z "$picked" ]; then
        return 0
    fi

    echo "$picked" > "$COLOR_CACHE_FILE"
    ensure_native_bins
    "$PALETTE_GEN" --color "$picked"
    reload_apps
    if command -v notify-send >/dev/null 2>&1; then
        notify-send -u low -i color-picker "Tema Dinámico" "Tema aplicado con color seleccionado: $picked" 2>/dev/null || true
    fi
}

apply_zenity_palette_theme() {
    local picked=""
    if command -v zenity >/dev/null 2>&1; then
        picked=$(zenity --color-selection --show-palette --title="Seleccionar Color del Tema" 2>/dev/null) || return 0
    elif command -v yad >/dev/null 2>&1; then
        picked=$(yad --color --title="Seleccionar Color del Tema" 2>/dev/null) || return 0
    fi

    if [ -z "$picked" ]; then
        return 0
    fi

    if [[ "$picked" =~ rgb\(([0-9]+),([0-9]+),([0-9]+)\) ]]; then
        picked=$(printf "#%02X%02X%02X" "${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" "${BASH_REMATCH[3]}")
    fi

    echo "$picked" > "$COLOR_CACHE_FILE"
    ensure_native_bins
    "$PALETTE_GEN" --color "$picked"
    reload_apps
    if command -v notify-send >/dev/null 2>&1; then
        notify-send -u low -i color-picker "Tema Dinámico" "Tema aplicado con color: $picked" 2>/dev/null || true
    fi
}

select_theme_mode_menu() {
    local choices="󰏘 1. Tema Gris-Azul (Graphite Fjord Slate)\n󰸉 2. Tema Automático (Desde Wallpaper)\n󰈊 3. Color Picker (Gotero - Clic en pantalla)\n󰸌 4. Paleta de Colores (Rueda interactiva)"
    local selected
    selected=$(printf "%b" "$choices" | fuzzel --dmenu --prompt="󰏘 Modo de Tema: " --lines=5 --width=46) || exit 0
    case "$selected" in
        *"Gris-Azul"*|*"Slate"*)
            echo "slate" > "$COLOR_CACHE_FILE"
            ensure_native_bins
            "$PALETTE_GEN" --slate
            reload_apps
            if command -v notify-send >/dev/null 2>&1; then
                notify-send -u low "Tema Aplicado" "Paleta Graphite Fjord (Gris-Azul) activada" 2>/dev/null || true
            fi
            ;;
        *"Automático"*)
            apply_auto_theme
            ;;
        *"Color Picker"*)
            apply_picker_theme
            ;;
        *"Paleta"*)
            apply_zenity_palette_theme
            ;;
    esac
}

main() {
    local target_wp=""
    local mode="interactive"

    if [ $# -gt 0 ]; then
        case "$1" in
            --init)
                mode="init"
                if [ -f "$CACHE_FILE" ] && [ -f "$(cat "$CACHE_FILE")" ]; then
                    target_wp="$(cat "$CACHE_FILE")"
                else
                    target_wp="$DEFAULT_WALLPAPER"
                fi
                if [ -n "${WAYLAND_DISPLAY:-}" ] || [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ]; then
                    apply_wallpaper "$target_wp"
                fi
                ensure_native_bins
                if [ -f "$COLOR_CACHE_FILE" ] && [ -s "$COLOR_CACHE_FILE" ]; then
                    "$PALETTE_GEN" --color "$(cat "$COLOR_CACHE_FILE")"
                else
                    "$PALETTE_GEN" "$target_wp"
                fi
                if [ -n "${WAYLAND_DISPLAY:-}" ] || [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ]; then
                    reload_apps
                fi
                exit 0
                ;;
            --auto)
                apply_auto_theme
                exit 0
                ;;
            --slate)
                echo "slate" > "$COLOR_CACHE_FILE"
                ensure_native_bins
                "$PALETTE_GEN" --slate
                reload_apps
                if command -v notify-send >/dev/null 2>&1; then
                    notify-send -u low "Tema Aplicado" "Paleta Graphite Fjord (Gris-Azul) activada" 2>/dev/null || true
                fi
                exit 0
                ;;
            --picker)
                apply_picker_theme
                exit 0
                ;;
            --palette)
                apply_zenity_palette_theme
                exit 0
                ;;
            --menu|--theme-menu)
                select_theme_mode_menu
                exit 0
                ;;
            --color)
                if [ -n "${2:-}" ]; then
                    echo "$2" > "$COLOR_CACHE_FILE"
                    ensure_native_bins
                    "$PALETTE_GEN" --color "$2"
                    reload_apps
                    exit 0
                else
                    echo "Error: --color requires a hex color argument" >&2
                    exit 1
                fi
                ;;
            --random)
                mode="random"
                target_wp="$(pick_random_wallpaper)"
                ;;
            --select)
                mode="interactive"
                target_wp="$(select_wallpaper_menu)"
                ;;
            -h|--help)
                usage
                exit 0
                ;;
            *)
                mode="direct"
                target_wp="$(realpath -m "$1")"
                ;;
        esac
    else
        target_wp="$(select_wallpaper_menu)"
    fi

    if [ -z "$target_wp" ] || [ ! -f "$target_wp" ]; then
        echo "Error: Wallpaper not found: ${target_wp:-<empty>}" >&2
        exit 1
    fi

    # Save current wallpaper state
    echo "$target_wp" > "$CACHE_FILE"
    rm -f "$COLOR_CACHE_FILE"

    # Generate all dynamic theme files (extracts a frame automatically if GIF/video)
    ensure_native_bins
    "$PALETTE_GEN" "$target_wp"

    # Set wallpaper on screen (if inside a Wayland session)
    if [ -n "${WAYLAND_DISPLAY:-}" ] || [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ]; then
        apply_wallpaper "$target_wp"
        reload_apps
        if [ "$mode" != "init" ] && command -v notify-send >/dev/null 2>&1; then
            local icon_path="$target_wp"
            if [ -f "/tmp/hypr_dynamic_wal_frame.png" ]; then
                icon_path="/tmp/hypr_dynamic_wal_frame.png"
            fi
            notify-send -u low -i "$icon_path" "Dynamic Theme Applied" "Wallpaper: $(basename "$target_wp")" 2>/dev/null || true
        fi
    fi
}

main "$@"
