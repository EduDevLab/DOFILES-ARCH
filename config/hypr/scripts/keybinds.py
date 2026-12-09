#!/usr/bin/env python3
"""
Interactive Hyprland Keybinds Cheatsheet (Fuzzel)
Dynamically parses ~/.config/hypr/hyprland.lua so it always stays in sync
with your actual bindings.

Usage:
  keybinds.py          Open searchable Fuzzel keybind overlay
  keybinds.py --list   Print formatted keybinds to stdout (for CLI / debugging)
"""

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

CONFIG_HOME = Path(os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config")))
HYPR_LUA = CONFIG_HOME / "hypr" / "hyprland.lua"
REPO_LUA = Path(__file__).resolve().parent.parent / "hyprland.lua"

# Friendly Spanish descriptions for known actions/commands
COMMAND_LABELS = [
    (r'^terminal$', "Abrir terminal Kitty (mosaico)"),
    (r'kitty --class kitty-floating', "Abrir terminal Kitty flotante"),
    (r'btop-floating', "Abrir monitor del sistema (Btop)"),
    (r'^fileManager$', "Abrir gestor de archivos (Yazi)"),
    (r'^browser$', "Abrir navegador (Chromium)"),
    (r'^editor$', "Abrir editor (Neovim)"),
    (r'^musicPlayer$', "Abrir reproductor de música (Spotify)"),
    (r'pwvucontrol', "Control de volumen (Audio)"),
    (r'switch-kb\.sh', "Cambiar idioma del teclado (US ⇄ LATAM)"),
    (r'pomodoro\.py menu', "Menú Pomodoro (presets, pausar, saltar)"),
    (r'pomodoro\.py toggle', "Iniciar / Pausar Pomodoro"),
    (r'keybinds\.py', "Ver todos los atajos de teclado"),
    (r'dotfiles-settings\.py', "Panel de Settings de Dotfiles (Terminal TUI)"),
    (r'hypr-displays\.py', "Gestor de Monitores, Acomodo y Bordes/TV"),
    (r'island\.py --toggle --tab localsend', "Isla Interactiva: Capa LocalSend (Overlay)"),
    (r'island\.py --toggle --tab pomodoro', "Isla Interactiva: Temporizador Pomodoro"),
    (r'island\.py --toggle', "Isla Interactiva: Spotify, Letras y Pomodoro"),
    (r'^menu$', "Abrir lanzador de aplicaciones (Fuzzel)"),
    (r'clipmenu\.sh', "Historial del portapapeles"),
    (r'theme-switch\.sh --select', "Cambiar wallpaper y tema dinámico"),
    (r'theme-switch\.sh --random', "Wallpaper y tema aleatorio"),
    (r'theme-switch\.sh --menu', "Menú de modo de tema (Auto / Picker)"),
    (r'theme-switch\.sh --picker', "Color picker en pantalla (gotero)"),
    (r'wpctl set-volume .*5%\+', "Subir volumen (+5%)"),
    (r'wpctl set-volume .*5%-', "Bajar volumen (-5%)"),
    (r'wpctl set-mute @DEFAULT_AUDIO_SINK@', "Silenciar / activar audio"),
    (r'wpctl set-mute @DEFAULT_AUDIO_SOURCE@', "Silenciar / activar micrófono"),
    (r'brightnessctl set 5%\+', "Subir brillo (+5%)"),
    (r'brightnessctl set 5%-', "Bajar brillo (-5%)"),
    (r'playerctl play-pause', "Reproducir / Pausar multimedia"),
    (r'playerctl next', "Siguiente pista"),
    (r'playerctl previous', "Pista anterior"),
    (r'grim.*wl-copy', "Captura de región al portapapeles"),
    (r'grim.*Screenshots', "Captura de región (guardar PNG)"),
    (r'suspend-sddm\.sh --lock-only', "Bloquear pantalla (SDDM)"),
    (r'suspend-sddm\.sh', "Bloquear y suspender sistema"),
    (r'hyprctl reload', "Recargar configuración de Hyprland"),
]

DISPATCHER_LABELS = [
    (r'window\.close\(\)', "Cerrar ventana activa"),
    (r'fullscreen\(\{\s*mode\s*=\s*"fullscreen"', "Pantalla completa"),
    (r'fullscreen\(\{\s*mode\s*=\s*"maximized"', "Maximizar ventana"),
    (r'window\.float\(\)', "Alternar ventana flotante"),
    (r'window\.pin\(\)', "Fijar ventana en todos los escritorios"),
    (r'window\.resize\(\{\s*x\s*=\s*0,\s*y\s*=\s*-', "Reducir alto de ventana"),
    (r'window\.resize\(\{\s*x\s*=\s*0,\s*y\s*=\s*[1-9]', "Aumentar alto de ventana"),
    (r'window\.resize\(\{\s*x\s*=\s*-', "Reducir ancho de ventana"),
    (r'window\.resize\(\{\s*x\s*=\s*[1-9]', "Aumentar ancho de ventana"),
    (r'window\.cycle_next\(\{\s*next\s*=\s*false', "Ventana anterior (Alt+Shift+Tab)"),
    (r'window\.cycle_next\(\)', "Siguiente ventana (Alt+Tab)"),
    (r'group\.toggle\(\)', "Alternar grupo de ventanas"),
    (r'group\.lock\(\)', "Bloquear grupo de ventanas"),
    (r'group\.next\(\)', "Siguiente ventana del grupo"),
    (r'window\.drag\(\)', "Mover ventana con ratón"),
    (r'window\.resize\(\)', "Redimensionar ventana con ratón"),
    (r'focus\(\{\s*direction\s*=\s*"left"', "Mover foco a la izquierda"),
    (r'focus\(\{\s*direction\s*=\s*"right"', "Mover foco a la derecha"),
    (r'focus\(\{\s*direction\s*=\s*"up"', "Mover foco arriba"),
    (r'focus\(\{\s*direction\s*=\s*"down"', "Mover foco abajo"),
    (r'window\.move\(\{\s*direction\s*=\s*"left"', "Mover ventana a la izquierda"),
    (r'window\.move\(\{\s*direction\s*=\s*"right"', "Mover ventana a la derecha"),
    (r'window\.move\(\{\s*direction\s*=\s*"up"', "Mover ventana arriba"),
    (r'window\.move\(\{\s*direction\s*=\s*"down"', "Mover ventana abajo"),
    (r'focus\(\{\s*workspace\s*=\s*"\+1"', "Siguiente workspace"),
    (r'focus\(\{\s*workspace\s*=\s*"-1"', "Workspace anterior"),
    (r'toggle_special\("spotify"\)', "Espacio especial de Spotify (mostrar / ocultar)"),
    (r'toggle_special\(', "Mostrar / ocultar workspace especial"),
    (r'window\.move\(\{\s*workspace\s*=\s*"special:', "Enviar ventana al workspace especial"),
    (r'hl\.dsp\.exit\(\)', "Cerrar sesión de Hyprland"),
]


def clean_key(raw: str, main_mod: str) -> str:
    expr = raw.strip()
    expr = re.sub(r'mainMod\s*\.\.\s*"', f'"{main_mod}', expr)
    expr = expr.strip('"').strip("'")
    expr = re.sub(r'\s*\+\s*', ' + ', expr)
    replacements = {
        "mouse:272": "Clic Izq",
        "mouse:273": "Clic Der",
        "mouse_down": "Rueda Abajo",
        "mouse_up": "Rueda Arriba",
        "XF86AudioRaiseVolume": "Vol+",
        "XF86AudioLowerVolume": "Vol-",
        "XF86AudioMute": "Mute",
        "XF86AudioMicMute": "Mic Mute",
        "XF86MonBrightnessUp": "Brillo+",
        "XF86MonBrightnessDown": "Brillo-",
        "XF86AudioPlay": "Play",
        "XF86AudioPause": "Pause",
        "XF86AudioNext": "Next",
        "XF86AudioPrev": "Prev",
    }
    for k, v in replacements.items():
        expr = expr.replace(k, v)
    return expr


def describe_action(action: str) -> str:
    for pattern, label in DISPATCHER_LABELS:
        if re.search(pattern, action):
            return label

    exec_match = re.search(r'exec_cmd\((.+)\)', action)
    if exec_match:
        inner = exec_match.group(1).strip()
        for pattern, label in COMMAND_LABELS:
            if re.search(pattern, inner):
                return label
        cleaned = inner.strip('"').strip("'").strip("[]")
        return cleaned

    return action.strip()


def shorten_section(raw_section: str) -> str:
    s = raw_section.strip(" -")
    s = re.sub(r'\s*\([^)]*\)', '', s).strip()
    if len(s) > 22:
        s = s.split(",")[0].strip()
    return s


def parse_hyprland_lua(path: Path) -> list[tuple[str, str, str]]:
    text = path.read_text(encoding="utf-8")
    main_mod = "SUPER"
    m_mod = re.search(r'local\s+mainMod\s*=\s*"([^"]+)"', text)
    if m_mod:
        main_mod = m_mod.group(1)

    entries: list[tuple[str, str, str]] = []
    section = "General"
    in_workspace_loop = False

    for line in text.splitlines():
        stripped = line.strip()

        # Section headers like: -- --- Aplicaciones Principales ---
        sec_m = re.match(r'^--\s*---\s*(.+?)\s*---$', stripped)
        if sec_m:
            section = shorten_section(sec_m.group(1))
            continue

        # Detect workspace loop so we summarize 1..0 cleanly instead of 30 repetitive lines
        if re.match(r'^for\s+i\s*=\s*1,\s*10\s+do$', stripped):
            in_workspace_loop = True
            entries.append((section, f"{main_mod} + 1..0", "Cambiar al workspace 1–10"))
            entries.append((section, f"{main_mod} + SHIFT/ALT + 1..0", "Mover ventana al workspace 1–10"))
            continue
        if in_workspace_loop:
            if stripped == "end":
                in_workspace_loop = False
            continue

        # Parse hl.bind(<key>, <action>[, opts])
        bind_m = re.match(r'^hl\.bind\(\s*(.+?)\s*,\s*(hl\.dsp\..+)\)\s*$', stripped)
        if not bind_m:
            continue

        raw_key = bind_m.group(1)
        raw_rest = bind_m.group(2)
        # Strip trailing optional bind flags like ", repeating", ", locked", ", mouse"
        raw_action = re.sub(r',\s*(repeating|locked|locked_repeating|mouse)\s*$', '', raw_rest)

        key_str = clean_key(raw_key, main_mod)
        desc = describe_action(raw_action)
        entries.append((section, key_str, desc))

    return entries


def format_lines(entries: list[tuple[str, str, str]]) -> list[str]:
    if not entries:
        return ["No se encontraron atajos en hyprland.lua"]

    key_w = max(len(k) for _, k, _ in entries)
    key_w = min(max(key_w, 18), 28)

    lines = []
    for section, key, desc in entries:
        lines.append(f"{key:<{key_w}}  │  {desc}  [{section}]")
    return lines


def main() -> int:
    lua_path = HYPR_LUA if HYPR_LUA.is_file() else REPO_LUA
    if not lua_path.is_file():
        print(f"Error: hyprland.lua not found at {lua_path}", file=sys.stderr)
        return 1

    entries = parse_hyprland_lua(lua_path)
    lines = format_lines(entries)

    if "--list" in sys.argv:
        print("\n".join(lines))
        return 0

    if not shutil.which("fuzzel"):
        print("\n".join(lines))
        return 0

    subprocess.run(
        [
            "fuzzel",
            "--dmenu",
            "--prompt=󰌌 Atajos: ",
            "--width=78",
            "--lines=18",
        ],
        input="\n".join(lines),
        text=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
