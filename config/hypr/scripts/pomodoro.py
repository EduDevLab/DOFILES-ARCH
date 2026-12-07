#!/usr/bin/env python3
"""
Lightweight Pomodoro Timer for Waybar + Hyprland + Fuzzel
State stored atomically in ~/.cache/pomodoro_state.json (zero external dependencies).

Commands:
  status                 Print Waybar JSON and handle phase transitions
  toggle                 Start / pause / resume current timer
  reset                  Reset current phase timer to idle
  skip                   Skip to next phase (work <-> break)
  stop                   Stop timer and return to idle
  reset-sessions         Reset completed pomodoro session counter
  preset <w> <s> <l>     Set work/short-break/long-break durations (minutes) and start
  menu                   Open interactive Fuzzel control menu
"""

import fcntl
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

CACHE_DIR = Path(os.environ.get("XDG_CACHE_HOME", os.path.expanduser("~/.cache")))
STATE_FILE = CACHE_DIR / "pomodoro_state.json"
LOCK_FILE = CACHE_DIR / "pomodoro_state.lock"
HYPR_COLORS = Path(os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config"))) / "hypr" / "colors.lua"
WAYBAR_SIGNAL = 8  # Must match "signal": 8 in waybar/config.jsonc

DEFAULT_STATE = {
    "status": "idle",       # "idle" | "running" | "paused"
    "phase": "work",        # "work" | "short_break" | "long_break"
    "work_min": 25,
    "short_break_min": 5,
    "long_break_min": 15,
    "long_break_every": 4,
    "sessions": 0,
    "end_time": 0.0,
    "remaining": 25 * 60,
}


def phase_duration(state: dict, phase: str | None = None) -> int:
    ph = phase or state["phase"]
    if ph == "short_break":
        return int(state["short_break_min"]) * 60
    if ph == "long_break":
        return int(state["long_break_min"]) * 60
    return int(state["work_min"]) * 60


def phase_label(phase: str) -> str:
    if phase == "short_break":
        return "Descanso corto"
    if phase == "long_break":
        return "Descanso largo"
    return "Enfoque"


def load_state() -> dict:
    state = dict(DEFAULT_STATE)
    if STATE_FILE.is_file():
        try:
            data = json.loads(STATE_FILE.read_text())
            if isinstance(data, dict):
                state.update(data)
        except Exception:
            pass
    return state


def save_state(state: dict) -> None:
    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    tmp = STATE_FILE.with_suffix(".tmp")
    tmp.write_text(json.dumps(state, indent=2))
    os.replace(tmp, STATE_FILE)


def refresh_waybar() -> None:
    if shutil.which("pkill"):
        subprocess.run(
            ["pkill", f"-RTMIN+{WAYBAR_SIGNAL}", "-x", "waybar"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )


def get_theme_primary_hex() -> str:
    if HYPR_COLORS.is_file():
        try:
            text = HYPR_COLORS.read_text()
            m = re.search(r'primary\s*=\s*"([0-9A-Fa-f]{6})"', text)
            if m:
                return m.group(1)
        except Exception:
            pass
    return "19FF76"


def notify(title: str, body: str, urgency: str = "normal", play_sound: bool = False) -> None:
    if shutil.which("notify-send"):
        subprocess.Popen(
            ["notify-send", "-u", urgency, "-a", "Pomodoro", title, body],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )

    if shutil.which("hyprctl") and os.environ.get("HYPRLAND_INSTANCE_SIGNATURE"):
        color = get_theme_primary_hex()
        subprocess.Popen(
            ["hyprctl", "notify", "2", "3500", f"rgb({color})", f"{title}: {body}"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )

    if play_sound:
        sound = "/usr/share/sounds/freedesktop/stereo/complete.oga"
        if os.path.isfile(sound):
            player = shutil.which("pw-play") or shutil.which("paplay")
            if player:
                subprocess.Popen(
                    [player, sound],
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )


def advance_if_finished(state: dict, now: float) -> bool:
    """Check if a running timer finished; transition phase and notify."""
    if state["status"] != "running":
        return False
    remaining = state["end_time"] - now
    if remaining > 0:
        return False

    if state["phase"] == "work":
        state["sessions"] = int(state.get("sessions", 0)) + 1
        every = max(1, int(state.get("long_break_every", 4)))
        if state["sessions"] % every == 0:
            next_phase = "long_break"
            mins = state["long_break_min"]
            msg = f"Sesión #{state['sessions']} completada. Descanso largo de {mins} min."
        else:
            next_phase = "short_break"
            mins = state["short_break_min"]
            msg = f"Sesión #{state['sessions']} completada. Descanso corto de {mins} min."

        state["phase"] = next_phase
        dur = phase_duration(state, next_phase)
        state["remaining"] = dur
        state["end_time"] = now + dur
        state["status"] = "running"
        notify("Pomodoro completado", msg, urgency="normal", play_sound=True)
    else:
        # Break finished -> ready for next work session (paused so user starts when ready)
        state["phase"] = "work"
        dur = phase_duration(state, "work")
        state["remaining"] = dur
        state["end_time"] = 0.0
        state["status"] = "paused"
        notify(
            "Descanso terminado",
            f"Listo para otro Pomodoro de {state['work_min']} min. Haz clic o pulsa SUPER+ALT+P.",
            urgency="normal",
            play_sound=True,
        )
    return True


def format_mmss(seconds: float) -> str:
    secs = max(0, int(round(seconds)))
    m, s = divmod(secs, 60)
    return f"{m:02d}:{s:02d}"


def cmd_status() -> None:
    now = time.time()
    state = load_state()
    if advance_if_finished(state, now):
        save_state(state)

    status = state["status"]
    phase = state["phase"]
    sessions = int(state.get("sessions", 0))
    preset_str = f"{state['work_min']}/{state['short_break_min']}/{state['long_break_min']}m"

    if status == "running":
        rem = max(0.0, state["end_time"] - now)
        time_str = format_mmss(rem)
        if phase == "work":
            text = f"󰔟 {time_str}"
            css_class = "work"
        else:
            text = f"󰅶 {time_str}"
            css_class = "break"
        state_desc = f"{phase_label(phase)} (activo)"
    elif status == "paused":
        rem = float(state.get("remaining", phase_duration(state)))
        time_str = format_mmss(rem)
        text = f"󰏤 {time_str}"
        css_class = "paused"
        state_desc = f"{phase_label(phase)} (en pausa)"
    else:
        text = "󰔟"
        css_class = "idle"
        state_desc = "Inactivo"

    tooltip_lines = [
        f"Pomodoro · {state_desc}",
        f"Preset: {preset_str}  |  Sesiones: {sessions}",
        "",
        "Clic izq: Iniciar / Pausar",
        "Clic der: Menú Fuzzel",
        "Clic medio: Reiniciar",
    ]

    payload = {
        "text": text,
        "tooltip": "\n".join(tooltip_lines),
        "class": css_class,
        "alt": css_class,
    }
    print(json.dumps(payload, ensure_ascii=False))


def cmd_toggle() -> None:
    now = time.time()
    state = load_state()
    advance_if_finished(state, now)

    if state["status"] == "running":
        state["remaining"] = max(1, int(round(state["end_time"] - now)))
        state["end_time"] = 0.0
        state["status"] = "paused"
        save_state(state)
        notify("Pomodoro en pausa", f"{phase_label(state['phase'])}: {format_mmss(state['remaining'])}", urgency="low")
    elif state["status"] == "paused":
        rem = float(state.get("remaining", phase_duration(state)))
        if rem <= 0:
            rem = phase_duration(state)
        state["end_time"] = now + rem
        state["status"] = "running"
        save_state(state)
        notify("Pomodoro reanudado", f"{phase_label(state['phase'])}: {format_mmss(rem)}", urgency="low")
    else:
        state["phase"] = "work"
        dur = phase_duration(state, "work")
        state["remaining"] = dur
        state["end_time"] = now + dur
        state["status"] = "running"
        save_state(state)
        notify("Pomodoro iniciado", f"Enfoque: {state['work_min']} min", urgency="low")

    refresh_waybar()


def cmd_reset() -> None:
    state = load_state()
    state["phase"] = "work"
    state["remaining"] = phase_duration(state, "work")
    state["end_time"] = 0.0
    state["status"] = "idle"
    save_state(state)
    notify("Pomodoro reiniciado", f"Listo ({state['work_min']} min)", urgency="low")
    refresh_waybar()


def cmd_stop() -> None:
    state = load_state()
    state["status"] = "idle"
    state["phase"] = "work"
    state["remaining"] = phase_duration(state, "work")
    state["end_time"] = 0.0
    save_state(state)
    refresh_waybar()


def cmd_skip() -> None:
    now = time.time()
    state = load_state()
    if state["phase"] == "work":
        next_phase = "short_break"
    else:
        next_phase = "work"
    dur = phase_duration(state, next_phase)
    state["phase"] = next_phase
    state["remaining"] = dur
    state["end_time"] = now + dur
    state["status"] = "running"
    save_state(state)
    notify("Fase cambiada", f"{phase_label(next_phase)}: {format_mmss(dur)}", urgency="low")
    refresh_waybar()


def cmd_reset_sessions() -> None:
    state = load_state()
    state["sessions"] = 0
    save_state(state)
    notify("Pomodoro", "Contador de sesiones reiniciado a 0", urgency="low")
    refresh_waybar()


def cmd_preset(work_m: int, short_m: int, long_m: int, auto_start: bool = True) -> None:
    now = time.time()
    state = load_state()
    state["work_min"] = max(1, work_m)
    state["short_break_min"] = max(1, short_m)
    state["long_break_min"] = max(1, long_m)
    state["phase"] = "work"
    dur = state["work_min"] * 60
    state["remaining"] = dur
    if auto_start:
        state["status"] = "running"
        state["end_time"] = now + dur
    else:
        state["status"] = "idle"
        state["end_time"] = 0.0
    save_state(state)
    notify("Preset Pomodoro", f"Modo {work_m}/{short_m}/{long_m} min iniciado", urgency="low")
    refresh_waybar()


def run_locked(fn, *args) -> None:
    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    with open(LOCK_FILE, "w") as lock_fh:
        fcntl.flock(lock_fh, fcntl.LOCK_EX)
        fn(*args)


def cmd_menu() -> None:
    if not shutil.which("fuzzel"):
        run_locked(cmd_toggle)
        return

    state = load_state()
    sessions = int(state.get("sessions", 0))
    if state["status"] == "running":
        toggle_item = "󰏤 Pausar temporizador"
    elif state["status"] == "paused":
        toggle_item = "󰐊 Reanudar temporizador"
    else:
        toggle_item = f"󰐊 Iniciar Pomodoro ({state['work_min']} min)"

    options = [
        toggle_item,
        "󰒭 Saltar fase (Enfoque ⇄ Descanso)",
        "󰜉 Reiniciar temporizador",
        "󰔟 Modo Clásico (25 / 5 / 15 min)",
        "󰔟 Modo Deep Work (50 / 10 / 20 min)",
        "󰔟 Modo Sprint (15 / 3 / 10 min)",
        f"󰑐 Reiniciar sesiones ({sessions} completadas)",
        "󰅖 Detener (Inactivo)",
    ]

    proc = subprocess.run(
        [
            "fuzzel",
            "--dmenu",
            "--prompt=󰔟 Pomodoro: ",
            f"--lines={len(options)}",
            "--width=42",
        ],
        input="\n".join(options),
        text=True,
        capture_output=True,
    )
    choice = proc.stdout.strip()
    if not choice:
        return

    if choice.startswith("󰏤") or choice.startswith("󰐊"):
        run_locked(cmd_toggle)
    elif "Saltar fase" in choice:
        run_locked(cmd_skip)
    elif "Reiniciar temporizador" in choice:
        run_locked(cmd_reset)
    elif "Clásico" in choice:
        run_locked(cmd_preset, 25, 5, 15)
    elif "Deep Work" in choice:
        run_locked(cmd_preset, 50, 10, 20)
    elif "Sprint" in choice:
        run_locked(cmd_preset, 15, 3, 10)
    elif "Reiniciar sesiones" in choice:
        run_locked(cmd_reset_sessions)
    elif "Detener" in choice:
        run_locked(cmd_stop)


def main() -> int:
    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    cmd = sys.argv[1] if len(sys.argv) > 1 else "status"

    if cmd == "menu":
        cmd_menu()
        return 0

    if cmd == "status":
        run_locked(cmd_status)
    elif cmd == "toggle":
        run_locked(cmd_toggle)
    elif cmd == "reset":
        run_locked(cmd_reset)
    elif cmd == "stop":
        run_locked(cmd_stop)
    elif cmd == "skip":
        run_locked(cmd_skip)
    elif cmd == "reset-sessions":
        run_locked(cmd_reset_sessions)
    elif cmd == "preset" and len(sys.argv) >= 5:
        run_locked(cmd_preset, int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]))
    else:
        print(f"Unknown command: {cmd}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
