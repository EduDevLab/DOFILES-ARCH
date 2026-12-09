#!/usr/bin/env python3
"""
Lightweight Hyprland Monitor & Overscan Manager (Python + Fuzzel)
Runs ONLY when invoked (zero background processes, zero external Python deps).

Features:
  - Reads connected monitors & modes from `hyprctl monitors all -j`
  - Resolution & refresh rate, scale, rotation/transform, mirror, enable/disable
  - Relative arrangement (left, right, above, below, manual XxY, mirror)
  - Per-monitor edge/overscan border adjustment (top/right/bottom/left reserved area)
    ideal for HDMI TVs or displays where the picture overflows physical edges
  - Persists to ~/.config/hypr/monitors.lua and applies live via `hyprctl reload`

Usage:
  hypr-displays.py              Open interactive Fuzzel monitor menu
  hypr-displays.py --dump       Print detected monitors and saved borders
  hypr-displays.py --reset-auto Reset monitors.lua to automatic preferred/auto
"""

import json
import math
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

CONFIG_HOME = Path(os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config")))
MONITORS_LUA = CONFIG_HOME / "hypr" / "monitors.lua"

TRANSFORM_LABELS = [
    "0 - Normal (0°)",
    "1 - 90°",
    "2 - 180°",
    "3 - 270°",
    "4 - Volteado (Flip)",
    "5 - Flip + 90°",
    "6 - Flip + 180°",
    "7 - Flip + 270°",
]


def parse_mode_dims(mode_str: str) -> tuple[int, int, float]:
    m = re.match(r"(\d+)x(\d+)(?:@([0-9.]+))?", mode_str)
    if not m:
        return 1920, 1080, 60.0
    return int(m.group(1)), int(m.group(2)), float(m.group(3) or 60.0)


def logical_size(mon: dict) -> tuple[int, int]:
    mode = mon.get("selected_mode", "preferred")
    if mode != "preferred":
        w, h, _ = parse_mode_dims(mode)
    else:
        w, h = int(mon.get("width", 1920)), int(mon.get("height", 1080))
    scale = float(mon.get("scale", 1.0)) or 1.0
    rw = max(1, round(w / scale))
    rh = max(1, round(h / scale))
    if int(mon.get("transform", 0)) % 2 == 1:
        rw, rh = rh, rw
    return rw, rh


def load_saved_borders() -> dict[str, dict[str, int]]:
    saved: dict[str, dict[str, int]] = {}
    if not MONITORS_LUA.is_file():
        return saved
    cur_output = None
    for line in MONITORS_LUA.read_text(encoding="utf-8").splitlines():
        m_out = re.search(r'output\s*=\s*"([^"]+)"', line)
        if m_out:
            cur_output = m_out.group(1)
        elif cur_output and "reserved" in line:
            b = {"top": 0, "right": 0, "bottom": 0, "left": 0}
            for side in ("top", "right", "bottom", "left"):
                ms = re.search(rf"{side}\s*=\s*(\d+)", line)
                if ms:
                    b[side] = int(ms.group(1))
            saved[cur_output] = b
    return saved


def load_monitors() -> list[dict]:
    res = subprocess.run(
        ["hyprctl", "monitors", "all", "-j"],
        capture_output=True,
        text=True,
    )
    if res.returncode != 0 or not res.stdout.strip():
        return []
    raw_list = json.loads(res.stdout)
    saved_borders = load_saved_borders()

    monitors = []
    for item in raw_list:
        name = item.get("name", "")
        modes = list(dict.fromkeys(item.get("availableModes", [])))
        w = int(item.get("width", 1920))
        h = int(item.get("height", 1080))
        hz = float(item.get("refreshRate", 60.0))

        # Match closest available mode to active resolution + refresh
        best_mode = "preferred"
        best_diff = 1e9
        for m_str in modes:
            mw, mh, mhz = parse_mode_dims(m_str)
            if mw == w and mh == h:
                diff = abs(mhz - hz)
                if diff < best_diff:
                    best_diff = diff
                    best_mode = m_str

        b = saved_borders.get(name, {"top": 0, "right": 0, "bottom": 0, "left": 0})
        monitors.append({
            "name": name,
            "description": item.get("description", ""),
            "width": w,
            "height": h,
            "refresh": hz,
            "x": int(item.get("x", 0)),
            "y": int(item.get("y", 0)),
            "scale": round(float(item.get("scale", 1.0)), 2),
            "transform": int(item.get("transform", 0)),
            "disabled": bool(item.get("disabled", False)),
            "mirror_of": item.get("mirrorOf", "none") or "none",
            "modes": modes,
            "selected_mode": best_mode,
            "borders": dict(b),
        })
    return monitors


def normalize_positions(monitors: list[dict]) -> None:
    enabled = [m for m in monitors if not m["disabled"]]
    if not enabled:
        return
    min_x = min(m["x"] for m in enabled)
    min_y = min(m["y"] for m in enabled)
    for m in enabled:
        m["x"] -= min_x
        m["y"] -= min_y


def save_and_apply(monitors: list[dict], reset_auto: bool = False) -> bool:
    MONITORS_LUA.parent.mkdir(parents=True, exist_ok=True)
    lines = [
        "-- ==============================================================================",
        "-- HYPRLAND MONITOR CONFIGURATION (Auto-generated by hypr-displays.py)",
        "-- ==============================================================================",
        "",
    ]

    if not reset_auto:
        normalize_positions(monitors)
        for m in monitors:
            if m["disabled"]:
                lines.extend([
                    "hl.monitor({",
                    f'    output   = "{m["name"]}",',
                    "    disabled = true,",
                    "})",
                    "",
                ])
                continue

            b = m["borders"]
            lines.extend([
                "hl.monitor({",
                f'    output    = "{m["name"]}",',
                f'    mode      = "{m["selected_mode"]}",',
                f'    position  = "{m["x"]}x{m["y"]}",',
                f'    scale     = {m["scale"]:.2f},',
            ])
            if m["transform"] != 0:
                lines.append(f'    transform = {m["transform"]},')
            if m["mirror_of"] and m["mirror_of"] not in ("none", m["name"]):
                lines.append(f'    mirror    = "{m["mirror_of"]}",')
            if any(b[k] > 0 for k in ("top", "right", "bottom", "left")):
                lines.append(
                    f'    reserved  = {{ top = {b["top"]}, right = {b["right"]}, '
                    f'bottom = {b["bottom"]}, left = {b["left"]} }},'
                )
            lines.extend(["})", ""])

    lines.extend([
        "-- Fallback automático para cualquier monitor nuevo conectado",
        "hl.monitor({",
        '    output   = "",',
        '    mode     = "preferred",',
        '    position = "auto",',
        "    scale    = 1,",
        "})",
        "",
    ])
    MONITORS_LUA.write_text("\n".join(lines), encoding="utf-8")

    rc = subprocess.run(
        ["hyprctl", "reload"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    ).returncode
    return rc == 0


def notify(title: str, body: str) -> None:
    if shutil.which("notify-send"):
        subprocess.Popen(
            ["notify-send", "-u", "low", "-a", "Monitores", title, body],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )


def fuzzel_pick(prompt: str, options: list[str], width: int = 58, lines: int | None = None) -> str:
    n_lines = min(len(options), 14) if lines is None else lines
    proc = subprocess.run(
        [
            "fuzzel",
            "--dmenu",
            f"--prompt={prompt}",
            f"--width={width}",
            f"--lines={n_lines}",
        ],
        input="\n".join(options),
        text=True,
        capture_output=True,
    )
    return proc.stdout.strip()


def fuzzel_input(prompt: str, width: int = 44) -> str:
    proc = subprocess.run(
        [
            "fuzzel",
            "--dmenu",
            f"--prompt={prompt}",
            f"--width={width}",
            "--lines=0",
        ],
        input="",
        text=True,
        capture_output=True,
    )
    return proc.stdout.strip()


def format_monitor_line(m: dict) -> str:
    b = m["borders"]
    b_str = ""
    if any(b[k] > 0 for k in ("top", "right", "bottom", "left")):
        b_str = f" · Bordes {b['top']}/{b['right']}/{b['bottom']}/{b['left']}"
    if m["disabled"]:
        return f"󰶐  {m['name']:<10}  DESHABILITADO"
    lw, lh = logical_size(m)
    mir = f" · Espejo de {m['mirror_of']}" if m["mirror_of"] != "none" else ""
    return f"󰍹  {m['name']:<10}  {lw}x{lh}@{m['refresh']:.0f}Hz · ({m['x']},{m['y']}) · {m['scale']:.2f}x{mir}{b_str}"


def menu_borders(monitors: list[dict], idx: int) -> None:
    m = monitors[idx]
    while True:
        b = m["borders"]
        opts = [
            f"󰆟  Bordes actuales: Arriba={b['top']}  Der={b['right']}  Abajo={b['bottom']}  Izq={b['left']} px",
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
        ]
        choice = fuzzel_pick(f"󰆟 Bordes {m['name']}: ", opts, width=60)
        if not choice or "Volver" in choice:
            return

        changed = False
        if "Sin bordes" in choice:
            m["borders"] = {"top": 0, "right": 0, "bottom": 0, "left": 0}
            changed = True
        elif "Uniforme: " in choice:
            m_px = re.search(r"(\d+)\s*px", choice)
            if m_px:
                val = int(m_px.group(1))
                m["borders"] = {"top": val, "right": val, "bottom": val, "left": val}
                changed = True
        elif "Uniforme personalizado" in choice:
            raw = fuzzel_input(f"Px uniforme para {m['name']} (ej. 28): ")
            if raw.isdigit():
                val = max(0, min(300, int(raw)))
                m["borders"] = {"top": val, "right": val, "bottom": val, "left": val}
                changed = True
        elif "Arriba (Top)" in choice:
            raw = fuzzel_input(f"Borde Arriba px (actual {b['top']}): ")
            if raw.isdigit():
                m["borders"]["top"] = max(0, min(300, int(raw)))
                changed = True
        elif "Abajo (Bottom)" in choice:
            raw = fuzzel_input(f"Borde Abajo px (actual {b['bottom']}): ")
            if raw.isdigit():
                m["borders"]["bottom"] = max(0, min(300, int(raw)))
                changed = True
        elif "Izquierda (Left)" in choice:
            raw = fuzzel_input(f"Borde Izquierda px (actual {b['left']}): ")
            if raw.isdigit():
                m["borders"]["left"] = max(0, min(300, int(raw)))
                changed = True
        elif "Derecha (Right)" in choice:
            raw = fuzzel_input(f"Borde Derecha px (actual {b['right']}): ")
            if raw.isdigit():
                m["borders"]["right"] = max(0, min(300, int(raw)))
                changed = True
        elif "Escribir los 4 bordes" in choice:
            raw = fuzzel_input("4 valores (Arriba Der Abajo Izq, ej. 20 35 20 35): ")
            parts = re.findall(r"\d+", raw)
            if len(parts) == 4:
                t, r, bo, l = [max(0, min(300, int(x))) for x in parts]
                m["borders"] = {"top": t, "right": r, "bottom": bo, "left": l}
                changed = True

        if changed:
            save_and_apply(monitors)
            nb = m["borders"]
            notify(
                f"Bordes {m['name']}",
                f"Arriba:{nb['top']} Der:{nb['right']} Abajo:{nb['bottom']} Izq:{nb['left']} px",
            )


def menu_position(monitors: list[dict], idx: int) -> None:
    m = monitors[idx]
    others = [o for i, o in enumerate(monitors) if i != idx and not o["disabled"]]
    opts = []
    for o in others:
        opts.append(f"󰁔  A la derecha de {o['name']}")
        opts.append(f"󰁍  A la izquierda de {o['name']}")
        opts.append(f"󰁝  Arriba de {o['name']}")
        opts.append(f"󰁅  Abajo de {o['name']}")
        opts.append(f"󰹑  Espejar (Mirror) de {o['name']}")
    if m["mirror_of"] != "none":
        opts.append("󰍺  Quitar espejo (Modo extendido)")
    opts.append("󰏫  Posición manual (escribir XxY)")
    opts.append("󰁍  Volver")

    choice = fuzzel_pick(f"󰆾 Acomodo {m['name']}: ", opts, width=54)
    if not choice or "Volver" in choice:
        return

    mw, mh = logical_size(m)
    changed = False

    if "Quitar espejo" in choice:
        m["mirror_of"] = "none"
        changed = True
    elif "Posición manual" in choice:
        raw = fuzzel_input(f"Posición XxY (actual {m['x']}x{m['y']}): ")
        pm = re.match(r"(-?\d+)\s*[x, ]\s*(-?\d+)", raw)
        if pm:
            m["x"], m["y"] = int(pm.group(1)), int(pm.group(2))
            m["mirror_of"] = "none"
            changed = True
    else:
        for o in others:
            if not choice.endswith(o["name"]):
                continue
            ow, oh = logical_size(o)
            if "A la derecha de" in choice:
                m["x"], m["y"], m["mirror_of"] = o["x"] + ow, o["y"], "none"
                changed = True
            elif "A la izquierda de" in choice:
                m["x"], m["y"], m["mirror_of"] = o["x"] - mw, o["y"], "none"
                changed = True
            elif "Arriba de" in choice:
                m["x"], m["y"], m["mirror_of"] = o["x"], o["y"] - mh, "none"
                changed = True
            elif "Abajo de" in choice:
                m["x"], m["y"], m["mirror_of"] = o["x"], o["y"] + oh, "none"
                changed = True
            elif "Espejar" in choice:
                m["mirror_of"] = o["name"]
                changed = True
            break

    if changed:
        save_and_apply(monitors)
        notify(f"Acomodo {m['name']}", f"Posición ({m['x']},{m['y']}) · Espejo: {m['mirror_of']}")


def menu_single_monitor(monitors: list[dict], idx: int) -> None:
    while True:
        m = monitors[idx]
        b = m["borders"]
        status_lbl = "Deshabilitar monitor" if not m["disabled"] else "Habilitar monitor"
        opts = [
            f"󰍺  Resolución y Hz        [{m['selected_mode']}]",
            f"󰆾  Acomodo / Posición     [({m['x']},{m['y']}) · {m['mirror_of']}]",
            f"󰆟  Ajuste de Bordes/TV    [{b['top']}/{b['right']}/{b['bottom']}/{b['left']} px]",
            f"󰹑  Escala                 [{m['scale']:.2f}x]",
            f"󰑵  Rotación               [{TRANSFORM_LABELS[m['transform']]}]",
            f"󰶐  {status_lbl}",
            "󰁍  Volver a monitores",
        ]
        choice = fuzzel_pick(f"󰍹 {m['name']}: ", opts, width=62)
        if not choice or "Volver" in choice:
            return

        if "Resolución" in choice:
            mode_opts = ["preferred"] + m["modes"]
            picked = fuzzel_pick(f"󰍺 Modo {m['name']}: ", mode_opts, width=42)
            if picked:
                m["selected_mode"] = picked
                save_and_apply(monitors)
                notify(f"Resolución {m['name']}", picked)
        elif "Acomodo" in choice:
            menu_position(monitors, idx)
        elif "Bordes/TV" in choice:
            menu_borders(monitors, idx)
        elif "Escala" in choice:
            scales = ["0.75", "1.00", "1.25", "1.50", "1.75", "2.00"]
            picked = fuzzel_pick(f"󰹑 Escala {m['name']}: ", scales, width=30)
            if picked:
                m["scale"] = float(picked)
                save_and_apply(monitors)
                notify(f"Escala {m['name']}", f"{m['scale']:.2f}x")
        elif "Rotación" in choice:
            picked = fuzzel_pick(f"󰑵 Rotación {m['name']}: ", TRANSFORM_LABELS, width=34)
            if picked and picked[0].isdigit():
                m["transform"] = int(picked[0])
                save_and_apply(monitors)
                notify(f"Rotación {m['name']}", picked)
        elif "monitor" in choice:
            m["disabled"] = not m["disabled"]
            save_and_apply(monitors)
            notify(m["name"], "Deshabilitado" if m["disabled"] else "Habilitado")


def run_fuzzel_menu() -> int:
    if not shutil.which("fuzzel"):
        print("Error: fuzzel no está instalado.", file=sys.stderr)
        return 1

    while True:
        monitors = load_monitors()
        if not monitors:
            notify("Monitores", "No se detectaron monitores en Hyprland")
            return 1

        opts = [format_monitor_line(m) for m in monitors]
        opts.append("󰜉  Restablecer todos a modo automático (preferred / auto)")

        choice = fuzzel_pick("󰍹 Monitores: ", opts, width=72)
        if not choice:
            return 0

        if "Restablecer todos" in choice:
            save_and_apply(monitors, reset_auto=True)
            notify("Monitores", "Restablecidos a modo automático")
            continue

        for idx, m in enumerate(monitors):
            if f" {m['name']} " in f" {choice} ":
                menu_single_monitor(monitors, idx)
                break


def main() -> int:
    if "--dump" in sys.argv:
        mons = load_monitors()
        for m in mons:
            print(format_monitor_line(m))
        return 0

    if "--reset-auto" in sys.argv:
        save_and_apply([], reset_auto=True)
        print("Monitors reset to preferred/auto.")
        return 0

    return run_fuzzel_menu()


if __name__ == "__main__":
    sys.exit(main())
