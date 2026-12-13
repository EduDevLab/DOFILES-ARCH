#!/usr/bin/python3
# pyright: reportMissingImports=false, reportMissingModuleSource=false
# pyright: reportAttributeAccessIssue=false, reportOptionalMemberAccess=false
# pyright: reportInvalidTypeForm=false
# pylint: disable=import-error,no-name-in-module,import-outside-toplevel,broad-exception-caught
# pylint: disable=too-many-lines,too-many-instance-attributes,too-many-locals,too-many-statements
# pylint: disable=too-many-branches,too-many-arguments,too-many-positional-arguments,line-too-long
# pylint: disable=missing-function-docstring,missing-class-docstring,attribute-defined-outside-init
# pylint: disable=consider-using-with,too-many-return-statements
"""
island.py - Ultra-Responsive Minimalist Dynamic Island for Hyprland (Wayland Layer-Shell)

Architecture:
  - 100% non-blocking GTK main loop: ALL playerctl, LocalSend, lyrics, album art, and
    Hyprland IPC event listening run in lightweight background threads (never freezes).
  - Hover-to-expand + Auto-hide when any app opens (via Hyprland .socket2.sock) or mouse leaves.
  - Configurable live via ~/.config/hypr/island.json (edited from dotfiles-settings.py).
  - Strict sharp minimalist aesthetic (border-radius: 0) with live dynamic wallpaper colors.
  - 3 independent tabs: Spotify (unclipped album art + smooth synced lyrics), Pomodoro, LocalSend.

Usage:
  island.py --toggle                 Toggle expand/collapse (or launch expanded)
  island.py --toggle --tab localsend Toggle directly on a specific tab (spotify|pomodoro|localsend)
  island.py --autostart              Launch collapsed if autostart=true in island.json
  island.py --start-collapsed        Launch directly in collapsed hover-ready state
  island.py --reload                 Live-reload island.json and wallpaper colors (SIGUSR2)
  island.py --stop                   Stop running island cleanly (SIGTERM)
  island.py --check                  Validate dependencies, config, and live state
"""

import colorsys
import hashlib
import http.client
import importlib.util
import json
import math
import os
import re
import shutil
import signal
import socket
import ssl
import subprocess
import sys
import threading
import time
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

CACHE_DIR = Path(os.environ.get("XDG_CACHE_HOME", os.path.expanduser("~/.cache")))
CONFIG_HOME = Path(os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config")))
SCRIPTS_DIR = Path(__file__).resolve().parent

PID_FILE = CACHE_DIR / "hypr_island.pid"
CMD_FILE = CACHE_DIR / "hypr_island.cmd"
ART_CACHE_DIR = CACHE_DIR / "island_art"
LYRICS_CACHE_DIR = CACHE_DIR / "island_lyrics"
POMO_STATE_FILE = CACHE_DIR / "pomodoro_state.json"
PALETTE_JSON = CACHE_DIR / "wal_palette.json"
HYPR_COLORS = CONFIG_HOME / "hypr" / "colors.lua"
ISLAND_CFG_FILE = CONFIG_HOME / "hypr" / "island.json"
SETTINGS_LUA = CONFIG_HOME / "hypr" / "settings.lua"


def _load_localsend_proto():
    try:
        proto_path = SCRIPTS_DIR / "localsend_proto.py"
        if not proto_path.is_file():
            proto_path = CONFIG_HOME / "hypr" / "scripts" / "localsend_proto.py"
        if not proto_path.is_file():
            return None
        spec = importlib.util.spec_from_file_location("localsend_proto", proto_path)
        if not spec or not spec.loader:
            return None
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod
    except Exception:
        return None


LS_PROTO = _load_localsend_proto()


def load_lang() -> str:
    if SETTINGS_LUA.is_file():
        try:
            m = re.search(r'\blang\s*=\s*"(es|en)"', SETTINGS_LUA.read_text(encoding="utf-8"))
            if m:
                return m.group(1)
        except Exception:
            pass
    return "es"

DEFAULT_ISLAND_CFG = {
    "autostart": True,
    "hover_open": True,
    "auto_hide_leave": True,
    "auto_hide_on_app": True,
    "collapsed_style": "bar",  # "bar" (thin sharp accent bar) | "mini" (compact pill)
    "width": 500,
    "lyrics_height": 96,
    "show_lyrics": True,
    "default_tab": "spotify",  # "spotify" | "pomodoro" | "localsend"
    "margin_top": 6,
    "show_delay_ms": 1000,
    "hide_delay_ms": 2000,
}


def load_island_config() -> dict:
    cfg = dict(DEFAULT_ISLAND_CFG)
    if ISLAND_CFG_FILE.is_file():
        try:
            data = json.loads(ISLAND_CFG_FILE.read_text(encoding="utf-8"))
            if isinstance(data, dict):
                cfg.update(data)
        except Exception:
            pass
    cfg["width"] = max(340, min(680, int(cfg.get("width", 500))))
    cfg["lyrics_height"] = max(70, min(280, int(cfg.get("lyrics_height", 96))))
    cfg["margin_top"] = max(0, min(60, int(cfg.get("margin_top", 6))))
    cfg["show_delay_ms"] = max(0, min(5000, int(cfg.get("show_delay_ms", 1000))))
    cfg["hide_delay_ms"] = max(200, min(6000, int(cfg.get("hide_delay_ms", 2000))))
    if cfg.get("collapsed_style") not in ("bar", "mini"):
        cfg["collapsed_style"] = "bar"
    if cfg.get("default_tab") not in ("spotify", "pomodoro", "localsend", "sys"):
        cfg["default_tab"] = "spotify"
    return cfg


def save_island_config(cfg: dict) -> None:
    ISLAND_CFG_FILE.parent.mkdir(parents=True, exist_ok=True)
    ISLAND_CFG_FILE.write_text(json.dumps(cfg, indent=2), encoding="utf-8")


def get_running_pid() -> int | None:
    if not PID_FILE.is_file():
        return None
    try:
        pid = int(PID_FILE.read_text(encoding="utf-8").strip())
        if pid == os.getpid():
            return None
        os.kill(pid, 0)
        cmdline = Path(f"/proc/{pid}/cmdline").read_bytes().decode("utf-8", errors="ignore")
        if "island.py" in cmdline:
            return pid
    except Exception:
        pass
    try:
        PID_FILE.unlink(missing_ok=True)
    except Exception:
        pass
    return None


def load_palette() -> dict[str, str]:
    p = {
        "bg": "#060B08",
        "bg_alt": "#0D1711",
        "bg_highlight": "#14261B",
        "bg_visual": "#13472A",
        "fg": "#E2F4E9",
        "fg_dim": "#839E8E",
        "primary": "#19FF76",
        "secondary": "#139960",
        "teal": "#29F9D1",
        "error": "#FF5555",
    }
    if PALETTE_JSON.is_file():
        try:
            data = json.loads(PALETTE_JSON.read_text(encoding="utf-8"))
            for k in list(p.keys()):
                if k in data and isinstance(data[k], str):
                    p[k] = data[k]
        except Exception:
            pass
    if HYPR_COLORS.is_file():
        try:
            txt = HYPR_COLORS.read_text(encoding="utf-8")
            m = re.search(r'primary\s*=\s*"([0-9A-Fa-f]{6})"', txt)
            if m:
                p["primary"] = "#" + m.group(1)
            ms = re.search(r'secondary\s*=\s*"([0-9A-Fa-f]{6})"', txt)
            if ms:
                p["secondary"] = "#" + ms.group(1)
        except Exception:
            pass
    return p


def hex_to_rgba_css(hex_str: str, alpha: float) -> str:
    h = hex_str.lstrip("#")
    if len(h) < 6:
        return f"rgba(25, 255, 118, {alpha})"
    r, g, b = int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)
    return f"rgba({r}, {g}, {b}, {alpha})"


def hex_to_rgb_floats(hex_str: str) -> tuple[float, float, float]:
    h = hex_str.lstrip("#")
    if len(h) < 6:
        return (0.098, 1.0, 0.463)
    return (int(h[0:2], 16) / 255.0, int(h[2:4], 16) / 255.0, int(h[4:6], 16) / 255.0)


_cpu_sample_state = {"idle": 0, "total": 0, "pct": 0}


def read_sys_telemetry_fast() -> dict[str, Any]:
    """Zero-subprocess telemetry from /proc and /sys (<0.2ms)."""
    cpu_pct = _cpu_sample_state["pct"]
    try:
        first = Path("/proc/stat").read_text(encoding="utf-8").splitlines()[0].split()
        if first[0] == "cpu":
            nums = [int(x) for x in first[1:9]]
            idle = nums[3] + (nums[4] if len(nums) > 4 else 0)
            total = sum(nums)
            d_total = total - _cpu_sample_state["total"]
            d_idle = idle - _cpu_sample_state["idle"]
            if _cpu_sample_state["total"] > 0 and d_total > 0:
                cpu_pct = max(0, min(100, int(round(100.0 * (1.0 - d_idle / d_total)))))
            _cpu_sample_state["idle"] = idle
            _cpu_sample_state["total"] = total
            _cpu_sample_state["pct"] = cpu_pct
    except Exception:
        pass

    mem_used_gb = 0.0
    mem_total_gb = 1.0
    mem_pct = 0
    try:
        m_info: dict[str, int] = {}
        for line in Path("/proc/meminfo").read_text(encoding="utf-8").splitlines()[:8]:
            parts = line.split()
            if len(parts) >= 2:
                m_info[parts[0].rstrip(":")] = int(parts[1])
        total_kb = m_info.get("MemTotal", 0)
        avail_kb = m_info.get("MemAvailable", 0)
        if total_kb > 0:
            used_kb = max(0, total_kb - avail_kb)
            mem_total_gb = total_kb / (1024.0 * 1024.0)
            mem_used_gb = used_kb / (1024.0 * 1024.0)
            mem_pct = max(0, min(100, int(round(100.0 * used_kb / total_kb))))
    except Exception:
        pass

    bat_pct = -1
    bat_charging = False
    try:
        ps_dir = Path("/sys/class/power_supply")
        if ps_dir.is_dir():
            for entry in sorted(ps_dir.iterdir()):
                if entry.name.startswith("BAT") and (entry / "capacity").is_file():
                    bat_pct = int((entry / "capacity").read_text(encoding="utf-8").strip())
                    st_file = entry / "status"
                    if st_file.is_file():
                        st_txt = st_file.read_text(encoding="utf-8").strip().lower()
                        bat_charging = st_txt in ("charging", "full")
                    break
    except Exception:
        pass

    return {
        "cpu_pct": cpu_pct,
        "mem_pct": mem_pct,
        "mem_str": f"{mem_used_gb:.1f}/{mem_total_gb:.0f}G",
        "bat_pct": bat_pct,
        "bat_charging": bat_charging,
    }


def get_audio_brightness_state() -> dict[str, Any]:
    """Read PipeWire volume/mute and backlight % in background worker."""
    vol = 0
    muted = False
    if shutil.which("wpctl"):
        try:
            res = subprocess.run(
                ["wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"],
                capture_output=True, text=True, timeout=0.8, check=False,
            )
            out = res.stdout.strip()
            if "MUTED" in out.upper():
                muted = True
            m = re.search(r"([0-9]+(?:\.[0-9]+)?)", out)
            if m:
                vol = max(0, min(150, int(round(float(m.group(1)) * 100.0))))
        except Exception:
            pass

    bright = -1
    if shutil.which("brightnessctl"):
        try:
            res = subprocess.run(
                ["brightnessctl", "-m"],
                capture_output=True, text=True, timeout=0.8, check=False,
            )
            parts = res.stdout.strip().split(",")
            if len(parts) >= 4 and parts[3].endswith("%"):
                bright = max(1, min(100, int(parts[3].rstrip("%"))))
        except Exception:
            pass
    return {"vol": vol, "muted": muted, "bright": bright}


def get_cliphist_recent(limit: int = 4) -> list[tuple[str, str]]:
    """Fetch recent non-binary clipboard lines from cliphist."""
    if not shutil.which("cliphist"):
        return []
    try:
        res = subprocess.run(
            ["cliphist", "list"],
            capture_output=True, text=True, timeout=0.9, check=False,
        )
        if res.returncode != 0 or not res.stdout:
            return []
        items: list[tuple[str, str]] = []
        for raw in res.stdout.splitlines():
            if "\t" not in raw:
                continue
            cid, preview = raw.split("\t", 1)
            preview = preview.strip()
            if not preview or preview.startswith("[[ binary data"):
                continue
            items.append((cid.strip(), preview[:64]))
            if len(items) >= limit:
                break
        return items
    except Exception:
        return []


def get_lan_ip() -> str:
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.settimeout(0.25)
        s.connect(("8.8.8.8", 80))
        ip = s.getsockname()[0]
        s.close()
        return ip
    except Exception:
        return "127.0.0.1"


def format_mmss(seconds: float) -> str:
    s = max(0, int(seconds))
    m, sec = divmod(s, 60)
    return f"{m:02d}:{sec:02d}"


def playerctl_cmd(args: list[str], player: str | None = None, timeout: float = 0.8) -> tuple[int, str]:
    if not shutil.which("playerctl"):
        return 1, ""
    cmd = ["playerctl"]
    if player:
        cmd.extend(["-p", player])
    cmd.extend(args)
    try:
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, check=False)
        return res.returncode, res.stdout.strip()
    except Exception:
        return 1, ""


def pick_active_player() -> str | None:
    rc, out = playerctl_cmd(["-l"])
    if rc != 0 or not out:
        return None
    players = [line.strip() for line in out.splitlines() if line.strip()]
    if not players:
        return None
    for p in players:
        if "spotify" in p.lower():
            return p
    for p in players:
        _, st = playerctl_cmd(["status"], p)
        if st == "Playing":
            return p
    return players[0]


def get_media_state() -> dict:
    player = pick_active_player()
    empty = {
        "active": False,
        "player": "",
        "player_raw": None,
        "status": "Stopped",
        "title": "Sin reproducción",
        "artist": "Abre Spotify para ver carátula y letras",
        "album": "",
        "art_url": "",
        "position": 0.0,
        "length": 0.0,
        "polled_at": time.monotonic(),
    }
    if not player:
        return empty

    fmt = "{{status}}\t{{title}}\t{{artist}}\t{{album}}\t{{mpris:artUrl}}\t{{mpris:length}}"
    rc, out = playerctl_cmd(["metadata", "--format", fmt], player)
    if rc != 0 or not out:
        return empty

    parts = out.split("\t")
    while len(parts) < 6:
        parts.append("")
    status, title, artist, album, art_url, length_us = parts[:6]

    _, pos_str = playerctl_cmd(["position"], player)
    try:
        pos = float(pos_str)
    except Exception:
        pos = 0.0
    try:
        length = float(length_us) / 1_000_000.0
    except Exception:
        length = 0.0

    return {
        "active": True,
        "player": player.split(".")[0].capitalize(),
        "player_raw": player,
        "status": status or "Stopped",
        "title": title or "Sin título",
        "artist": artist or "Artista desconocido",
        "album": album or "",
        "art_url": art_url or "",
        "position": pos,
        "length": length,
        "polled_at": time.monotonic(),
    }


_pomo_finish_state = {"last_trigger": 0.0}


def read_pomodoro_fast() -> dict:
    """Read pomodoro state directly from JSON (zero subprocess overhead)."""
    default = {
        "status": "idle",
        "phase": "work",
        "sessions": 0,
        "work_min": 25,
        "remaining": 1500.0,
        "end_time": 0.0,
    }
    if not POMO_STATE_FILE.is_file():
        return default
    try:
        raw = json.loads(POMO_STATE_FILE.read_text(encoding="utf-8"))
        default.update(raw)
        # If running timer hit 0, ask pomodoro.py once (debounced) to transition & notify
        now = time.time()
        if default["status"] == "running" and default["end_time"] > 0 and now >= default["end_time"]:
            if now - _pomo_finish_state["last_trigger"] > 2.0:
                _pomo_finish_state["last_trigger"] = now
                run_pomodoro_cmd(["status"])
    except Exception:
        pass
    return default


def run_pomodoro_cmd(args: list[str]) -> None:
    pomo_script = SCRIPTS_DIR / "pomodoro.py"
    if not pomo_script.is_file():
        pomo_script = CONFIG_HOME / "hypr" / "scripts" / "pomodoro.py"
    if pomo_script.is_file():
        subprocess.Popen(
            ["python3", str(pomo_script), *args],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )


def localsend_is_running() -> bool:
    try:
        return subprocess.run(
            ["pgrep", "-f", "localsend_app"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=0.5,
            check=False,
        ).returncode == 0
    except Exception:
        return False


def launch_localsend(files: list[str] | None = None) -> None:
    bin_path = shutil.which("localsend") or shutil.which("localsend_app")
    if not bin_path:
        return
    if not files and localsend_is_running():
        subprocess.Popen(
            ["hyprctl", "dispatch", "focuswindow", "class:org.localsend.localsend_app"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        return
    subprocess.Popen(
        [bin_path] + (files or []),
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        start_new_session=True,
    )


_LRC_CREDIT_RE = re.compile(
    r"^(?:作词|作曲|编曲|制作人|混音|母带|录音|吉他|贝斯|鼓|键盘|和声|词|曲|监制|统筹|出品|OP|SP)\s*[:：]",
    re.I,
)


def parse_lrc(lrc_text: str, strip_credits: bool = False) -> list[tuple[float, str]]:
    lines: list[tuple[float, str]] = []
    ts_re = re.compile(r"\[(\d+):(\d+(?:\.\d+)?)\]")
    for raw in lrc_text.splitlines():
        matches = ts_re.findall(raw)
        if not matches:
            continue
        lyric = ts_re.sub("", raw).strip()
        if not lyric:
            continue
        if strip_credits and _LRC_CREDIT_RE.match(lyric):
            continue
        for mm, ss in matches:
            t = int(mm) * 60.0 + float(ss)
            lines.append((t, lyric))
    lines.sort(key=lambda item: item[0])
    return lines


def clean_track_name(title: str) -> str:
    s = re.sub(r"\s*[\(\[].*?(remaster|feat|ft\.|version|edit|live|deluxe|bonus).*?[\)\]]", "", title, flags=re.I)
    s = re.sub(r"\s*-\s*(remaster|live|radio edit|single version).*$", "", s, flags=re.I)
    return s.strip() or title


def _is_ssl_error(exc: Exception) -> bool:
    if isinstance(exc, ssl.SSLError):
        return True
    reason = getattr(exc, "reason", None)
    if isinstance(reason, ssl.SSLError):
        return True
    return "CERTIFICATE_VERIFY_FAILED" in str(exc) or "SSL" in str(exc).upper()


def _fetch_lyrics_netease(artist: str, title: str, duration: float) -> dict:
    """Fallback synced LRC provider via NetEase Cloud Music over verified HTTPS."""
    res: dict[str, Any] = {"synced": [], "plain": "", "instrumental": False, "source": "netease"}
    primary_artist = artist.split(",")[0].strip()
    clean_t = clean_track_name(title)
    query = f"{primary_artist} {clean_t}".strip() or title
    hdrs = {
        "User-Agent": "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36",
        "Referer": "https://music.163.com/",
    }
    conn = http.client.HTTPSConnection("music.163.com", timeout=8.0)
    try:
        q = urllib.parse.quote(query)
        conn.request("GET", f"/api/search/get?type=1&limit=8&s={q}", headers=hdrs)
        resp = conn.getresponse()
        raw_search = resp.read().decode("utf-8", errors="replace")
        if resp.status != 200:
            return res
        sdata = json.loads(raw_search)
        songs = sdata.get("result", {}).get("songs") or []
        if not songs:
            return res

        t_low = clean_t.lower()
        a_low = primary_artist.lower()

        def _score(song: dict) -> tuple[int, float]:
            sname = str(song.get("name") or "").lower()
            sartists = " ".join(str(a.get("name") or "").lower() for a in (song.get("artists") or []))
            match_pts = 0
            if t_low and (t_low in sname or sname in t_low):
                match_pts += 2
            if a_low and (a_low in sartists or any(w in sartists for w in a_low.split() if len(w) > 2)):
                match_pts += 2
            sdur = float(song.get("duration") or 0) / 1000.0
            dur_diff = abs(sdur - duration) if (duration > 1 and sdur > 1) else 0.0
            return (-match_pts, dur_diff)

        songs.sort(key=_score)
        for cand in songs[:3]:
            sid = cand.get("id")
            if not sid:
                continue
            conn.request("GET", f"/api/song/lyric?id={sid}&lv=1&kv=1&tv=-1", headers=hdrs)
            lresp = conn.getresponse()
            raw_lyr = lresp.read().decode("utf-8", errors="replace")
            if lresp.status != 200:
                continue
            ldata = json.loads(raw_lyr)
            if ldata.get("nolyric"):
                res["instrumental"] = True
                return res
            lrc_txt = str((ldata.get("lrc") or {}).get("lyric") or "").strip()
            if not lrc_txt:
                continue
            if "纯音乐" in lrc_txt and len(lrc_txt) < 80:
                res["instrumental"] = True
                return res
            parsed = parse_lrc(lrc_txt, strip_credits=True)
            if parsed:
                res["synced"] = parsed
                return res
            plain = re.sub(r"\[\d+:\d+(?:\.\d+)?\]", "", lrc_txt).strip()
            if plain:
                res["plain"] = plain
                return res
    finally:
        try:
            conn.close()
        except Exception:
            pass
    return res


def fetch_lyrics(artist: str, title: str, album: str, duration: float, force: bool = False) -> dict:
    """Fetch synced or plain lyrics (LRCLIB primary, NetEase & Lyrics.ovh fallback) with local cache."""
    LYRICS_CACHE_DIR.mkdir(parents=True, exist_ok=True)
    key = hashlib.sha1(f"{artist.lower()}|{title.lower()}".encode("utf-8")).hexdigest()
    cache_file = LYRICS_CACHE_DIR / f"{key}.json"
    if not force and cache_file.is_file():
        try:
            cached = json.loads(cache_file.read_text(encoding="utf-8"))
            if isinstance(cached, dict) and (cached.get("synced") or cached.get("plain") or cached.get("instrumental")):
                return cached
        except Exception:
            pass

    headers = {"User-Agent": "HyprlandDynamicIsland/2.0 (https://github.com/EduDevLab/DOFILES-ARCH)"}
    result: dict[str, Any] = {"synced": [], "plain": "", "instrumental": False, "source": "", "error": ""}
    had_ssl_err = False
    had_net_err = False

    def _get_json(url: str, timeout: float = 4.5):
        req = urllib.request.Request(url, headers=headers)
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return json.loads(resp.read().decode("utf-8"))

    # 1. LRCLIB exact lookup
    lrclib_blocked = False
    try:
        params = {"artist_name": artist, "track_name": title}
        if album:
            params["album_name"] = album
        if duration > 1:
            params["duration"] = str(int(round(duration)))
        data = _get_json("https://lrclib.net/api/get?" + urllib.parse.urlencode(params))
        if isinstance(data, dict):
            if data.get("instrumental"):
                result["instrumental"] = True
                result["source"] = "lrclib"
            elif data.get("syncedLyrics"):
                result["synced"] = parse_lrc(data["syncedLyrics"])
                result["source"] = "lrclib"
            elif data.get("plainLyrics"):
                result["plain"] = data["plainLyrics"]
                result["source"] = "lrclib"
    except Exception as exc:
        if _is_ssl_error(exc):
            had_ssl_err = True
            lrclib_blocked = True
        elif not isinstance(exc, urllib.error.HTTPError):
            had_net_err = True

    # 2. LRCLIB cleaned search fallback (skip if LRCLIB SSL is blocked on current network)
    if not lrclib_blocked and not result["synced"] and not result["plain"] and not result["instrumental"]:
        try:
            primary_artist = artist.split(",")[0].strip()
            clean_t = clean_track_name(title)
            q = urllib.parse.urlencode({"q": f"{primary_artist} {clean_t}"})
            items = _get_json(f"https://lrclib.net/api/search?{q}")
            if isinstance(items, list) and items:
                synced_items = [it for it in items if it.get("syncedLyrics")]
                if synced_items:
                    if duration > 1:
                        synced_items.sort(key=lambda it: abs(float(it.get("duration") or 0) - duration))
                    chosen = synced_items[0]
                else:
                    chosen = items[0]
                if chosen.get("instrumental"):
                    result["instrumental"] = True
                    result["source"] = "lrclib"
                elif chosen.get("syncedLyrics"):
                    result["synced"] = parse_lrc(chosen["syncedLyrics"])
                    result["source"] = "lrclib"
                elif chosen.get("plainLyrics"):
                    result["plain"] = chosen["plainLyrics"]
                    result["source"] = "lrclib"
        except Exception as exc:
            if _is_ssl_error(exc):
                had_ssl_err = True
            elif not isinstance(exc, urllib.error.HTTPError):
                had_net_err = True

    # 3. NetEase Cloud Music fallback (synced LRC over verified HTTPS)
    if not result["synced"] and not result["plain"] and not result["instrumental"]:
        try:
            ne = _fetch_lyrics_netease(artist, title, duration)
            if ne.get("synced") or ne.get("plain") or ne.get("instrumental"):
                result.update(ne)
        except Exception as exc:
            if _is_ssl_error(exc):
                had_ssl_err = True
            else:
                had_net_err = True

    # 4. Lyrics.ovh plain lyrics fallback
    if not result["synced"] and not result["plain"] and not result["instrumental"]:
        try:
            primary_artist = urllib.parse.quote(artist.split(",")[0].strip())
            clean_t = urllib.parse.quote(clean_track_name(title))
            ovh = _get_json(f"https://api.lyrics.ovh/v1/{primary_artist}/{clean_t}", timeout=4.0)
            if isinstance(ovh, dict) and str(ovh.get("lyrics") or "").strip():
                result["plain"] = str(ovh["lyrics"]).strip()
                result["source"] = "lyrics.ovh"
        except Exception as exc:
            if _is_ssl_error(exc):
                had_ssl_err = True
            elif not isinstance(exc, urllib.error.HTTPError):
                had_net_err = True

    if result["synced"] or result["plain"] or result["instrumental"]:
        result["error"] = ""
        try:
            cache_file.write_text(json.dumps(result, ensure_ascii=False), encoding="utf-8")
        except Exception:
            pass
    elif had_ssl_err:
        result["error"] = "ssl"
    elif had_net_err:
        result["error"] = "network"
    return result


def fetch_art_file(art_url: str) -> str | None:
    if not art_url:
        return None
    if art_url.startswith("file://"):
        local = urllib.parse.unquote(art_url[7:])
        return local if os.path.isfile(local) else None
    if not art_url.startswith(("http://", "https://")):
        return None
    ART_CACHE_DIR.mkdir(parents=True, exist_ok=True)
    key = hashlib.sha1(art_url.encode("utf-8")).hexdigest()
    target = ART_CACHE_DIR / f"{key}.img"
    if target.is_file() and target.stat().st_size > 0:
        return str(target)
    try:
        req = urllib.request.Request(art_url, headers={"User-Agent": "HyprlandDynamicIsland/2.0"})
        with urllib.request.urlopen(req, timeout=4.0) as resp:
            data = resp.read()
        if data:
            target.write_bytes(data)
            return str(target)
    except Exception:
        return None
    return None


def extract_art_palette(pix) -> dict[str, str] | None:
    """Extract a vivid accent + dark obsidian tint from album art GdkPixbuf (<1ms)."""
    small = pix.scale_simple(24, 24, 0)  # InterpType.NEAREST
    if not small:
        return None
    pixels = small.get_pixels()
    n_ch = small.get_n_channels()
    rowstride = small.get_rowstride()
    w, h = small.get_width(), small.get_height()

    # 12 hue sectors (30 deg each) using circular mean so red (~0/360 deg) averages accurately
    buckets = [{"w": 0.0, "h_sin": 0.0, "h_cos": 0.0, "s_sum": 0.0} for _ in range(12)]
    for y in range(h):
        row_off = y * rowstride
        for x in range(w):
            off = row_off + x * n_ch
            r = pixels[off] / 255.0
            g = pixels[off + 1] / 255.0
            b = pixels[off + 2] / 255.0
            hue, sat, val = colorsys.rgb_to_hsv(r, g, b)
            if val < 0.18 or sat < 0.20:
                continue
            weight = (sat ** 3.0) * (val ** 1.3)
            b_idx = int((hue * 360.0) // 30) % 12
            rad = hue * 2.0 * math.pi
            buckets[b_idx]["w"] += weight
            buckets[b_idx]["h_sin"] += math.sin(rad) * weight
            buckets[b_idx]["h_cos"] += math.cos(rad) * weight
            buckets[b_idx]["s_sum"] += sat * weight

    best = max(buckets, key=lambda bk: bk["w"])
    if best["w"] <= 0.01:
        return {
            "primary": "#E2E8F0",
            "secondary": "#94A3B8",
            "bg": "#0B0D10",
            "bg_alt": "#13171C",
            "bg_highlight": "#222933",
        }

    avg_hue = (math.atan2(best["h_sin"], best["h_cos"]) / (2.0 * math.pi)) % 1.0
    avg_sat = best["s_sum"] / best["w"]
    vivid_s = max(0.75, min(0.96, avg_sat * 1.15))

    def _hsv_hex(hh: float, ss: float, vv: float) -> str:
        rr, gg, bb = colorsys.hsv_to_rgb(hh % 1.0, max(0.0, min(1.0, ss)), max(0.0, min(1.0, vv)))
        return f"#{int(round(rr * 255)):02X}{int(round(gg * 255)):02X}{int(round(bb * 255)):02X}"

    return {
        "primary": _hsv_hex(avg_hue, vivid_s, 1.0),
        "secondary": _hsv_hex(avg_hue, vivid_s * 0.90, 0.64),
        "bg": _hsv_hex(avg_hue, 0.55 * vivid_s, 0.06),
        "bg_alt": _hsv_hex(avg_hue, 0.55 * vivid_s, 0.11),
        "bg_highlight": _hsv_hex(avg_hue, 0.58 * vivid_s, 0.20),
    }


def run_gui(start_expanded: bool = True, tab_override: str | None = None) -> int:
    # Preload gtk-layer-shell before libwayland-client so Layer-Shell activates reliably
    lib_path = "/usr/lib/libgtk-layer-shell.so.0"
    cur_preload = os.environ.get("LD_PRELOAD", "")
    if os.path.isfile(lib_path) and "libgtk-layer-shell" not in cur_preload:
        env = os.environ.copy()
        env["LD_PRELOAD"] = f"{lib_path}:{cur_preload}" if cur_preload else lib_path
        env["GDK_BACKEND"] = "wayland"
        os.execvpe(sys.executable, [sys.executable, *sys.argv], env)

    import gi  # type: ignore
    gi.require_version("Gdk", "3.0")
    gi.require_version("Gtk", "3.0")
    gi.require_version("GtkLayerShell", "0.1")
    from gi.repository import Gdk, GdkPixbuf, GLib, Gtk, GtkLayerShell, Pango  # type: ignore

    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    PID_FILE.write_text(str(os.getpid()), encoding="utf-8")

    class IslandApp:
        def __init__(self) -> None:
            self.cfg = load_island_config()
            self.lang = load_lang()
            self.palette = load_palette()
            self.spotify_palette: dict[str, str] | None = None
            self.css_provider: Any = None

            self.expanded = start_expanded
            self.pinned = False
            self.hovering = False
            self.modal_open = False
            self.show_timer_id = 0
            self.hide_timer_id = 0
            self.expand_gen = 0
            self.resize_follow_id = 0
            self.show_started_at = 0.0
            self.show_delay_cur = 1000
            self.charge_anim_id = 0
            self.hide_started_at = 0.0
            self.hide_delay_cur = 2000
            self.drain_anim_id = 0
            self.tab_ind_x = 0.0
            self.tab_ind_w = 76.0
            self.tab_target_x = 0.0
            self.tab_target_w = 76.0
            self.tab_anim_id = 0
            self.art_prev_pix: Any = None
            self.art_curr_pix: Any = None
            self.art_fade_alpha = 1.0
            self.art_fade_id = 0
            self.eq_levels = [0.0] * 12
            self.eq_peaks = [0.0] * 12
            self.eq_anim_id = 0
            self.eq_phase = 0.0
            self.pomo_frac = 0.0
            self.pomo_is_break = False
            self.pomo_running = False
            self.sys_hw: dict[str, Any] = {"vol": 0, "muted": False, "bright": -1}
            self.sys_tel: dict[str, Any] = read_sys_telemetry_fast()
            self.updating_hw_sliders = False
            self.vol_debounce_id = 0
            self.bright_debounce_id = 0
            self.caffeine_proc: Any = None
            self.clip_items: list[tuple[str, str]] = []
            self.scroll_anim_id = 0
            self.scroll_target = 0.0
            self.manual_scroll_until = 0.0
            self.stop_event = threading.Event()

            # Media / Lyrics / Pomodoro state (updated from background threads)
            self.media = {
                "active": False, "player": "", "player_raw": None, "status": "Stopped",
                "title": "Sin reproducción", "artist": "Abre Spotify para ver carátula y letras",
                "album": "", "art_url": "", "position": 0.0, "length": 0.0,
                "polled_at": time.monotonic(),
            }
            self.ls_running = False
            self.ls_peers: list[dict] = []
            self.ls_selected_ip: str | None = None
            self.ls_scanning = False
            self.ls_sending = False
            self.current_track_key = ""
            self.current_art_url = ""
            self.seeking = False
            self.lyrics_visible = bool(self.cfg["show_lyrics"])
            self.lyrics_source = ""
            self.synced_lines: list[tuple[float, str]] = []
            self.lyric_widgets: list[tuple[Any, Any]] = []
            self.active_lyric_idx = -1
            self.lyric_scroll_pending = False

            self.win = Gtk.Window(type=Gtk.WindowType.TOPLEVEL)
            self.win.set_title("Hyprland Dynamic Island")
            self.win.set_decorated(False)
            self.win.set_resizable(False)
            self.win.set_app_paintable(True)
            screen = self.win.get_screen()
            visual = screen.get_rgba_visual() if screen else None
            if visual:
                self.win.set_visual(visual)
            self._apply_css()

            self.win.add_events(
                Gdk.EventMask.ENTER_NOTIFY_MASK
                | Gdk.EventMask.LEAVE_NOTIFY_MASK
                | Gdk.EventMask.POINTER_MOTION_MASK
            )
            self.win.connect("destroy", self.quit)
            self.win.connect("key-press-event", self.on_key_press)
            self.win.connect("enter-notify-event", self.on_enter)
            self.win.connect("leave-notify-event", self.on_leave)
            self.win.connect("motion-notify-event", self.on_motion)

            # Wayland Layer-Shell OVERLAY (floats above LocalSend and all windows)
            GtkLayerShell.init_for_window(self.win)
            GtkLayerShell.set_layer(self.win, GtkLayerShell.Layer.OVERLAY)
            GtkLayerShell.set_namespace(self.win, "hypr-island")
            GtkLayerShell.set_anchor(self.win, GtkLayerShell.Edge.TOP, True)
            GtkLayerShell.set_margin(self.win, GtkLayerShell.Edge.TOP, self.cfg["margin_top"])

            # Mode stack switches cleanly between collapsed hover bar and expanded island
            self.mode_stack = Gtk.Stack()
            self.mode_stack.set_vhomogeneous(False)
            self.mode_stack.set_hhomogeneous(False)
            self.mode_stack.set_transition_type(Gtk.StackTransitionType.NONE)
            self.win.add(self.mode_stack)

            self.collapsed_view = self._build_collapsed_view()
            self.expanded_view = self._build_expanded_view()
            self.mode_stack.add_named(self.collapsed_view, "collapsed")
            self.mode_stack.add_named(self.expanded_view, "expanded")

            tab_map = {
                "media": "spotify",
                "spotify": "spotify",
                "pomodoro": "pomodoro",
                "localsend": "localsend",
                "sys": "sys",
            }
            init_tab = tab_map.get(tab_override or self.cfg["default_tab"], "spotify")
            self.switch_tab(init_tab, resize=False, auto_scan=False)

            # Show children first so Gtk.Stack honors set_visible_child_name BEFORE window maps on Wayland
            self.collapsed_view.show_all()
            self.expanded_view.show_all()
            self.lyrics_wrap.set_visible(self.lyrics_visible)
            self.mode_stack.show()
            self.mode_stack.set_visible_child_name("expanded" if start_expanded else "collapsed")
            GtkLayerShell.set_keyboard_mode(
                self.win,
                GtkLayerShell.KeyboardMode.ON_DEMAND if start_expanded else GtkLayerShell.KeyboardMode.NONE,
            )
            self.win.show()
            self._apply_language()
            self._schedule_tab_indicator_sync()
            if start_expanded and init_tab == "localsend":
                GLib.idle_add(lambda: (self._ls_scan_devices(), False)[1])
            elif start_expanded and init_tab == "sys":
                self._refresh_sys_async()

            # Start background non-blocking workers
            threading.Thread(target=self._poll_worker, daemon=True).start()
            threading.Thread(target=self._hypr_ipc_worker, daemon=True).start()
            if LS_PROTO:
                LS_PROTO.MulticastListener(
                    on_peer=lambda p: GLib.idle_add(self._on_ls_peer_found, p),
                    stop_event=self.stop_event,
                ).start()

            # Smooth 150ms local UI tick (pure in-memory interpolation: zero subprocesses!)
            GLib.timeout_add(150, self._ui_tick)

        def t(self, es: str, en: str) -> str:
            return en if self.lang == "en" else es

        def _apply_language(self) -> None:
            self.btn_lyrics_toggle.set_label(
                self.t("󰄬 Letras", "󰄬 Lyrics") if self.lyrics_visible else self.t("󰄬 +Letras", "󰄬 +Lyrics")
            )
            self.btn_pomo_skip.set_label(self.t("󰒭 Saltar", "󰒭 Skip"))
            self.btn_ls_scan.set_label(self.t("󰑐 Escanear", "󰑐 Scan"))
            self.lbl_ls_drop.set_text(self.t("󰑊  ARRASTRA ARCHIVOS PARA ENVIAR DIRECTO", "󰑊  DROP FILES TO SEND DIRECTLY"))
            self.entry_ls_text.set_placeholder_text(
                self.t("Texto o #IP (ej. #45) + Enter...", "Text or #IP (e.g. #45) + Enter...")
            )
            self.btn_ls_pick.set_label(self.t("󰈔 Archivo", "󰈔 File"))
            self.btn_ls_clip.set_label(self.t("󰅌 Clip", "󰅌 Clip"))
            self.btn_ls_open.set_label(self.t("󰑊 App", "󰑊 App"))
            self.btn_sys_picker.set_label(self.t("󰈊 Color", "󰈊 Color"))
            self.btn_sys_shot.set_label(self.t("󰄀 Captura", "󰄀 Shot"))
            self.btn_sys_caffeine.set_label(self.t("󰅶 Café", "󰅶 Awake"))
            self.btn_sys_settings.set_label(self.t("󰒓 Ajustes", "󰒓 Settings"))
            self.lbl_clip_hdr.set_text(self.t("󰅌  Portapapeles reciente", "󰅌  Recent clipboard"))
            self._render_ls_peers()
            self._render_clip_items()
            if self.synced_lines:
                src_tag = f" ({self.lyrics_source})" if self.lyrics_source else ""
                self.lbl_lyrics_tag.set_text(
                    self.t(f"󰄬  Letras sincronizadas{src_tag}", f"󰄬  Synced lyrics{src_tag}")
                )
            else:
                self.lbl_lyrics_tag.set_text(self.t("󰄬  Letras", "󰄬  Lyrics"))

        # ------------------------------------------------------------------
        # CSS Theme (Sharp minimalist, zero rounded corners)
        # ------------------------------------------------------------------
        def _apply_css(self) -> None:
            p = self.palette
            sp = self.spotify_palette or p
            css = f"""
            * {{
                font-family: "JetBrainsMono Nerd Font", "CaskaydiaCove Nerd Font", monospace;
                border-radius: 0px;
            }}
            window {{
                background-color: transparent;
            }}
            .hover-bar-wrap {{
                background-color: transparent;
                padding: 0px 0px 6px 0px;
            }}
            .hover-bar {{
                background-color: {hex_to_rgba_css(p["primary"], 0.65)};
                min-height: 4px;
                min-width: 150px;
            }}
            .hover-bar.hover-pending {{
                background-color: {p["primary"]};
                min-height: 5px;
            }}
            .hover-mini {{
                background-color: {hex_to_rgba_css(p["bg"], 0.92)};
                border: 1px solid {hex_to_rgba_css(p["primary"], 0.70)};
                color: {p["primary"]};
                padding: 2px 10px;
                font-size: 10.5px;
                font-weight: 700;
            }}
            .hover-mini.hover-pending {{
                border-color: {p["primary"]};
                background-color: {hex_to_rgba_css(p["bg_highlight"], 0.96)};
            }}
            .island-root {{
                background-color: {hex_to_rgba_css(p["bg"], 0.96)};
                border: 2px solid {p["primary"]};
                color: {p["fg"]};
            }}
            .island-header {{
                background-color: {hex_to_rgba_css(p["bg_alt"], 0.98)};
                border-bottom: 1px solid {hex_to_rgba_css(p["primary"], 0.25)};
                padding: 5px 7px;
            }}
            .tab-btn {{
                background: transparent;
                color: {p["fg_dim"]};
                border: 1px solid transparent;
                padding: 4px 9px;
                font-size: 11px;
                font-weight: 700;
            }}
            .tab-btn:hover {{
                color: {p["primary"]};
                background-color: {hex_to_rgba_css(p["primary"], 0.08)};
            }}
            .tab-btn.active {{
                color: {p["bg"]};
                background-color: {p["primary"]};
            }}
            .hdr-pomo {{
                color: {p["primary"]};
                font-size: 10.5px;
                font-weight: 700;
                padding: 0 4px;
            }}
            .section-pad {{
                padding: 12px 14px;
            }}
            .art-frame {{
                border: 1px solid {hex_to_rgba_css(p["primary"], 0.70)};
                background-color: {p["bg_alt"]};
                padding: 1px;
            }}
            .track-title {{
                color: {p["primary"]};
                font-size: 12.5px;
                font-weight: 800;
            }}
            .track-sub {{
                color: {p["fg_dim"]};
                font-size: 10.5px;
            }}
            .time-lbl {{
                color: {p["fg_dim"]};
                font-size: 9.5px;
            }}
            scale trough {{
                background-color: {p["bg_highlight"]};
                min-height: 3px;
            }}
            scale highlight {{
                background-color: {p["primary"]};
                min-height: 3px;
            }}
            scale slider {{
                background-color: {p["primary"]};
                min-width: 7px;
                min-height: 9px;
                margin: -3px 0;
            }}
            .icon-btn {{
                background-color: transparent;
                color: {p["fg_dim"]};
                border: 1px solid transparent;
                padding: 3px 7px;
                font-size: 11px;
                font-weight: 700;
            }}
            .icon-btn:hover {{
                border-color: {hex_to_rgba_css(p["primary"], 0.65)};
                color: {p["primary"]};
                background-color: {hex_to_rgba_css(p["primary"], 0.10)};
            }}
            .icon-btn.pinned {{
                border-color: {p["primary"]};
                color: {p["bg"]};
                background-color: {p["primary"]};
            }}
            .accent-btn {{
                background-color: {p["primary"]};
                color: {p["bg"]};
                border: 1px solid {p["primary"]};
                padding: 3px 11px;
                font-size: 11px;
                font-weight: 800;
            }}
            .accent-btn:hover {{
                background-color: {p["secondary"]};
                color: #FFFFFF;
            }}
            .small-btn {{
                background-color: transparent;
                color: {p["fg_dim"]};
                border: 1px solid transparent;
                padding: 2px 7px;
                font-size: 10px;
                font-weight: 700;
            }}
            .small-btn:hover {{
                color: {p["primary"]};
                border-color: {hex_to_rgba_css(p["primary"], 0.55)};
                background-color: {hex_to_rgba_css(p["primary"], 0.08)};
            }}
            .lyrics-header {{
                background-color: {hex_to_rgba_css(p["bg_alt"], 0.90)};
                border-top: 1px solid {hex_to_rgba_css(p["primary"], 0.25)};
                padding: 4px 12px;
            }}
            .lyrics-tag {{
                color: {p["fg_dim"]};
                font-size: 9.5px;
                font-weight: 700;
                letter-spacing: 0.4px;
            }}
            .lyrics-scroll {{
                background-color: {hex_to_rgba_css(p["bg_alt"], 0.72)};
                padding: 6px 10px;
            }}
            .lyric-btn {{
                background: transparent;
                border: none;
                border-left: 2px solid transparent;
                padding: 4px 10px;
                margin: 1px 0;
            }}
            .lyric-btn:hover {{
                background-color: {hex_to_rgba_css(p["primary"], 0.06)};
            }}
            .lyric-btn.active {{
                border-left: 2px solid {p["primary"]};
                background-color: {hex_to_rgba_css(p["primary"], 0.10)};
                padding: 5px 8px;
            }}
            .lyric-past {{
                color: {hex_to_rgba_css(p["fg_dim"], 0.42)};
                font-size: 10.5px;
            }}
            .lyric-next {{
                color: {hex_to_rgba_css(p["fg"], 0.74)};
                font-size: 11px;
            }}
            .lyric-active {{
                color: {p["primary"]};
                font-size: 12.5px;
                font-weight: 800;
            }}
            .pomo-panel {{
                padding: 12px 12px;
            }}
            .pomo-clock {{
                color: {p["primary"]};
                font-size: 30px;
                font-weight: 800;
            }}
            .pomo-clock.break {{
                color: {p["teal"]};
            }}
            .pomo-clock.idle {{
                color: {p["fg_dim"]};
            }}
            .pomo-phase {{
                color: {p["fg_dim"]};
                font-size: 10px;
                font-weight: 700;
            }}
            .dropzone {{
                background-color: {p["bg_alt"]};
                border: 1px dashed {p["primary"]};
                padding: 8px 10px;
            }}
            .peer-btn {{
                background-color: {p["bg_alt"]};
                color: {p["fg_dim"]};
                border: 1px solid {hex_to_rgba_css(p["primary"], 0.25)};
                padding: 3px 8px;
                font-size: 10.5px;
                font-weight: 700;
            }}
            .peer-btn:hover {{
                color: {p["primary"]};
                border-color: {p["primary"]};
            }}
            .peer-btn.selected {{
                background-color: {p["primary"]};
                color: {p["bg"]};
                border-color: {p["primary"]};
            }}
            .ls-entry {{
                background-color: {p["bg_alt"]};
                color: {p["fg"]};
                border: 1px solid {hex_to_rgba_css(p["primary"], 0.35)};
                padding: 3px 8px;
                font-size: 11px;
                min-height: 22px;
            }}
            .ls-entry:focus {{
                border-color: {p["primary"]};
            }}
            progressbar trough {{
                background-color: {p["bg_highlight"]};
                min-height: 4px;
            }}
            progressbar progress {{
                background-color: {p["primary"]};
                min-height: 4px;
            }}
            .status-on {{
                color: {p["primary"]};
                font-weight: 800;
                font-size: 11px;
            }}
            .status-off {{
                color: {p["fg_dim"]};
                font-weight: 700;
                font-size: 11px;
            }}
            .danger-btn {{
                background-color: {p["bg_alt"]};
                color: {p["error"]};
                border: 1px solid {hex_to_rgba_css(p["error"], 0.45)};
                padding: 2px 8px;
                font-size: 10px;
                font-weight: 700;
            }}
            .danger-btn:hover {{
                background-color: {p["error"]};
                color: #FFFFFF;
            }}
            .sys-metric-box {{
                background-color: {hex_to_rgba_css(p["bg_alt"], 0.85)};
                border: 1px solid {hex_to_rgba_css(p["primary"], 0.18)};
                padding: 5px 8px;
            }}
            .sys-metric-val {{
                color: {p["fg"]};
                font-size: 11px;
                font-weight: 800;
            }}
            .sys-metric-lbl {{
                color: {p["fg_dim"]};
                font-size: 9.5px;
                font-weight: 700;
            }}
            .tool-btn {{
                background-color: {p["bg_alt"]};
                color: {p["fg"]};
                border: 1px solid {hex_to_rgba_css(p["primary"], 0.22)};
                padding: 4px 8px;
                font-size: 10.5px;
                font-weight: 700;
            }}
            .tool-btn:hover {{
                color: {p["primary"]};
                border-color: {p["primary"]};
                background-color: {hex_to_rgba_css(p["primary"], 0.10)};
            }}
            .tool-btn.active {{
                background-color: {p["primary"]};
                color: {p["bg"]};
                border-color: {p["primary"]};
            }}
            .clip-btn {{
                background-color: transparent;
                color: {hex_to_rgba_css(p["fg"], 0.85)};
                border: none;
                border-left: 2px solid {hex_to_rgba_css(p["primary"], 0.25)};
                padding: 3px 8px;
                font-size: 10px;
            }}
            .clip-btn:hover {{
                border-left: 2px solid {p["primary"]};
                color: {p["primary"]};
                background-color: {hex_to_rgba_css(p["primary"], 0.08)};
            }}
            /* Dynamic per-song color scoped strictly to the Spotify view (including outer border & header while on Spotify tab) */
            .island-root.island-spotify-active {{
                border: 2px solid {sp["primary"]};
                background-color: {hex_to_rgba_css(sp["bg"], 0.96)};
            }}
            .island-root.island-spotify-active .island-header {{
                background-color: {hex_to_rgba_css(sp["bg_alt"], 0.98)};
                border-bottom: 1px solid {hex_to_rgba_css(sp["primary"], 0.35)};
            }}
            .island-root.island-spotify-active .tab-btn.active {{
                color: {sp["bg"]};
                background-color: {sp["primary"]};
            }}
            .island-root.island-spotify-active .tab-btn:hover {{
                color: {sp["primary"]};
                background-color: {hex_to_rgba_css(sp["primary"], 0.10)};
            }}
            .island-root.island-spotify-active .island-header .icon-btn {{
                background-color: transparent;
                color: {p["fg_dim"]};
                border-color: transparent;
            }}
            .island-root.island-spotify-active .island-header .icon-btn:hover {{
                border-color: {hex_to_rgba_css(sp["primary"], 0.70)};
                color: {sp["primary"]};
                background-color: {hex_to_rgba_css(sp["primary"], 0.12)};
            }}
            .island-root.island-spotify-active .island-header .icon-btn.pinned {{
                border-color: {sp["primary"]};
                color: {sp["bg"]};
                background-color: {sp["primary"]};
            }}
            .spotify-section {{
                background-color: {hex_to_rgba_css(sp["bg"], 0.96)};
            }}
            .spotify-section .art-frame {{
                border: 1px solid {hex_to_rgba_css(sp["primary"], 0.85)};
                background-color: {sp["bg_alt"]};
            }}
            .spotify-section .track-title {{
                color: {sp["primary"]};
            }}
            .spotify-section scale trough {{
                background-color: {sp["bg_highlight"]};
            }}
            .spotify-section scale highlight,
            .spotify-section scale slider {{
                background-color: {sp["primary"]};
            }}
            .spotify-section .accent-btn {{
                background-color: {sp["primary"]};
                color: {sp["bg"]};
                border-color: {sp["primary"]};
            }}
            .spotify-section .accent-btn:hover {{
                background-color: {sp["secondary"]};
                color: #FFFFFF;
            }}
            .spotify-section .icon-btn,
            .spotify-section .small-btn {{
                background-color: transparent;
                color: {p["fg_dim"]};
                border-color: transparent;
            }}
            .spotify-section .icon-btn:hover,
            .spotify-section .small-btn:hover {{
                border-color: {hex_to_rgba_css(sp["primary"], 0.65)};
                color: {sp["primary"]};
                background-color: {hex_to_rgba_css(sp["primary"], 0.12)};
            }}
            .spotify-section .lyrics-header {{
                background-color: {hex_to_rgba_css(sp["bg_alt"], 0.94)};
                border-top: 1px solid {hex_to_rgba_css(sp["primary"], 0.35)};
            }}
            .spotify-section .lyrics-scroll {{
                background-color: {hex_to_rgba_css(sp["bg_alt"], 0.78)};
            }}
            .spotify-section .lyric-btn:hover {{
                background-color: {hex_to_rgba_css(sp["primary"], 0.08)};
            }}
            .spotify-section .lyric-btn.active {{
                border-left: 2px solid {sp["primary"]};
                background-color: {hex_to_rgba_css(sp["primary"], 0.14)};
            }}
            .spotify-section .lyric-active {{
                color: {sp["primary"]};
            }}
            """
            if self.css_provider is None:
                default_screen = self.win.get_screen()
                if default_screen:
                    self.css_provider = Gtk.CssProvider()
                    Gtk.StyleContext.add_provider_for_screen(
                        default_screen,
                        self.css_provider,
                        Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION,
                    )
            if self.css_provider is not None:
                try:
                    self.css_provider.load_from_data(css.encode("utf-8"))
                except Exception:
                    pass

        # ------------------------------------------------------------------
        # Collapsed View (Minimal Hover Trigger: thin accent bar or mini pill)
        # ------------------------------------------------------------------
        def _build_collapsed_view(self) -> Any:
            ev = Gtk.EventBox()
            ev.set_visible_window(False)
            ev.add_events(
                Gdk.EventMask.BUTTON_PRESS_MASK
                | Gdk.EventMask.ENTER_NOTIFY_MASK
                | Gdk.EventMask.LEAVE_NOTIFY_MASK
            )
            ev.connect("button-press-event", lambda *_: (self.set_expanded(True), True)[1])

            self.collapsed_stack = Gtk.Stack()
            self.collapsed_stack.set_vhomogeneous(False)
            self.collapsed_stack.set_hhomogeneous(False)
            ev.add(self.collapsed_stack)

            # Style 1: "bar" - animated sharp Cairo hover/progress line
            bar_wrap = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
            bar_wrap.get_style_context().add_class("hover-bar-wrap")
            self.hover_strip = Gtk.DrawingArea()
            self.hover_strip.set_size_request(160, 5)
            self.hover_strip.connect("draw", self._draw_hover_bar)
            bar_wrap.pack_start(self.hover_strip, False, False, 0)
            self.collapsed_stack.add_named(bar_wrap, "bar")

            # Style 2: "mini" - compact pill showing active track / pomodoro
            self.mini_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
            self.mini_box.get_style_context().add_class("hover-mini")
            self.lbl_mini = Gtk.Label(label="󰓇  Isla")
            self.lbl_mini.set_ellipsize(Pango.EllipsizeMode.END)
            self.lbl_mini.set_max_width_chars(26)
            self.mini_box.pack_start(self.lbl_mini, True, True, 0)
            self.collapsed_stack.add_named(self.mini_box, "mini")

            self.collapsed_stack.set_visible_child_name(self.cfg["collapsed_style"])
            return ev

        # ------------------------------------------------------------------
        # Expanded View (4 Separate Compact Tabs + Shutter & Rail Animations)
        # ------------------------------------------------------------------
        def _build_expanded_view(self) -> Any:
            self.outer = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
            self.outer.get_style_context().add_class("island-root")
            self.outer.set_size_request(self.cfg["width"], -1)

            # Header
            self.header_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=2)
            self.header_box.get_style_context().add_class("island-header")
            self.outer.pack_start(self.header_box, False, False, 0)

            self.btn_tab_spotify = Gtk.Button(label="󰓇 Spotify")
            self.btn_tab_spotify.get_style_context().add_class("tab-btn")
            self.btn_tab_spotify.connect("clicked", lambda *_: self.switch_tab("spotify"))
            self.header_box.pack_start(self.btn_tab_spotify, False, False, 0)

            self.btn_tab_pomo = Gtk.Button(label="󰔟 Pomo")
            self.btn_tab_pomo.get_style_context().add_class("tab-btn")
            self.btn_tab_pomo.connect("clicked", lambda *_: self.switch_tab("pomodoro"))
            self.header_box.pack_start(self.btn_tab_pomo, False, False, 0)

            self.btn_tab_ls = Gtk.Button(label="󰑊 Send")
            self.btn_tab_ls.get_style_context().add_class("tab-btn")
            self.btn_tab_ls.connect("clicked", lambda *_: self.switch_tab("localsend"))
            self.header_box.pack_start(self.btn_tab_ls, False, False, 0)

            self.btn_tab_sys = Gtk.Button(label="󰍛 Sys")
            self.btn_tab_sys.get_style_context().add_class("tab-btn")
            self.btn_tab_sys.connect("clicked", lambda *_: self.switch_tab("sys"))
            self.header_box.pack_start(self.btn_tab_sys, False, False, 0)

            btn_hide = Gtk.Button(label="󰅖")
            btn_hide.get_style_context().add_class("icon-btn")
            btn_hide.set_tooltip_text("Ocultar isla (Esc)")
            btn_hide.connect("clicked", lambda *_: self.set_expanded(False))

            self.btn_pin = Gtk.Button(label="󰐃")
            self.btn_pin.get_style_context().add_class("icon-btn")
            self.btn_pin.set_tooltip_text("Fijar abierta (evita auto-ocultar)")
            self.btn_pin.connect("clicked", self._toggle_pin)

            self.lbl_hdr_pomo = Gtk.Label(label="")
            self.lbl_hdr_pomo.get_style_context().add_class("hdr-pomo")

            self.header_box.pack_end(btn_hide, False, False, 0)
            self.header_box.pack_end(self.btn_pin, False, False, 2)
            self.header_box.pack_end(self.lbl_hdr_pomo, False, False, 4)

            # 2px architectural Cairo rail: sliding active-tab underline + hide countdown drain
            self.rail_canvas = Gtk.DrawingArea()
            self.rail_canvas.set_size_request(-1, 2)
            self.rail_canvas.connect("draw", self._draw_header_rail)
            self.outer.pack_start(self.rail_canvas, False, False, 0)

            # Directional horizontal sliding stack of the 4 tabs
            self.stack = Gtk.Stack()
            self.stack.set_vhomogeneous(False)
            self.stack.set_hhomogeneous(True)
            self.stack.set_transition_type(Gtk.StackTransitionType.SLIDE_LEFT_RIGHT)
            self.stack.set_transition_duration(170)
            self.outer.pack_start(self.stack, True, True, 0)

            self.stack.add_named(self._build_spotify_tab(), "spotify")
            self.stack.add_named(self._build_pomodoro_tab(), "pomodoro")
            self.stack.add_named(self._build_localsend_tab(), "localsend")
            self.stack.add_named(self._build_sys_tab(), "sys")
            return self.outer

        def _build_spotify_tab(self) -> Any:
            root = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
            root.get_style_context().add_class("spotify-section")

            card = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
            card.get_style_context().add_class("section-pad")
            root.pack_start(card, False, False, 0)

            # Unclipped album art container (88x88 outer frame with Cairo crossfade canvas)
            art_box = Gtk.Box()
            art_box.get_style_context().add_class("art-frame")
            art_box.set_size_request(88, 88)
            art_box.set_valign(Gtk.Align.CENTER)
            art_box.set_halign(Gtk.Align.CENTER)
            self.art_canvas = Gtk.DrawingArea()
            self.art_canvas.set_size_request(84, 84)
            self.art_canvas.set_halign(Gtk.Align.CENTER)
            self.art_canvas.set_valign(Gtk.Align.CENTER)
            self.art_canvas.connect("draw", self._draw_art_canvas)
            art_box.pack_start(self.art_canvas, True, True, 0)
            card.pack_start(art_box, False, False, 0)

            info = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=3)
            card.pack_start(info, True, True, 0)

            top_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
            self.lbl_title = Gtk.Label(label="Sin reproducción")
            self.lbl_title.set_xalign(0)
            self.lbl_title.set_ellipsize(Pango.EllipsizeMode.END)
            self.lbl_title.set_max_width_chars(28)
            self.lbl_title.get_style_context().add_class("track-title")
            top_row.pack_start(self.lbl_title, True, True, 0)

            # 12-bar sharp terminal spectrum visualizer (active only while playing)
            self.eq_canvas = Gtk.DrawingArea()
            self.eq_canvas.set_size_request(48, 14)
            self.eq_canvas.set_valign(Gtk.Align.CENTER)
            self.eq_canvas.connect("draw", self._draw_eq_canvas)

            self.lbl_player = Gtk.Label(label="SPOTIFY")
            self.lbl_player.get_style_context().add_class("pomo-phase")
            top_row.pack_end(self.lbl_player, False, False, 0)
            top_row.pack_end(self.eq_canvas, False, False, 2)
            info.pack_start(top_row, False, False, 0)

            self.lbl_artist = Gtk.Label(label="Abre Spotify para ver carátula y letras")
            self.lbl_artist.set_xalign(0)
            self.lbl_artist.set_ellipsize(Pango.EllipsizeMode.END)
            self.lbl_artist.set_max_width_chars(44)
            self.lbl_artist.get_style_context().add_class("track-sub")
            info.pack_start(self.lbl_artist, False, False, 0)

            prog_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
            self.lbl_pos = Gtk.Label(label="00:00")
            self.lbl_pos.get_style_context().add_class("time-lbl")
            self.scale_pos = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0, 100, 1)
            self.scale_pos.set_draw_value(False)
            self.scale_pos.connect("button-press-event", self._on_seek_start)
            self.scale_pos.connect("button-release-event", self._on_seek_end)
            self.lbl_len = Gtk.Label(label="00:00")
            self.lbl_len.get_style_context().add_class("time-lbl")
            prog_box.pack_start(self.lbl_pos, False, False, 0)
            prog_box.pack_start(self.scale_pos, True, True, 0)
            prog_box.pack_start(self.lbl_len, False, False, 0)
            info.pack_start(prog_box, False, False, 0)

            ctrl = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
            btn_prev = Gtk.Button(label="󰒮")
            btn_prev.get_style_context().add_class("icon-btn")
            btn_prev.connect("clicked", lambda *_: self._media_action("previous"))

            self.btn_play = Gtk.Button(label="󰐊")
            self.btn_play.get_style_context().add_class("accent-btn")
            self.btn_play.connect("clicked", lambda *_: self._media_action("play-pause"))

            btn_next = Gtk.Button(label="󰒭")
            btn_next.get_style_context().add_class("icon-btn")
            btn_next.connect("clicked", lambda *_: self._media_action("next"))

            self.btn_lyrics_toggle = Gtk.Button(label="󰄬 Letras")
            self.btn_lyrics_toggle.get_style_context().add_class("small-btn")
            self.btn_lyrics_toggle.connect("clicked", self._toggle_lyrics)

            btn_spotify = Gtk.Button(label="󰓇")
            btn_spotify.set_tooltip_text("Abrir / enfocar Spotify")
            btn_spotify.get_style_context().add_class("small-btn")
            btn_spotify.connect("clicked", self._open_spotify)

            ctrl.pack_start(btn_prev, False, False, 0)
            ctrl.pack_start(self.btn_play, False, False, 0)
            ctrl.pack_start(btn_next, False, False, 0)
            ctrl.pack_end(btn_spotify, False, False, 0)
            ctrl.pack_end(self.btn_lyrics_toggle, False, False, 0)
            info.pack_end(ctrl, False, False, 0)

            # Upgraded Lyrics Container (header + scrollable smooth-tracking stage)
            self.lyrics_wrap = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
            lyr_hdr = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
            lyr_hdr.get_style_context().add_class("lyrics-header")
            self.lbl_lyrics_tag = Gtk.Label(label="󰄬  Letras")
            self.lbl_lyrics_tag.set_xalign(0)
            self.lbl_lyrics_tag.get_style_context().add_class("lyrics-tag")
            btn_lyr_ref = Gtk.Button(label="󰜉")
            btn_lyr_ref.set_tooltip_text("Recargar letra desde LRCLIB")
            btn_lyr_ref.get_style_context().add_class("small-btn")
            btn_lyr_ref.connect("clicked", self._force_reload_lyrics)
            lyr_hdr.pack_start(self.lbl_lyrics_tag, True, True, 0)
            lyr_hdr.pack_end(btn_lyr_ref, False, False, 0)
            self.lyrics_wrap.pack_start(lyr_hdr, False, False, 0)

            self.lyrics_scroll = Gtk.ScrolledWindow()
            self.lyrics_scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
            self.lyrics_scroll.set_size_request(-1, self.cfg["lyrics_height"])
            self.lyrics_scroll.get_style_context().add_class("lyrics-scroll")
            self.lyrics_scroll.connect("scroll-event", self._on_manual_lyrics_scroll)

            self.lyrics_vbox = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
            self.lyrics_scroll.add(self.lyrics_vbox)
            self.lyrics_wrap.pack_start(self.lyrics_scroll, True, True, 0)
            self._set_lyrics_message("Reproduce música en Spotify para ver letras sincronizadas")
            root.pack_start(self.lyrics_wrap, True, True, 0)

            return root

        def _build_pomodoro_tab(self) -> Any:
            root = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
            root.get_style_context().add_class("pomo-panel")

            self.lbl_pomo_phase = Gtk.Label(label="󰔟 Pomodoro")
            self.lbl_pomo_phase.set_xalign(0.5)
            self.lbl_pomo_phase.get_style_context().add_class("pomo-phase")
            root.pack_start(self.lbl_pomo_phase, False, False, 0)

            self.lbl_pomo_clock = Gtk.Label(label="25:00")
            self.lbl_pomo_clock.set_xalign(0.5)
            self.lbl_pomo_clock.get_style_context().add_class("pomo-clock")
            root.pack_start(self.lbl_pomo_clock, False, False, 2)

            # 24-segment sharp terminal progress rail
            self.pomo_canvas = Gtk.DrawingArea()
            self.pomo_canvas.set_size_request(-1, 8)
            self.pomo_canvas.connect("draw", self._draw_pomo_rail)
            root.pack_start(self.pomo_canvas, False, False, 2)

            row1 = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
            self.btn_pomo_toggle = Gtk.Button(label="󰐊 Iniciar")
            self.btn_pomo_toggle.get_style_context().add_class("accent-btn")
            self.btn_pomo_toggle.connect("clicked", lambda *_: run_pomodoro_cmd(["toggle"]))

            self.btn_pomo_skip = Gtk.Button(label="󰒭 Saltar")
            self.btn_pomo_skip.get_style_context().add_class("icon-btn")
            self.btn_pomo_skip.connect("clicked", lambda *_: run_pomodoro_cmd(["skip"]))

            btn_pomo_reset = Gtk.Button(label="󰜉 Reset")
            btn_pomo_reset.get_style_context().add_class("icon-btn")
            btn_pomo_reset.connect("clicked", lambda *_: run_pomodoro_cmd(["reset"]))

            row1.pack_start(self.btn_pomo_toggle, True, True, 0)
            row1.pack_start(self.btn_pomo_skip, True, True, 0)
            row1.pack_start(btn_pomo_reset, True, True, 0)
            root.pack_start(row1, False, False, 0)

            row2 = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
            for label, w, s, l in (("25 / 5", "25", "5", "15"), ("50 / 10", "50", "10", "20"), ("15 / 3", "15", "3", "10")):
                b = Gtk.Button(label=label)
                b.get_style_context().add_class("small-btn")
                b.connect("clicked", lambda _b, ww=w, ss=s, ll=l: run_pomodoro_cmd(["preset", ww, ss, ll]))
                row2.pack_start(b, True, True, 0)
            root.pack_start(row2, False, False, 0)

            return root

        def _build_localsend_tab(self) -> Any:
            root = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
            root.get_style_context().add_class("section-pad")

            # Row 1: Discovered devices count + Scan + LAN IP + Open App / Downloads
            st_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=5)
            self.lbl_ls_status = Gtk.Label(label="○ LOCALSEND")
            self.lbl_ls_status.set_xalign(0)
            self.lbl_ls_status.get_style_context().add_class("status-off")

            self.btn_ls_scan = Gtk.Button(label="󰑐 Escanear")
            self.btn_ls_scan.get_style_context().add_class("small-btn")
            self.btn_ls_scan.connect("clicked", lambda *_: self._ls_scan_devices())

            self.lbl_ls_ip = Gtk.Label(label=f"{get_lan_ip()}")
            self.lbl_ls_ip.get_style_context().add_class("time-lbl")

            self.btn_ls_open = Gtk.Button(label="󰑊 App")
            self.btn_ls_open.set_tooltip_text("Abrir / enfocar app LocalSend (para recibir archivos)")
            self.btn_ls_open.get_style_context().add_class("small-btn")
            self.btn_ls_open.connect("clicked", lambda *_: self._ls_launch())

            btn_dl = Gtk.Button(label="󰉋")
            btn_dl.set_tooltip_text("Abrir ~/Downloads")
            btn_dl.get_style_context().add_class("small-btn")
            btn_dl.connect("clicked", self._ls_open_downloads)

            st_row.pack_start(self.lbl_ls_status, False, False, 0)
            st_row.pack_start(self.btn_ls_scan, False, False, 2)
            st_row.pack_end(btn_dl, False, False, 0)
            st_row.pack_end(self.btn_ls_open, False, False, 0)
            st_row.pack_end(self.lbl_ls_ip, False, False, 4)
            root.pack_start(st_row, False, False, 0)

            # Row 2: Live discovered LocalSend peers strip (click to choose recipient)
            peers_scroll = Gtk.ScrolledWindow()
            peers_scroll.set_policy(Gtk.PolicyType.AUTOMATIC, Gtk.PolicyType.NEVER)
            peers_scroll.set_size_request(-1, 30)
            self.ls_peers_box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=5)
            peers_scroll.add(self.ls_peers_box)
            root.pack_start(peers_scroll, False, False, 0)

            # Row 3: Direct Drag & Drop Zone + Progress Bar
            drop = Gtk.EventBox()
            drop_inner = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
            drop_inner.get_style_context().add_class("dropzone")
            self.lbl_ls_drop = Gtk.Label(label="󰑊  ARRASTRA ARCHIVOS PARA ENVIAR DIRECTO")
            self.lbl_ls_drop.get_style_context().add_class("track-title")
            self.lbl_ls_info = Gtk.Label(label="Envío nativo LocalSend v2 desde esta barra")
            self.lbl_ls_info.set_ellipsize(Pango.EllipsizeMode.END)
            self.lbl_ls_info.set_max_width_chars(52)
            self.lbl_ls_info.get_style_context().add_class("track-sub")
            drop_inner.pack_start(self.lbl_ls_drop, False, False, 0)
            drop_inner.pack_start(self.lbl_ls_info, False, False, 0)
            drop.add(drop_inner)

            targets = [Gtk.TargetEntry.new("text/uri-list", 0, 0)]
            drop.drag_dest_set(getattr(Gtk.DestDefaults, "ALL"), targets, Gdk.DragAction.COPY)
            drop.connect("drag-data-received", self._on_ls_drop)
            root.pack_start(drop, True, True, 0)

            self.ls_progress = Gtk.ProgressBar()
            self.ls_progress.set_fraction(0.0)
            root.pack_start(self.ls_progress, False, False, 0)

            # Row 4: Inline direct text input + Send + Clipboard + File Picker
            row_send = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
            self.entry_ls_text = Gtk.Entry()
            self.entry_ls_text.get_style_context().add_class("ls-entry")
            self.entry_ls_text.set_placeholder_text("Texto o #IP (ej. #45) + Enter...")
            self.entry_ls_text.connect("activate", lambda *_: self._ls_send_entry_text())

            btn_txt = Gtk.Button(label="󰒊")
            btn_txt.set_tooltip_text("Enviar texto escrito")
            btn_txt.get_style_context().add_class("accent-btn")
            btn_txt.connect("clicked", lambda *_: self._ls_send_entry_text())

            self.btn_ls_clip = Gtk.Button(label="󰅌 Clip")
            self.btn_ls_clip.set_tooltip_text("Enviar portapapeles directo al dispositivo seleccionado")
            self.btn_ls_clip.get_style_context().add_class("small-btn")
            self.btn_ls_clip.connect("clicked", self._ls_send_clipboard)

            self.btn_ls_pick = Gtk.Button(label="󰈔 Archivo")
            self.btn_ls_pick.set_tooltip_text("Elegir archivo(s) para enviar directo")
            self.btn_ls_pick.get_style_context().add_class("icon-btn")
            self.btn_ls_pick.connect("clicked", self._ls_pick_files)

            row_send.pack_start(self.entry_ls_text, True, True, 0)
            row_send.pack_start(btn_txt, False, False, 0)
            row_send.pack_start(self.btn_ls_clip, False, False, 0)
            row_send.pack_start(self.btn_ls_pick, False, False, 0)
            root.pack_start(row_send, False, False, 0)

            return root

        def _build_sys_tab(self) -> Any:
            root = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=7)
            root.get_style_context().add_class("section-pad")

            # Row 1: Live CPU / RAM / BAT sharp telemetry cards + segmented micro-bars
            metrics_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)

            def _make_metric(title: str, init_val: str) -> tuple[Any, Any]:
                box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
                box.get_style_context().add_class("sys-metric-box")
                top = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
                lbl_k = Gtk.Label(label=title)
                lbl_k.set_xalign(0)
                lbl_k.get_style_context().add_class("sys-metric-lbl")
                lbl_v = Gtk.Label(label=init_val)
                lbl_v.set_xalign(1)
                lbl_v.get_style_context().add_class("sys-metric-val")
                top.pack_start(lbl_k, False, False, 0)
                top.pack_end(lbl_v, False, False, 0)
                box.pack_start(top, False, False, 0)
                return box, lbl_v

            c_box, self.lbl_sys_cpu = _make_metric("CPU", "0%")
            m_box, self.lbl_sys_mem = _make_metric("RAM", "0/0G")
            b_box, self.lbl_sys_bat = _make_metric("BAT", "--")

            self.tel_cpu_canvas = Gtk.DrawingArea()
            self.tel_cpu_canvas.set_size_request(-1, 4)
            self.tel_cpu_canvas.connect("draw", lambda w, cr: self._draw_mini_meter(w, cr, "cpu"))
            c_box.pack_start(self.tel_cpu_canvas, False, False, 1)

            self.tel_mem_canvas = Gtk.DrawingArea()
            self.tel_mem_canvas.set_size_request(-1, 4)
            self.tel_mem_canvas.connect("draw", lambda w, cr: self._draw_mini_meter(w, cr, "mem"))
            m_box.pack_start(self.tel_mem_canvas, False, False, 1)

            self.tel_bat_canvas = Gtk.DrawingArea()
            self.tel_bat_canvas.set_size_request(-1, 4)
            self.tel_bat_canvas.connect("draw", lambda w, cr: self._draw_mini_meter(w, cr, "bat"))
            b_box.pack_start(self.tel_bat_canvas, False, False, 1)

            metrics_row.pack_start(c_box, True, True, 0)
            metrics_row.pack_start(m_box, True, True, 0)
            metrics_row.pack_start(b_box, True, True, 0)
            root.pack_start(metrics_row, False, False, 0)

            # Row 2: Compact Dual-Column Audio Volume & Screen Brightness Sliders
            hw_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)

            vol_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
            self.btn_sys_mute = Gtk.Button(label="󰕾")
            self.btn_sys_mute.get_style_context().add_class("icon-btn")
            self.btn_sys_mute.connect("clicked", self._on_sys_toggle_mute)
            self.scale_sys_vol = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0, 100, 1)
            self.scale_sys_vol.set_draw_value(False)
            self.scale_sys_vol.connect("value-changed", self._on_sys_vol_changed)
            self.lbl_sys_vol = Gtk.Label(label="0%")
            self.lbl_sys_vol.set_width_chars(4)
            self.lbl_sys_vol.set_xalign(1)
            self.lbl_sys_vol.get_style_context().add_class("time-lbl")
            vol_row.pack_start(self.btn_sys_mute, False, False, 0)
            vol_row.pack_start(self.scale_sys_vol, True, True, 0)
            vol_row.pack_start(self.lbl_sys_vol, False, False, 0)
            hw_row.pack_start(vol_row, True, True, 0)

            self.bright_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
            lbl_br_icon = Gtk.Label(label="󰃠")
            lbl_br_icon.get_style_context().add_class("icon-btn")
            self.scale_sys_bright = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 5, 100, 1)
            self.scale_sys_bright.set_draw_value(False)
            self.scale_sys_bright.connect("value-changed", self._on_sys_bright_changed)
            self.lbl_sys_bright = Gtk.Label(label="100%")
            self.lbl_sys_bright.set_width_chars(4)
            self.lbl_sys_bright.set_xalign(1)
            self.lbl_sys_bright.get_style_context().add_class("time-lbl")
            self.bright_row.pack_start(lbl_br_icon, False, False, 0)
            self.bright_row.pack_start(self.scale_sys_bright, True, True, 0)
            self.bright_row.pack_start(self.lbl_sys_bright, False, False, 0)
            hw_row.pack_start(self.bright_row, True, True, 0)

            root.pack_start(hw_row, False, False, 0)

            # Row 3: 1-Click Quick Developer & Desktop Actions
            tools_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=5)
            self.btn_sys_picker = Gtk.Button(label="󰈊 Color")
            self.btn_sys_picker.get_style_context().add_class("tool-btn")
            self.btn_sys_picker.connect("clicked", self._on_sys_color_picker)

            self.btn_sys_shot = Gtk.Button(label="󰄀 Captura")
            self.btn_sys_shot.get_style_context().add_class("tool-btn")
            self.btn_sys_shot.connect("clicked", self._on_sys_screenshot)

            self.btn_sys_caffeine = Gtk.Button(label="󰅶 Café")
            self.btn_sys_caffeine.get_style_context().add_class("tool-btn")
            self.btn_sys_caffeine.connect("clicked", self._on_sys_toggle_caffeine)

            self.btn_sys_settings = Gtk.Button(label="󰒓 Ajustes")
            self.btn_sys_settings.get_style_context().add_class("tool-btn")
            self.btn_sys_settings.connect("clicked", self._on_sys_open_settings)

            for b in (self.btn_sys_picker, self.btn_sys_shot, self.btn_sys_caffeine, self.btn_sys_settings):
                tools_row.pack_start(b, True, True, 0)
            root.pack_start(tools_row, False, False, 0)

            # Row 4: Quick Clipboard History (1-click restore via cliphist + wl-copy)
            clip_hdr_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
            self.lbl_clip_hdr = Gtk.Label(label="󰅌  Portapapeles reciente")
            self.lbl_clip_hdr.set_xalign(0)
            self.lbl_clip_hdr.get_style_context().add_class("lyrics-tag")
            btn_clip_ref = Gtk.Button(label="󰑐")
            btn_clip_ref.get_style_context().add_class("small-btn")
            btn_clip_ref.connect("clicked", lambda *_: self._refresh_sys_async())
            clip_hdr_row.pack_start(self.lbl_clip_hdr, True, True, 0)
            clip_hdr_row.pack_end(btn_clip_ref, False, False, 0)
            root.pack_start(clip_hdr_row, False, False, 0)

            self.clip_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
            root.pack_start(self.clip_box, False, False, 0)

            return root

        # ------------------------------------------------------------------
        # Expand / Collapse / Hover / Hyprland Auto-Hide
        # ------------------------------------------------------------------
        def _active_palette(self) -> dict[str, str]:
            if self.stack.get_visible_child_name() == "spotify" and self.spotify_palette is not None:
                return self.spotify_palette
            return self.palette

        # ------------------------------------------------------------------
        # Cairo Custom Renderers & 60fps Choreographed Motion (0% idle CPU)
        # ------------------------------------------------------------------
        def _draw_hover_bar(self, widget: Any, cr: Any) -> bool:
            w = max(1, widget.get_allocated_width())
            h = max(1, widget.get_allocated_height())
            pr, pg, pb = hex_to_rgb_floats(self.palette["primary"])
            tr, tg, tb = hex_to_rgb_floats(self.palette["teal"])

            # Base razor hairline
            cr.set_source_rgba(pr, pg, pb, 0.35)
            cr.rectangle(0, 0, w, 3)
            cr.fill()

            # Subtle live Pomodoro progress hairline even while collapsed
            if self.pomo_running and self.pomo_frac > 0.01:
                ar, ag, ab = (tr, tg, tb) if self.pomo_is_break else (pr, pg, pb)
                cr.set_source_rgba(ar, ag, ab, 0.85)
                cr.rectangle(0, 0, max(2.0, w * self.pomo_frac), 3)
                cr.fill()

            # Hover dwell laser charge sweep (center -> outward)
            if self.show_started_at > 0.0 and self.show_delay_cur > 0:
                raw = (time.monotonic() - self.show_started_at) / (self.show_delay_cur / 1000.0)
                frac = max(0.0, min(1.0, raw))
                eased = 1.0 - (1.0 - frac) * (1.0 - frac)
                fill_w = max(4.0, w * eased)
                x0 = (w - fill_w) / 2.0
                cr.set_source_rgba(pr, pg, pb, 1.0)
                cr.rectangle(x0, 0, fill_w, h)
                cr.fill()
                # Crisp 2px bright leading edge ticks
                fr, fg, fb = hex_to_rgb_floats(self.palette["fg"])
                cr.set_source_rgba(fr, fg, fb, 0.95)
                cr.rectangle(x0, 0, 2, h)
                cr.rectangle(max(0.0, x0 + fill_w - 2.0), 0, 2, h)
                cr.fill()
            return False

        def _draw_header_rail(self, widget: Any, cr: Any) -> bool:
            w = max(1, widget.get_allocated_width())
            h = max(1, widget.get_allocated_height())
            pal = self._active_palette()
            pr, pg, pb = hex_to_rgb_floats(pal["primary"])

            # Subtle 1px structural baseline
            cr.set_source_rgba(pr, pg, pb, 0.16)
            cr.rectangle(0, h - 1, w, 1)
            cr.fill()

            # Gliding active-tab indicator block
            if self.tab_ind_w > 1.0:
                cr.set_source_rgba(pr, pg, pb, 0.95)
                cr.rectangle(self.tab_ind_x, 0, self.tab_ind_w, h)
                cr.fill()

            # Hide-countdown drain overlay (center-draining laser when cursor leaves)
            if self.hide_started_at > 0.0 and self.hide_delay_cur > 0:
                elapsed = time.monotonic() - self.hide_started_at
                rem = max(0.0, min(1.0, 1.0 - elapsed / (self.hide_delay_cur / 1000.0)))
                bar_w = w * rem
                x0 = (w - bar_w) / 2.0
                er, eg, eb = hex_to_rgb_floats(self.palette["teal"])
                cr.set_source_rgba(er, eg, eb, 0.85)
                cr.rectangle(x0, 0, bar_w, h)
                cr.fill()
            return False

        def _draw_art_canvas(self, widget: Any, cr: Any) -> bool:
            w = max(1, widget.get_allocated_width())
            h = max(1, widget.get_allocated_height())
            pal = self._active_palette()
            br, bg_c, bb = hex_to_rgb_floats(pal["bg_alt"])
            cr.set_source_rgba(br, bg_c, bb, 1.0)
            cr.rectangle(0, 0, w, h)
            cr.fill()

            if self.art_curr_pix is not None:
                if self.art_prev_pix is not None and self.art_fade_alpha < 0.999:
                    px = (w - self.art_prev_pix.get_width()) / 2.0
                    py = (h - self.art_prev_pix.get_height()) / 2.0
                    Gdk.cairo_set_source_pixbuf(cr, self.art_prev_pix, px, py)
                    cr.paint_with_alpha(max(0.0, 1.0 - self.art_fade_alpha))
                cx = (w - self.art_curr_pix.get_width()) / 2.0
                cy = (h - self.art_curr_pix.get_height()) / 2.0
                Gdk.cairo_set_source_pixbuf(cr, self.art_curr_pix, cx, cy)
                cr.paint_with_alpha(max(0.0, min(1.0, self.art_fade_alpha)))
                return False

            # Crisp geometric terminal emblem when no cover art is active
            pr, pg, pb = hex_to_rgb_floats(pal["primary"])
            cr.set_source_rgba(pr, pg, pb, 0.18)
            cr.set_line_width(1.0)
            for step in (16, 28):
                cr.rectangle(step + 0.5, step + 0.5, w - 2 * step - 1, h - 2 * step - 1)
            cr.stroke()
            cr.set_source_rgba(pr, pg, pb, 0.75)
            cr.rectangle(w / 2.0 - 4, h / 2.0 - 4, 8, 8)
            cr.fill()
            return False

        def _draw_eq_canvas(self, widget: Any, cr: Any) -> bool:
            w = max(1, widget.get_allocated_width())
            h = max(1, widget.get_allocated_height())
            pal = self._active_palette()
            pr, pg, pb = hex_to_rgb_floats(pal["primary"])
            n_bars = len(self.eq_levels)
            bar_w = 3
            gap = 1
            total_w = n_bars * bar_w + (n_bars - 1) * gap
            x_start = max(0, (w - total_w) // 2)

            for i, lvl in enumerate(self.eq_levels):
                bx = x_start + i * (bar_w + gap)
                bh = max(2, int(round(lvl * (h - 2))))
                by = h - bh
                alpha = 0.92 if self.media.get("status") == "Playing" else 0.28
                cr.set_source_rgba(pr, pg, pb, alpha)
                cr.rectangle(bx, by, bar_w, bh)
                cr.fill()

                pk = self.eq_peaks[i]
                if pk > lvl + 0.06:
                    py = max(0, h - int(round(pk * (h - 2))) - 2)
                    cr.set_source_rgba(pr, pg, pb, 0.55)
                    cr.rectangle(bx, py, bar_w, 1)
                    cr.fill()
            return False

        def _draw_pomo_rail(self, widget: Any, cr: Any) -> bool:
            w = max(1, widget.get_allocated_width())
            h = max(1, widget.get_allocated_height())
            col_hex = self.palette["teal"] if self.pomo_is_break else self.palette["primary"]
            pr, pg, pb = hex_to_rgb_floats(col_hex)
            n_seg = 24
            gap = 2
            seg_w = max(2.0, (w - (n_seg - 1) * gap) / float(n_seg))
            active_n = int(self.pomo_frac * n_seg)
            sub_frac = (self.pomo_frac * n_seg) - active_n

            for i in range(n_seg):
                sx = i * (seg_w + gap)
                if i < active_n:
                    cr.set_source_rgba(pr, pg, pb, 0.92)
                elif i == active_n and self.pomo_running:
                    pulse = 0.45 + 0.50 * sub_frac
                    cr.set_source_rgba(pr, pg, pb, pulse)
                else:
                    cr.set_source_rgba(pr, pg, pb, 0.14)
                cr.rectangle(sx, 0, seg_w, h)
                cr.fill()
            return False

        def _draw_mini_meter(self, widget: Any, cr: Any, kind: str) -> bool:
            w = max(1, widget.get_allocated_width())
            h = max(1, widget.get_allocated_height())
            if kind == "cpu":
                pct = int(self.sys_tel.get("cpu_pct", 0))
            elif kind == "mem":
                pct = int(self.sys_tel.get("mem_pct", 0))
            else:
                pct = max(0, int(self.sys_tel.get("bat_pct", 0)))
            col_hex = self.palette["error"] if (kind != "bat" and pct >= 85) else self.palette["primary"]
            if kind == "bat" and 0 < pct <= 20 and not self.sys_tel.get("bat_charging"):
                col_hex = self.palette["error"]
            pr, pg, pb = hex_to_rgb_floats(col_hex)
            n_seg = 10
            gap = 2
            seg_w = max(2.0, (w - (n_seg - 1) * gap) / float(n_seg))
            lit = int(round((pct / 100.0) * n_seg))
            for i in range(n_seg):
                sx = i * (seg_w + gap)
                cr.set_source_rgba(pr, pg, pb, 0.90 if i < lit else 0.16)
                cr.rectangle(sx, 0, seg_w, h)
                cr.fill()
            return False

        def _schedule_tab_indicator_sync(self) -> None:
            GLib.idle_add(self._sync_tab_indicator_target)

        def _sync_tab_indicator_target(self) -> bool:
            tab_name = self.stack.get_visible_child_name() or "spotify"
            btn_map = {
                "spotify": self.btn_tab_spotify,
                "pomodoro": self.btn_tab_pomo,
                "localsend": self.btn_tab_ls,
                "sys": self.btn_tab_sys,
            }
            btn = btn_map.get(tab_name, self.btn_tab_spotify)
            alloc = btn.get_allocation()
            if alloc.width <= 2:
                return False
            coords = btn.translate_coordinates(self.outer, 0, 0)
            tx = float(coords[0]) if coords else float(alloc.x)
            tw = float(alloc.width)
            self.tab_target_x = tx
            self.tab_target_w = tw
            if self.tab_ind_w <= 2.0 or not self.expanded:
                self.tab_ind_x = tx
                self.tab_ind_w = tw
                self.rail_canvas.queue_draw()
                return False
            if not self.tab_anim_id:
                self.tab_anim_id = GLib.timeout_add(16, self._step_tab_indicator)
            return False

        def _step_tab_indicator(self) -> bool:
            dx = self.tab_target_x - self.tab_ind_x
            dw = self.tab_target_w - self.tab_ind_w
            if abs(dx) < 0.6 and abs(dw) < 0.6:
                self.tab_ind_x = self.tab_target_x
                self.tab_ind_w = self.tab_target_w
                self.rail_canvas.queue_draw()
                self.tab_anim_id = 0
                return False
            self.tab_ind_x += dx * 0.34
            self.tab_ind_w += dw * 0.34
            self.rail_canvas.queue_draw()
            return True

        def _ensure_eq_loop(self) -> None:
            should_run = (
                self.expanded
                and self.stack.get_visible_child_name() == "spotify"
                and self.media.get("active")
                and self.media.get("status") == "Playing"
            )
            if should_run and not self.eq_anim_id:
                self.eq_anim_id = GLib.timeout_add(42, self._step_eq_anim)

        def _step_eq_anim(self) -> bool:
            playing = (
                self.expanded
                and self.stack.get_visible_child_name() == "spotify"
                and self.media.get("active")
                and self.media.get("status") == "Playing"
            )
            if playing:
                self.eq_phase += 0.36
                t = self.eq_phase
                for i, cur_lvl in enumerate(self.eq_levels):
                    w1 = math.sin(t * (1.15 + i * 0.17) + i * 0.7)
                    w2 = math.cos(t * (1.85 - i * 0.09) + i * 1.3)
                    beat = 0.55 + 0.45 * abs(math.sin(t * 0.62))
                    center_bias = 1.0 - abs(i - 5.5) * 0.07
                    raw = ((w1 * 0.55 + w2 * 0.45) * 0.5 + 0.5) * beat * center_bias
                    target = max(0.14, min(1.0, raw * 1.15))
                    new_lvl = cur_lvl + (target - cur_lvl) * 0.52
                    self.eq_levels[i] = new_lvl
                    if new_lvl > self.eq_peaks[i]:
                        self.eq_peaks[i] = new_lvl
                    else:
                        self.eq_peaks[i] = max(0.0, self.eq_peaks[i] - 0.035)
                self.eq_canvas.queue_draw()
                return True

            # Decay smoothly to flat idle baseline, then stop timer completely (0% CPU)
            alive = False
            for i, cur_lvl in enumerate(self.eq_levels):
                nl = cur_lvl * 0.68
                npk = self.eq_peaks[i] * 0.65
                if nl > 0.03 or npk > 0.03:
                    self.eq_levels[i] = nl
                    self.eq_peaks[i] = npk
                    alive = True
                else:
                    self.eq_levels[i] = 0.0
                    self.eq_peaks[i] = 0.0
            self.eq_canvas.queue_draw()
            if not alive:
                self.eq_anim_id = 0
                return False
            return True

        def _start_art_crossfade(self, new_pix: Any) -> None:
            if self.art_fade_id:
                GLib.source_remove(self.art_fade_id)
                self.art_fade_id = 0
            if self.art_curr_pix is None or new_pix is None:
                self.art_prev_pix = None
                self.art_curr_pix = new_pix
                self.art_fade_alpha = 1.0
                self.art_canvas.queue_draw()
                return
            self.art_prev_pix = self.art_curr_pix
            self.art_curr_pix = new_pix
            self.art_fade_alpha = 0.08

            def _step():
                self.art_fade_alpha = min(1.0, self.art_fade_alpha + 0.14)
                self.art_canvas.queue_draw()
                if self.art_fade_alpha >= 1.0:
                    self.art_prev_pix = None
                    self.art_fade_id = 0
                    return False
                return True

            self.art_fade_id = GLib.timeout_add(18, _step)

        def _start_resize_follow(self, duration_ms: int = 210) -> None:
            if self.resize_follow_id:
                GLib.source_remove(self.resize_follow_id)
                self.resize_follow_id = 0
            end_at = time.monotonic() + (duration_ms / 1000.0)

            def _tick():
                if self.expanded and self.win.get_visible():
                    self.win.resize(self.cfg["width"], 1)
                if time.monotonic() >= end_at:
                    self.resize_follow_id = 0
                    return False
                return True

            self._resize_window()
            self.resize_follow_id = GLib.timeout_add(16, _tick)

        def _set_hover_pending(self, active: bool) -> None:
            for widget in (self.hover_strip, self.mini_box):
                ctx = widget.get_style_context()
                if active:
                    ctx.add_class("hover-pending")
                else:
                    ctx.remove_class("hover-pending")
            if active and not self.charge_anim_id:
                self.charge_anim_id = GLib.timeout_add(16, self._step_charge_anim)
            elif not active:
                if self.charge_anim_id:
                    GLib.source_remove(self.charge_anim_id)
                    self.charge_anim_id = 0
                self.show_started_at = 0.0
                self.hover_strip.queue_draw()

        def _step_charge_anim(self) -> bool:
            if self.show_started_at <= 0.0 or self.expanded:
                self.charge_anim_id = 0
                return False
            self.hover_strip.queue_draw()
            return True

        def _cancel_show_timer(self) -> None:
            if self.show_timer_id:
                GLib.source_remove(self.show_timer_id)
                self.show_timer_id = 0
            self._set_hover_pending(False)

        def _cancel_hide_timer(self) -> None:
            if self.hide_timer_id:
                GLib.source_remove(self.hide_timer_id)
                self.hide_timer_id = 0
            if self.drain_anim_id:
                GLib.source_remove(self.drain_anim_id)
                self.drain_anim_id = 0
            if self.hide_started_at > 0.0:
                self.hide_started_at = 0.0
                self.rail_canvas.queue_draw()

        def _step_drain_anim(self) -> bool:
            if self.hide_started_at <= 0.0 or not self.expanded:
                self.drain_anim_id = 0
                return False
            self.rail_canvas.queue_draw()
            return True

        def _schedule_show(self) -> None:
            if self.expanded or not self.cfg["hover_open"]:
                return
            if self.show_timer_id:
                return
            delay = int(self.cfg["show_delay_ms"])
            if delay <= 0:
                self.set_expanded(True)
                return
            self.show_started_at = time.monotonic()
            self.show_delay_cur = delay
            self._set_hover_pending(True)
            self.show_timer_id = GLib.timeout_add(delay, self._delayed_expand)

        def _delayed_expand(self) -> bool:
            self.show_timer_id = 0
            self._set_hover_pending(False)
            if self.hovering and not self.expanded and self.cfg["hover_open"]:
                self.set_expanded(True)
            return False

        def _schedule_hide(self) -> None:
            self._cancel_hide_timer()
            if (
                not self.expanded
                or not self.cfg["auto_hide_leave"]
                or self.pinned
                or self.modal_open
                or self.seeking
            ):
                return
            delay = int(self.cfg["hide_delay_ms"])
            self.hide_started_at = time.monotonic()
            self.hide_delay_cur = delay
            if not self.drain_anim_id:
                self.drain_anim_id = GLib.timeout_add(24, self._step_drain_anim)
            self.hide_timer_id = GLib.timeout_add(delay, self._delayed_collapse)

        def set_expanded(self, expand: bool) -> None:
            self._cancel_show_timer()
            self._cancel_hide_timer()
            if self.resize_follow_id:
                GLib.source_remove(self.resize_follow_id)
                self.resize_follow_id = 0
            self.expand_gen += 1
            gen = self.expand_gen
            self.expanded = expand
            target_w = int(self.cfg["width"])
            min_w = min(330, target_w)
            if expand:
                self.outer.set_size_request(min_w, -1)
                self.outer.set_opacity(0.35)
                self.mode_stack.set_visible_child_name("expanded")
                GtkLayerShell.set_keyboard_mode(self.win, GtkLayerShell.KeyboardMode.ON_DEMAND)
                self.win.resize(min_w, 1)
                t0 = time.monotonic()
                dur = 0.155

                def _expand_step():
                    if gen != self.expand_gen or not self.expanded:
                        return False
                    frac = min(1.0, (time.monotonic() - t0) / dur)
                    eased = 1.0 - (1.0 - frac) ** 3
                    cur_w = int(round(min_w + (target_w - min_w) * eased))
                    self.outer.set_size_request(cur_w, -1)
                    self.outer.set_opacity(0.35 + 0.65 * eased)
                    self.win.resize(cur_w, 1)
                    if frac >= 1.0:
                        self.outer.set_size_request(target_w, -1)
                        self.outer.set_opacity(1.0)
                        self._resize_window()
                        self._schedule_tab_indicator_sync()
                        self._request_lyric_resync()
                        return False
                    return True

                GLib.timeout_add(16, _expand_step)
                self._ensure_eq_loop()
                self._schedule_tab_indicator_sync()
                if self.stack.get_visible_child_name() == "sys":
                    self._refresh_sys_async()
            else:
                self.hovering = False
                self.pinned = False
                self.btn_pin.get_style_context().remove_class("pinned")
                GtkLayerShell.set_keyboard_mode(self.win, GtkLayerShell.KeyboardMode.NONE)
                t0 = time.monotonic()
                dur = 0.115

                def _collapse_step():
                    if gen != self.expand_gen or self.expanded:
                        return False
                    frac = min(1.0, (time.monotonic() - t0) / dur)
                    eased = frac * frac
                    cur_w = int(round(target_w - (target_w - min_w) * eased))
                    self.outer.set_size_request(cur_w, -1)
                    self.outer.set_opacity(max(0.2, 1.0 - 0.78 * eased))
                    self.win.resize(cur_w, 1)
                    if frac >= 1.0:
                        self.outer.set_size_request(target_w, -1)
                        self.mode_stack.set_visible_child_name("collapsed")
                        self.outer.set_opacity(1.0)
                        self.win.resize(1, 1)
                        self.hover_strip.queue_draw()
                        return False
                    return True

                GLib.timeout_add(16, _collapse_step)

        def _resize_window(self) -> None:
            if self.expanded and self.win.get_visible():
                self.win.resize(self.cfg["width"], 1)

        def on_enter(self, _w, ev) -> bool:
            if ev.mode == Gdk.CrossingMode.GRAB:
                return False
            self.hovering = True
            self._cancel_hide_timer()
            if not self.expanded and self.cfg["hover_open"]:
                self._schedule_show()
            return False

        def on_motion(self, _w, _ev) -> bool:
            if not self.hovering:
                self.hovering = True
                self._cancel_hide_timer()
                if not self.expanded and self.cfg["hover_open"]:
                    self._schedule_show()
            return False

        def on_leave(self, _w, ev) -> bool:
            # Ignore internal child transitions and active pointer grabs (clicking/dragging sliders)
            if ev.detail == Gdk.NotifyType.INFERIOR or ev.mode == Gdk.CrossingMode.GRAB:
                return False
            self.hovering = False
            self._cancel_show_timer()
            if self.expanded and self.cfg["auto_hide_leave"] and not self.pinned and not self.modal_open:
                self._schedule_hide()
            return False

        def _delayed_collapse(self) -> bool:
            self.hide_timer_id = 0
            if self.expanded and not self.hovering and not self.pinned and not self.modal_open and not self.seeking:
                self.set_expanded(False)
            return False

        def _toggle_pin(self, _btn) -> None:
            self.pinned = not self.pinned
            ctx = self.btn_pin.get_style_context()
            if self.pinned:
                ctx.add_class("pinned")
                self._cancel_hide_timer()
            else:
                ctx.remove_class("pinned")
                if not self.hovering:
                    self._schedule_hide()

        def _update_outer_theme_class(self) -> None:
            ctx = self.outer.get_style_context()
            if self.stack.get_visible_child_name() == "spotify" and self.spotify_palette is not None:
                ctx.add_class("island-spotify-active")
            else:
                ctx.remove_class("island-spotify-active")

        def switch_tab(self, tab_name: str, resize: bool = True, auto_scan: bool = True) -> None:
            self.stack.set_visible_child_name(tab_name)
            for btn, name in (
                (self.btn_tab_spotify, "spotify"),
                (self.btn_tab_pomo, "pomodoro"),
                (self.btn_tab_ls, "localsend"),
                (self.btn_tab_sys, "sys"),
            ):
                ctx = btn.get_style_context()
                if name == tab_name:
                    ctx.add_class("active")
                else:
                    ctx.remove_class("active")
            self._update_outer_theme_class()
            self._schedule_tab_indicator_sync()
            self._ensure_eq_loop()
            if auto_scan and tab_name == "localsend" and not self.ls_peers and not self.ls_scanning:
                self._ls_scan_devices()
            if tab_name == "spotify":
                self._request_lyric_resync()
            elif tab_name == "sys" and auto_scan:
                self._refresh_sys_async()
            if resize:
                self._start_resize_follow(190)

        def handle_toggle_signal(self) -> bool:
            req_tab = None
            if CMD_FILE.is_file():
                try:
                    raw = CMD_FILE.read_text(encoding="utf-8").strip()
                    CMD_FILE.unlink(missing_ok=True)
                    if raw in ("spotify", "pomodoro", "localsend", "sys"):
                        req_tab = raw
                except Exception:
                    pass
            if req_tab:
                if self.expanded and self.stack.get_visible_child_name() == req_tab:
                    self.set_expanded(False)
                else:
                    self.switch_tab(req_tab, resize=False)
                    self.set_expanded(True)
            else:
                self.set_expanded(not self.expanded)
            return True

        def handle_reload_signal(self) -> bool:
            self.cfg = load_island_config()
            self.lang = load_lang()
            self.palette = load_palette()
            self._apply_css()
            self._apply_language()
            self.outer.set_size_request(self.cfg["width"], -1)
            self.lyrics_scroll.set_size_request(-1, self.cfg["lyrics_height"])
            self.collapsed_stack.set_visible_child_name(self.cfg["collapsed_style"])
            GtkLayerShell.set_margin(self.win, GtkLayerShell.Edge.TOP, self.cfg["margin_top"])
            self.lyrics_visible = bool(self.cfg["show_lyrics"])
            self.lyrics_scroll.set_size_request(-1, self.cfg["lyrics_height"])
            self.lyrics_wrap.set_visible(self.lyrics_visible)
            self._schedule_tab_indicator_sync()
            self._resize_window()
            return True

        def on_key_press(self, _w, ev) -> bool:
            if ev.keyval == Gdk.KEY_Escape:
                self.set_expanded(False)
                return True
            # Don't intercept typing keys when the user is entering text in LocalSend
            if self.entry_ls_text.has_focus():
                return False
            if ev.keyval == Gdk.KEY_q:
                self.set_expanded(False)
                return True
            if ev.keyval in (Gdk.KEY_Tab, Gdk.KEY_ISO_Left_Tab):
                order = ["spotify", "pomodoro", "localsend", "sys"]
                cur = self.stack.get_visible_child_name() or "spotify"
                idx = order.index(cur) if cur in order else 0
                step = -1 if (ev.state & Gdk.ModifierType.SHIFT_MASK) else 1
                self.switch_tab(order[(idx + step) % len(order)])
                return True
            if ev.keyval == Gdk.KEY_1:
                self.switch_tab("spotify")
                return True
            if ev.keyval == Gdk.KEY_2:
                self.switch_tab("pomodoro")
                return True
            if ev.keyval == Gdk.KEY_3:
                self.switch_tab("localsend")
                return True
            if ev.keyval == Gdk.KEY_4:
                self.switch_tab("sys")
                return True
            return False

        # ------------------------------------------------------------------
        # Async Actions (never block GTK main loop)
        # ------------------------------------------------------------------
        def _set_placeholder_art(self) -> None:
            self._start_art_crossfade(None)

        def _media_action(self, action: str) -> None:
            player = self.media.get("player_raw")
            def _run():
                try:
                    p = player or pick_active_player()
                    if p:
                        playerctl_cmd([action], p)
                        st = get_media_state()
                        GLib.idle_add(self._apply_polled_data, st, self.ls_running)
                except Exception:
                    pass
            threading.Thread(target=_run, daemon=True).start()

        def _open_spotify(self, _btn) -> None:
            if not self.pinned:
                self.set_expanded(False)

            def _run():
                try:
                    if shutil.which("hyprctl"):
                        subprocess.Popen(
                            ["hyprctl", "dispatch", 'hl.dsp.workspace.toggle_special("spotify")'],
                            stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL,
                        )
                    elif shutil.which("spotify"):
                        subprocess.Popen(
                            ["spotify"],
                            stdin=subprocess.DEVNULL,
                            stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL,
                            start_new_session=True,
                        )
                except Exception:
                    pass
            threading.Thread(target=_run, daemon=True).start()

        def _on_seek_start(self, _w, _ev) -> bool:
            self.seeking = True
            return False

        def _on_seek_end(self, _w, _ev) -> bool:
            self.seeking = False
            player = self.media.get("player_raw")
            if player and self.media["length"] > 0:
                target_sec = self.scale_pos.get_value()
                self.media["position"] = target_sec
                self.media["polled_at"] = time.monotonic()
                threading.Thread(
                    target=lambda: playerctl_cmd(["position", f"{target_sec:.1f}"], player),
                    daemon=True,
                ).start()
            if not self.hovering:
                self._schedule_hide()
            self.manual_scroll_until = 0.0
            self._request_lyric_resync()
            return False

        def _toggle_lyrics(self, _btn) -> None:
            self.lyrics_visible = not self.lyrics_visible
            self.btn_lyrics_toggle.set_label(
                self.t("󰄬 Letras", "󰄬 Lyrics") if self.lyrics_visible else self.t("󰄬 +Letras", "󰄬 +Lyrics")
            )
            full_h = int(self.cfg["lyrics_height"])
            t0 = time.monotonic()
            dur = 0.145
            opening = self.lyrics_visible
            if opening:
                self.lyrics_scroll.set_size_request(-1, 6)
                self.lyrics_wrap.set_visible(True)

            def _lyr_step():
                if self.lyrics_visible != opening:
                    return False
                frac = min(1.0, (time.monotonic() - t0) / dur)
                eased = 1.0 - (1.0 - frac) ** 3 if opening else (1.0 - frac * frac)
                cur_h = max(4, int(round(full_h * eased)))
                self.lyrics_scroll.set_size_request(-1, cur_h)
                self._resize_window()
                if frac >= 1.0:
                    if opening:
                        self.lyrics_scroll.set_size_request(-1, full_h)
                        self._request_lyric_resync()
                    else:
                        self.lyrics_wrap.set_visible(False)
                        self.lyrics_scroll.set_size_request(-1, full_h)
                    self._resize_window()
                    return False
                return True

            GLib.timeout_add(16, _lyr_step)

        # ------------------------------------------------------------------
        # Quick System & Dev HUD Actions (Sys Tab)
        # ------------------------------------------------------------------
        def _refresh_sys_async(self) -> None:
            def _worker():
                hw = get_audio_brightness_state()
                clips = get_cliphist_recent(3)
                GLib.idle_add(self._apply_sys_data, hw, clips)
            threading.Thread(target=_worker, daemon=True).start()

        def _apply_sys_data(self, hw: dict[str, Any], clips: list[tuple[str, str]]) -> bool:
            self.sys_hw = hw
            self.clip_items = clips
            self.updating_hw_sliders = True
            try:
                vol = int(hw.get("vol", 0))
                muted = bool(hw.get("muted", False))
                self.btn_sys_mute.set_label("󰝟" if muted else "󰕾")
                self.scale_sys_vol.set_value(max(0, min(100, vol)))
                self.lbl_sys_vol.set_text("MUTE" if muted else f"{vol}%")

                br = int(hw.get("bright", -1))
                if br >= 0:
                    self.bright_row.set_visible(True)
                    self.scale_sys_bright.set_value(max(5, min(100, br)))
                    self.lbl_sys_bright.set_text(f"{br}%")
                else:
                    self.bright_row.set_visible(False)
            finally:
                self.updating_hw_sliders = False
            self._render_clip_items()
            return False

        def _render_clip_items(self) -> None:
            for child in self.clip_box.get_children():
                self.clip_box.remove(child)
            if not self.clip_items:
                lbl = Gtk.Label(label=self.t("Portapapeles vacío", "Clipboard empty"))
                lbl.set_xalign(0)
                lbl.get_style_context().add_class("track-sub")
                self.clip_box.pack_start(lbl, False, False, 2)
                self.clip_box.show_all()
                return
            for cid, preview in self.clip_items:
                clean_p = " ".join(preview.split())
                btn = Gtk.Button()
                btn.get_style_context().add_class("clip-btn")
                lbl = Gtk.Label(label=clean_p)
                lbl.set_xalign(0)
                lbl.set_ellipsize(Pango.EllipsizeMode.END)
                lbl.set_max_width_chars(56)
                btn.add(lbl)
                btn.connect("clicked", lambda b, item_id=cid: self._on_clip_restore(b, item_id))
                self.clip_box.pack_start(btn, False, False, 0)
            self.clip_box.show_all()

        def _on_clip_restore(self, btn: Any, item_id: str) -> None:
            child = btn.get_child()
            old_txt = child.get_text() if child else ""
            if child:
                child.set_text(self.t("✓ Copiado al portapapeles", "✓ Copied to clipboard"))

            def _restore_lbl():
                if child and child.get_realized():
                    child.set_text(old_txt)
                return False

            GLib.timeout_add(900, _restore_lbl)

            def _worker():
                try:
                    dec = subprocess.run(
                        ["cliphist", "decode", item_id],
                        capture_output=True, timeout=1.0, check=False,
                    )
                    if dec.returncode == 0 and shutil.which("wl-copy"):
                        subprocess.run(["wl-copy"], input=dec.stdout, timeout=1.0, check=False)
                except Exception:
                    pass
            threading.Thread(target=_worker, daemon=True).start()

        def _on_sys_toggle_mute(self, _btn) -> None:
            def _worker():
                if shutil.which("wpctl"):
                    subprocess.run(["wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"], check=False)
                hw = get_audio_brightness_state()
                GLib.idle_add(self._apply_sys_data, hw, self.clip_items)
            threading.Thread(target=_worker, daemon=True).start()

        def _on_sys_vol_changed(self, scale: Any) -> None:
            if self.updating_hw_sliders:
                return
            val = int(round(scale.get_value()))
            self.lbl_sys_vol.set_text(f"{val}%")
            if self.vol_debounce_id:
                GLib.source_remove(self.vol_debounce_id)

            def _apply():
                self.vol_debounce_id = 0
                threading.Thread(
                    target=lambda: subprocess.run(
                        ["wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", f"{val}%"],
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False,
                    ),
                    daemon=True,
                ).start()
                return False

            self.vol_debounce_id = GLib.timeout_add(45, _apply)

        def _on_sys_bright_changed(self, scale: Any) -> None:
            if self.updating_hw_sliders:
                return
            val = max(5, int(round(scale.get_value())))
            self.lbl_sys_bright.set_text(f"{val}%")
            if self.bright_debounce_id:
                GLib.source_remove(self.bright_debounce_id)

            def _apply():
                self.bright_debounce_id = 0
                threading.Thread(
                    target=lambda: subprocess.run(
                        ["brightnessctl", "set", f"{val}%"],
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False,
                    ),
                    daemon=True,
                ).start()
                return False

            self.bright_debounce_id = GLib.timeout_add(45, _apply)

        def _on_sys_color_picker(self, _btn) -> None:
            self.set_expanded(False)

            def _worker():
                time.sleep(0.22)
                if shutil.which("hyprpicker"):
                    res = subprocess.run(
                        ["hyprpicker", "-a"],
                        capture_output=True, text=True, timeout=30.0, check=False,
                    )
                    picked = res.stdout.strip()
                    if picked and shutil.which("notify-send"):
                        subprocess.Popen(
                            ["notify-send", "-u", "low", "Color Picker", picked],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                        )
            threading.Thread(target=_worker, daemon=True).start()

        def _on_sys_screenshot(self, _btn) -> None:
            self.set_expanded(False)

            def _worker():
                time.sleep(0.22)
                if shutil.which("grim") and shutil.which("slurp") and shutil.which("wl-copy"):
                    subprocess.run(
                        'grim -g "$(slurp)" - | wl-copy',
                        shell=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False,
                    )
            threading.Thread(target=_worker, daemon=True).start()

        def _on_sys_toggle_caffeine(self, _btn) -> None:
            ctx = self.btn_sys_caffeine.get_style_context()
            if self.caffeine_proc is not None and self.caffeine_proc.poll() is None:
                try:
                    self.caffeine_proc.terminate()
                except Exception:
                    pass
                self.caffeine_proc = None
                ctx.remove_class("active")
                return
            if shutil.which("systemd-inhibit"):
                try:
                    self.caffeine_proc = subprocess.Popen(
                        [
                            "systemd-inhibit",
                            "--what=idle:sleep",
                            "--who=HyprIsland",
                            "--why=Modo Cafe activo",
                            "sleep",
                            "infinity",
                        ],
                        stdin=subprocess.DEVNULL,
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                    )
                    ctx.add_class("active")
                except Exception:
                    self.caffeine_proc = None

        def _on_sys_open_settings(self, _btn) -> None:
            if not self.pinned:
                self.set_expanded(False)
            settings_py = SCRIPTS_DIR / "dotfiles-settings.py"
            if shutil.which("kitty") and settings_py.is_file():
                subprocess.Popen(
                    ["kitty", "--class", "dotfiles-settings", "-e", str(settings_py)],
                    stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL, start_new_session=True,
                )

        def _force_reload_lyrics(self, _btn) -> None:
            if not self.media["active"]:
                return
            self.lbl_lyrics_tag.set_text(self.t("󰄬  RECARGANDO LETRAS...", "󰄬  RELOADING LYRICS..."))
            self._set_lyrics_message(self.t("Recargando letras...", "Reloading lyrics..."))
            self._load_track_assets_async(
                self.current_track_key, self.media["artist"], self.media["title"],
                self.media["album"], self.media["length"], "", force_lyrics=True,
            )

        def _ls_selected_peer(self) -> dict | None:
            if not self.ls_peers:
                return None
            for peer in self.ls_peers:
                if peer["ip"] == self.ls_selected_ip:
                    return peer
            self.ls_selected_ip = self.ls_peers[0]["ip"]
            return self.ls_peers[0]

        def _ls_select_peer(self, ip: str) -> None:
            self.ls_selected_ip = ip
            self._render_ls_peers()
            peer = self._ls_selected_peer()
            if peer:
                self.lbl_ls_info.set_text(
                    self.t(f"Destino: {peer['alias']} ({peer['ip']})", f"Target: {peer['alias']} ({peer['ip']})")
                )

        def _render_ls_peers(self) -> None:
            for child in self.ls_peers_box.get_children():
                self.ls_peers_box.remove(child)
            if not self.ls_peers:
                msg = (
                    self.t("Escaneando red LAN...", "Scanning LAN...")
                    if self.ls_scanning
                    else self.t("Abre LocalSend en tu celular/PC y pulsa Escanear", "Open LocalSend on phone/PC and click Scan")
                )
                lbl = Gtk.Label(label=msg)
                lbl.get_style_context().add_class("track-sub")
                self.ls_peers_box.pack_start(lbl, False, False, 2)
                self.ls_peers_box.show_all()
                return

            sel = self._ls_selected_peer()
            sel_ip = sel["ip"] if sel else None
            for peer in self.ls_peers:
                dtype = peer.get("deviceType", "")
                icon = "󰄜" if dtype == "mobile" else ("󰓷" if dtype == "headless" else "󰌢")
                short_ip = "." + peer["ip"].split(".")[-1]
                btn = Gtk.Button(label=f"{icon} {peer['alias']} ({short_ip})")
                ctx = btn.get_style_context()
                ctx.add_class("peer-btn")
                if peer["ip"] == sel_ip:
                    ctx.add_class("selected")
                btn.connect("clicked", lambda _b, ip=peer["ip"]: self._ls_select_peer(ip))
                self.ls_peers_box.pack_start(btn, False, False, 0)
            self.ls_peers_box.show_all()

        def _on_ls_peer_found(self, peer: dict) -> bool:
            """Insert or update a discovered LocalSend device immediately in the UI."""
            updated = False
            for i, existing in enumerate(self.ls_peers):
                if existing["ip"] == peer["ip"]:
                    self.ls_peers[i] = peer
                    updated = True
                    break
            if not updated:
                self.ls_peers.append(peer)
                self.ls_peers.sort(key=lambda d: (d["alias"].lower(), d["ip"]))
            if not self.ls_selected_ip:
                self.ls_selected_ip = peer["ip"]
            self._render_ls_peers()
            sel = self._ls_selected_peer()
            if sel and not self.ls_sending:
                self.lbl_ls_info.set_text(
                    self.t(
                        f"{len(self.ls_peers)} en red · Destino: {sel['alias']} ({sel['ip']})",
                        f"{len(self.ls_peers)} online · Target: {sel['alias']} ({sel['ip']})",
                    )
                )
            return False

        def _ls_scan_devices(self) -> None:
            if not LS_PROTO or self.ls_scanning:
                return
            self.ls_scanning = True
            self.lbl_ls_info.set_text(self.t("Buscando dispositivos LocalSend en la red...", "Scanning LAN for LocalSend devices..."))
            self._render_ls_peers()

            def _worker():
                found: list[dict] = []
                try:
                    found = LS_PROTO.discover_devices(
                        on_found=lambda p: GLib.idle_add(self._on_ls_peer_found, p),
                    )
                except Exception:
                    found = []
                GLib.idle_add(self._on_ls_scan_done, found)

            threading.Thread(target=_worker, daemon=True).start()

        def _on_ls_scan_done(self, found: list[dict]) -> bool:
            self.ls_scanning = False
            # Merge with any peers received via passive multicast during the scan
            by_ip = {p["ip"]: p for p in self.ls_peers}
            for p in found:
                by_ip[p["ip"]] = p
            self.ls_peers = sorted(by_ip.values(), key=lambda d: (d["alias"].lower(), d["ip"]))
            if self.ls_peers and not any(p["ip"] == self.ls_selected_ip for p in self.ls_peers):
                self.ls_selected_ip = self.ls_peers[0]["ip"]
            self._render_ls_peers()
            peer = self._ls_selected_peer()
            if self.ls_peers and peer:
                self.lbl_ls_info.set_text(
                    self.t(
                        f"{len(self.ls_peers)} encontrado(s) · Destino: {peer['alias']}",
                        f"{len(self.ls_peers)} found · Target: {peer['alias']}",
                    )
                )
            else:
                self.lbl_ls_info.set_text(
                    self.t(
                        "Sin dispositivos · abre LocalSend en tu móvil o escribe su #IP abajo",
                        "No devices · open LocalSend on phone or enter its #IP below",
                    )
                )
            return False

        def _ls_send_files_direct(self, files: list[str]) -> None:
            peer = self._ls_selected_peer()
            if not peer or not LS_PROTO:
                # Fallback to LocalSend GUI if no peer is selected yet
                launch_localsend(files)
                self.lbl_ls_info.set_text(
                    self.t(
                        f"Sin destino seleccionado · abierto en app LocalSend ({len(files)})",
                        f"No peer selected · opened in LocalSend app ({len(files)})",
                    )
                )
                return

            if self.ls_sending:
                return
            self.ls_sending = True
            self.ls_progress.set_fraction(0.05)
            self.lbl_ls_info.set_text(
                self.t(f"Enviando a {peer['alias']} (acepta en el dispositivo)...", f"Sending to {peer['alias']} (accept on device)...")
            )

            def _on_prog(frac: float, fname: str):
                def _ui():
                    self.ls_progress.set_fraction(max(0.05, min(1.0, frac)))
                    if fname:
                        pct = int(max(0.0, min(1.0, frac)) * 100)
                        self.lbl_ls_info.set_text(f"{fname} ({pct}%)")
                    return False
                GLib.idle_add(_ui)

            def _worker():
                ok, msg = False, self.t("Error al enviar", "Send error")
                try:
                    ok, msg = LS_PROTO.send_files(peer, files, on_progress=_on_prog, lang=self.lang)
                except Exception as exc:
                    ok, msg = False, str(exc)
                def _done():
                    self.ls_sending = False
                    self.ls_progress.set_fraction(1.0 if ok else 0.0)
                    self.lbl_ls_info.set_text(msg)
                    if shutil.which("notify-send"):
                        subprocess.Popen(["notify-send", "-u", "low", "-a", "LocalSend", "LocalSend", msg],
                                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                    return False
                GLib.idle_add(_done)

            threading.Thread(target=_worker, daemon=True).start()

        def _ls_send_text_direct(self, text: str) -> None:
            peer = self._ls_selected_peer()
            if not peer or not LS_PROTO:
                self.lbl_ls_info.set_text(
                    self.t("Primero escanea y selecciona un dispositivo destino", "Scan and select a target device first")
                )
                return
            if self.ls_sending:
                return
            self.ls_sending = True
            self.ls_progress.set_fraction(0.25)
            self.lbl_ls_info.set_text(
                self.t(f"Enviando texto a {peer['alias']}...", f"Sending text to {peer['alias']}...")
            )

            def _worker():
                ok, msg = False, self.t("Error al enviar texto", "Text send error")
                try:
                    ok, msg = LS_PROTO.send_text(peer, text, lang=self.lang)
                except Exception as exc:
                    ok, msg = False, str(exc)
                def _done():
                    self.ls_sending = False
                    self.ls_progress.set_fraction(1.0 if ok else 0.0)
                    self.lbl_ls_info.set_text(msg)
                    if ok:
                        self.entry_ls_text.set_text("")
                    return False
                GLib.idle_add(_done)

            threading.Thread(target=_worker, daemon=True).start()

        def _ls_send_entry_text(self) -> None:
            txt = self.entry_ls_text.get_text().strip()
            if not txt:
                return
            # Support LocalSend's `#45` or full `192.168.1.45` quick-connect directly in the entry!
            if LS_PROTO and (txt.startswith("#") or re.fullmatch(r"\d{1,3}(?:\.\d{1,3}){3}", txt)):
                target_ip = LS_PROTO.resolve_ip_or_hashtag(txt)
                if target_ip:
                    self.lbl_ls_info.set_text(self.t(f"Conectando a {target_ip}...", f"Connecting to {target_ip}..."))
                    def _probe():
                        peer = None
                        try:
                            peer = LS_PROTO.probe_peer(target_ip, tcp_timeout=1.5)
                        except Exception:
                            peer = None
                        def _done():
                            if peer:
                                self.ls_selected_ip = peer["ip"]
                                self._on_ls_peer_found(peer)
                                self.entry_ls_text.set_text("")
                            else:
                                self.lbl_ls_info.set_text(
                                    self.t(
                                        f"No responde LocalSend en {target_ip}:53317",
                                        f"No LocalSend response at {target_ip}:53317",
                                    )
                                )
                            return False
                        GLib.idle_add(_done)
                    threading.Thread(target=_probe, daemon=True).start()
                    return
            self._ls_send_text_direct(txt)

        def _on_ls_drop(self, _w, _ctx, _x, _y, sel_data, _info, _time) -> None:
            try:
                uris = sel_data.get_uris() or []
                files = [
                    urllib.parse.unquote(u[7:])
                    for u in uris
                    if isinstance(u, str) and u.startswith("file://") and os.path.exists(urllib.parse.unquote(u[7:]))
                ]
                if files:
                    self._ls_send_files_direct(files)
            except Exception:
                pass

        def _ls_launch(self) -> None:
            launch_localsend()
            self.lbl_ls_info.set_text(self.t("App LocalSend abierta debajo de esta capa", "LocalSend app opened below this layer"))

        def _ls_pick_files(self, _btn) -> None:
            # Non-modal file chooser so Layer-Shell NEVER deadlocks
            try:
                self.modal_open = True
                dlg = Gtk.FileChooserDialog(
                    title=self.t("Seleccionar archivos para LocalSend", "Select files for LocalSend"),
                    action=Gtk.FileChooserAction.OPEN,
                )
                dlg.add_buttons(Gtk.STOCK_CANCEL, Gtk.ResponseType.CANCEL, self.t("Enviar", "Send"), Gtk.ResponseType.OK)
                dlg.set_select_multiple(True)

                def _on_resp(d, resp):
                    files = d.get_filenames() if resp == Gtk.ResponseType.OK else []
                    d.destroy()
                    self.modal_open = False
                    if files:
                        self._ls_send_files_direct(files)

                def _on_destroy(_d):
                    self.modal_open = False

                dlg.connect("response", _on_resp)
                dlg.connect("destroy", _on_destroy)
                dlg.show_all()
            except Exception:
                self.modal_open = False

        def _ls_send_clipboard(self, _btn) -> None:
            def _run():
                try:
                    res = subprocess.run(
                        ["wl-paste", "--no-newline"],
                        capture_output=True,
                        text=True,
                        timeout=1.0,
                        check=False,
                    )
                    txt = res.stdout.strip() if res.returncode == 0 else ""
                except Exception:
                    txt = ""
                if not txt:
                    GLib.idle_add(
                        self.lbl_ls_info.set_text,
                        self.t("Portapapeles vacío o sin texto", "Clipboard is empty or not text"),
                    )
                    return
                GLib.idle_add(self._ls_send_text_direct, txt)
            threading.Thread(target=_run, daemon=True).start()

        def _ls_open_downloads(self, _btn) -> None:
            dl = os.path.expanduser("~/Downloads")
            os.makedirs(dl, exist_ok=True)
            opener = shutil.which("thunar") or shutil.which("xdg-open")
            if opener:
                subprocess.Popen([opener, dl], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)

        # ------------------------------------------------------------------
        # Upgraded Synced Lyrics + Smooth Animated Center Scroll
        # ------------------------------------------------------------------
        def _on_manual_lyrics_scroll(self, _w, _ev) -> bool:
            self.manual_scroll_until = time.monotonic() + 3.0
            if self.scroll_anim_id:
                GLib.source_remove(self.scroll_anim_id)
                self.scroll_anim_id = 0
            return False

        def _smooth_scroll_to(self, target_y: float) -> None:
            if time.monotonic() < self.manual_scroll_until:
                return
            vadj = self.lyrics_scroll.get_vadjustment()
            if not vadj:
                return
            max_y = max(0.0, vadj.get_upper() - vadj.get_page_size())
            self.scroll_target = max(0.0, min(target_y, max_y))
            if self.scroll_anim_id:
                return

            def _step():
                cur = vadj.get_value()
                diff = self.scroll_target - cur
                if abs(diff) < 1.2:
                    vadj.set_value(self.scroll_target)
                    self.scroll_anim_id = 0
                    return False
                vadj.set_value(cur + diff * 0.28)
                return True

            self.scroll_anim_id = GLib.timeout_add(16, _step)

        def _current_playback_pos(self) -> float:
            st = self.media
            pos = float(st.get("position") or 0.0)
            length = float(st.get("length") or 0.0)
            if st.get("active") and st.get("status") == "Playing":
                pos += max(0.0, time.monotonic() - float(st.get("polled_at") or time.monotonic()))
                if math.isfinite(length) and length > 0.5:
                    pos = min(pos, length)
            return max(0.0, pos)

        def _request_lyric_resync(self) -> None:
            if self.synced_lines and self.lyric_widgets:
                self.lyric_scroll_pending = True
                GLib.idle_add(self._try_scroll_to_active_lyric)

        def _try_scroll_to_active_lyric(self) -> bool:
            if not self.lyric_scroll_pending or not self.expanded or not self.lyrics_visible:
                return False
            if self.stack.get_visible_child_name() != "spotify":
                return False
            idx = self.active_lyric_idx
            if idx < 0 or idx >= len(self.lyric_widgets):
                return False
            btn, _ = self.lyric_widgets[idx]
            if not btn.get_realized() or not self.lyrics_vbox.get_realized():
                return False
            vadj = self.lyrics_scroll.get_vadjustment()
            if not vadj or vadj.get_page_size() <= 10.0:
                return False
            btn_h = btn.get_allocated_height()
            coords = btn.translate_coordinates(self.lyrics_vbox, 0, 0)
            if not coords or btn_h <= 4:
                return False
            # Wait until GTK actually allocates child positions inside lyrics_vbox
            if idx > 0 and (coords[1] <= 0 or vadj.get_upper() <= vadj.get_page_size()):
                return False
            target = coords[1] - (vadj.get_page_size() / 2.0) + (btn_h / 2.0)
            self._smooth_scroll_to(target)
            self.lyric_scroll_pending = False
            return False

        def _clear_lyrics_box(self) -> None:
            for child in self.lyrics_vbox.get_children():
                self.lyrics_vbox.remove(child)
            self.lyric_widgets = []
            self.active_lyric_idx = -1
            self.lyric_scroll_pending = False
            self.lyrics_source = ""

        def _set_lyrics_message(self, msg: str) -> None:
            self._clear_lyrics_box()
            lbl = Gtk.Label(label=msg)
            lbl.set_line_wrap(True)
            lbl.set_justify(Gtk.Justification.CENTER)
            lbl.get_style_context().add_class("lyric-next")
            self.lyrics_vbox.pack_start(lbl, True, True, 18)
            self.lyrics_vbox.show_all()

        def _apply_lyrics_result(self, track_key: str, data: dict) -> bool:
            if track_key != self.current_track_key:
                return False
            self._clear_lyrics_box()
            self.synced_lines = data.get("synced", [])

            if data.get("instrumental"):
                self.lbl_lyrics_tag.set_text("󰎈  Instrumental")
                self._set_lyrics_message(self.t("Pista instrumental", "Instrumental track"))
                return False

            if self.synced_lines:
                src = str(data.get("source") or "")
                self.lyrics_source = src
                src_tag = f" ({src})" if src else ""
                self.lbl_lyrics_tag.set_text(
                    self.t(
                        f"󰄬  Letras sincronizadas{src_tag}",
                        f"󰄬  Synced lyrics{src_tag}",
                    )
                )
                # Top & bottom spacer so first/last lyrics can center gracefully
                top_sp = Gtk.Box()
                top_sp.set_size_request(-1, 24)
                self.lyrics_vbox.pack_start(top_sp, False, False, 0)

                for ts, line_txt in self.synced_lines:
                    btn = Gtk.Button()
                    btn.get_style_context().add_class("lyric-btn")
                    lbl = Gtk.Label(label=line_txt)
                    lbl.set_line_wrap(True)
                    lbl.set_xalign(0.0)
                    lbl.set_max_width_chars(52)
                    lbl.get_style_context().add_class("lyric-next")
                    btn.add(lbl)
                    btn.connect("clicked", lambda _b, t=ts: self._seek_to(t))
                    self.lyrics_vbox.pack_start(btn, False, False, 0)
                    self.lyric_widgets.append((btn, lbl))

                bot_sp = Gtk.Box()
                bot_sp.set_size_request(-1, 36)
                self.lyrics_vbox.pack_start(bot_sp, False, False, 0)
                self.lyrics_vbox.show_all()
                self._sync_lyric_highlight(self._current_playback_pos())
                self._request_lyric_resync()
                return False

            plain = data.get("plain", "").strip()
            if plain:
                self.lbl_lyrics_tag.set_text(self.t("󰄬  Letras", "󰄬  Lyrics"))
                lbl = Gtk.Label(label=plain)
                lbl.set_line_wrap(True)
                lbl.set_xalign(0.0)
                lbl.set_max_width_chars(54)
                lbl.get_style_context().add_class("lyric-next")
                self.lyrics_vbox.pack_start(lbl, False, False, 6)
                self.lyrics_vbox.show_all()
                return False

            err = data.get("error", "")
            self.lbl_lyrics_tag.set_text(self.t("󰄬  Letras", "󰄬  Lyrics"))
            if err == "ssl":
                self._set_lyrics_message(self.t(
                    "Red/Firewall bloqueó los servidores de letras (certificado SSL)",
                    "Network/Firewall blocked lyrics servers (SSL certificate)",
                ))
            elif err == "network":
                self._set_lyrics_message(self.t(
                    "Sin conexión a los servidores de letras · pulsa 󰜉 para reintentar",
                    "Could not reach lyrics servers · click 󰜉 to retry",
                ))
            else:
                self._set_lyrics_message(self.t("Sin letras encontradas para esta pista", "No lyrics found for this track"))
            return False

        def _seek_to(self, seconds: float) -> None:
            player = self.media.get("player_raw")
            if player:
                self.media["position"] = seconds
                self.media["polled_at"] = time.monotonic()
                self.manual_scroll_until = 0.0
                self._sync_lyric_highlight(seconds)
                self._request_lyric_resync()
                threading.Thread(
                    target=lambda: playerctl_cmd(["position", f"{seconds:.1f}"], player),
                    daemon=True,
                ).start()

        def _sync_lyric_highlight(self, pos: float) -> None:
            if not self.synced_lines or not self.lyric_widgets:
                return
            idx = -1
            for i, (ts, _txt) in enumerate(self.synced_lines):
                if ts <= pos + 0.25:
                    idx = i
                else:
                    break
            if idx != self.active_lyric_idx:
                self.active_lyric_idx = idx
                for i, (btn, lbl) in enumerate(self.lyric_widgets):
                    bctx = btn.get_style_context()
                    lctx = lbl.get_style_context()
                    bctx.remove_class("active")
                    lctx.remove_class("lyric-past")
                    lctx.remove_class("lyric-active")
                    lctx.remove_class("lyric-next")
                    if i < idx:
                        lctx.add_class("lyric-past")
                    elif i == idx:
                        bctx.add_class("active")
                        lctx.add_class("lyric-active")
                    else:
                        lctx.add_class("lyric-next")
                self.lyric_scroll_pending = True

            if self.lyric_scroll_pending:
                self._try_scroll_to_active_lyric()

        def _apply_art_path(self, art_url: str, path: str | None) -> bool:
            if art_url != self.current_art_url:
                return False
            if path and os.path.isfile(path):
                try:
                    # Preserve aspect ratio so cover art is NEVER cropped or distorted
                    pix = GdkPixbuf.Pixbuf.new_from_file_at_scale(path, 84, 84, True)
                    self._start_art_crossfade(pix)
                    self.spotify_palette = extract_art_palette(pix)
                    self._apply_css()
                    self._update_outer_theme_class()
                    self.rail_canvas.queue_draw()
                    return False
                except Exception:
                    pass
            self._set_placeholder_art()
            self.spotify_palette = None
            self._apply_css()
            self._update_outer_theme_class()
            self.rail_canvas.queue_draw()
            return False

        def _load_track_assets_async(
            self, track_key: str, artist: str, title: str, album: str,
            duration: float, art_url: str, force_lyrics: bool = False,
        ) -> None:
            def _worker():
                try:
                    if art_url:
                        art_path = fetch_art_file(art_url)
                        GLib.idle_add(self._apply_art_path, art_url, art_path)
                    lyrics_data = fetch_lyrics(artist, title, album, duration, force=force_lyrics)
                    GLib.idle_add(self._apply_lyrics_result, track_key, lyrics_data)
                except Exception:
                    pass
            threading.Thread(target=_worker, daemon=True).start()

        # ------------------------------------------------------------------
        # Background Workers (Polling + Hyprland Event Socket)
        # ------------------------------------------------------------------
        def _poll_worker(self) -> None:
            while not self.stop_event.is_set():
                try:
                    st = get_media_state()
                    ls = localsend_is_running()
                    GLib.idle_add(self._apply_polled_data, st, ls)
                except Exception:
                    pass
                # Poll gently when collapsed (1.5s), briskly when expanded (0.7s)
                interval = 0.7 if self.expanded else 1.5
                self.stop_event.wait(interval)

        def _hypr_ipc_worker(self) -> None:
            sig = os.environ.get("HYPRLAND_INSTANCE_SIGNATURE")
            xdg_rt = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
            if not sig:
                return
            sock_path = os.path.join(xdg_rt, "hypr", sig, ".socket2.sock")
            if not os.path.exists(sock_path):
                return

            while not self.stop_event.is_set():
                try:
                    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
                        s.settimeout(2.0)
                        s.connect(sock_path)
                        buf = ""
                        while not self.stop_event.is_set():
                            try:
                                chunk = s.recv(4096)
                            except socket.timeout:
                                continue
                            if not chunk:
                                break
                            buf += chunk.decode("utf-8", errors="ignore")
                            while "\n" in buf:
                                line, buf = buf.split("\n", 1)
                                if line.startswith("openwindow>>"):
                                    GLib.idle_add(self._on_hypr_window_opened, line)
                except Exception:
                    self.stop_event.wait(2.0)

        def _on_hypr_window_opened(self, event_line: str) -> bool:
            if not self.expanded or not self.cfg["auto_hide_on_app"] or self.pinned or self.modal_open:
                return False
            # Keep island visible if the user explicitly launched LocalSend from the Send tab
            if "localsend" in event_line.lower() and self.stack.get_visible_child_name() == "localsend":
                return False
            self.set_expanded(False)
            return False

        def _apply_polled_data(self, st: dict, ls_on: bool) -> bool:
            self.media = st
            self.ls_running = ls_on

            self.lbl_title.set_text(st["title"])
            sub = st["artist"] + (f" · {st['album']}" if st["album"] else "")
            self.lbl_artist.set_text(sub)
            self.lbl_player.set_text((st["player"] or "MPRIS").upper())
            self.btn_play.set_label("󰏤" if st["status"] == "Playing" else "󰐊")
            self._ensure_eq_loop()

            track_key = f"{st['artist']}|{st['title']}" if st["active"] else ""
            if track_key != self.current_track_key:
                self.current_track_key = track_key
                self.current_art_url = st["art_url"]
                self.synced_lines = []
                self.manual_scroll_until = 0.0
                if not st["active"]:
                    self._set_placeholder_art()
                    self.spotify_palette = None
                    self._apply_css()
                    self._update_outer_theme_class()
                    self.lbl_lyrics_tag.set_text(self.t("󰄬  Letras", "󰄬  Lyrics"))
                    self._set_lyrics_message(self.t(
                        "Abre Spotify para ver carátula y letras sincronizadas",
                        "Open Spotify for cover art & synced lyrics",
                    ))
                else:
                    if not st["art_url"]:
                        self._set_placeholder_art()
                        self.spotify_palette = None
                        self._apply_css()
                        self._update_outer_theme_class()
                    self.lbl_lyrics_tag.set_text(self.t("󰄬  Buscando letras...", "󰄬  Fetching lyrics..."))
                    self._set_lyrics_message(self.t("Buscando letras sincronizadas...", "Fetching synced lyrics..."))
                    self._load_track_assets_async(
                        track_key, st["artist"], st["title"], st["album"], st["length"], st["art_url"]
                    )

            # LocalSend status badge (shows discovered peers or local app status)
            ls_ctx = self.lbl_ls_status.get_style_context()
            if self.ls_peers:
                self.lbl_ls_status.set_text(self.t(f"● {len(self.ls_peers)} EN RED", f"● {len(self.ls_peers)} ONLINE"))
                ls_ctx.remove_class("status-off")
                ls_ctx.add_class("status-on")
            elif ls_on:
                self.lbl_ls_status.set_text(self.t("● APP ACTIVA", "● APP ACTIVE"))
                ls_ctx.remove_class("status-off")
                ls_ctx.add_class("status-on")
            else:
                self.lbl_ls_status.set_text("○ LOCALSEND")
                ls_ctx.remove_class("status-on")
                ls_ctx.add_class("status-off")
            return False

        # ------------------------------------------------------------------
        # Smooth 150ms UI Tick (Zero subprocesses — pure in-memory)
        # ------------------------------------------------------------------
        def _ui_tick(self) -> bool:
            try:
                return self._ui_tick_inner()
            except Exception:
                return True

        def _ui_tick_inner(self) -> bool:
            # 1. Interpolate live playback position for beat-accurate lyrics & progress bar
            st = self.media
            length = float(st.get("length") or 0.0)
            pos = float(st.get("position") or 0.0)
            if st["active"] and st["status"] == "Playing":
                pos += max(0.0, time.monotonic() - float(st.get("polled_at") or time.monotonic()))
                if math.isfinite(length) and length > 0.5:
                    pos = min(pos, length)

            if st["active"] and math.isfinite(length) and length > 0.5:
                self.lbl_pos.set_text(format_mmss(pos))
                self.lbl_len.set_text(format_mmss(length))
                if not self.seeking:
                    self.scale_pos.set_range(0.0, length)
                    self.scale_pos.set_value(max(0.0, min(pos, length)))
            else:
                self.lbl_pos.set_text("00:00")
                self.lbl_len.set_text("00:00")
                if not self.seeking:
                    self.scale_pos.set_range(0.0, 100.0)
                    self.scale_pos.set_value(0.0)
            if st["active"] and self.expanded and self.stack.get_visible_child_name() == "spotify":
                self._sync_lyric_highlight(pos)

            # 2. Live Pomodoro (direct JSON read, zero subprocess)
            pomo = read_pomodoro_fast()
            phase_map = {
                "work": self.t("Enfoque", "Focus"),
                "short_break": self.t("Descanso", "Break"),
                "long_break": self.t("Descanso largo", "Long break"),
            }
            ph_txt = phase_map.get(pomo["phase"], self.t("Enfoque", "Focus"))
            pomo_total = float(
                pomo["long_min"] if pomo["phase"] == "long_break"
                else (pomo["short_min"] if pomo["phase"] == "short_break" else pomo["work_min"])
            ) * 60.0
            pomo_total = max(1.0, pomo_total)
            if pomo["status"] == "running":
                rem = max(0.0, pomo["end_time"] - time.time())
                clock_txt = format_mmss(rem)
                self.lbl_pomo_phase.set_text(f"󰔟 {ph_txt} #{pomo['sessions']}")
                self.btn_pomo_toggle.set_label(self.t("󰏤 Pausar", "󰏤 Pause"))
                self.lbl_hdr_pomo.set_text(f"󰔟 {clock_txt}")
                new_frac = max(0.0, min(1.0, 1.0 - rem / pomo_total))
            elif pomo["status"] == "paused":
                clock_txt = format_mmss(pomo["remaining"])
                self.lbl_pomo_phase.set_text(f"󰏤 {ph_txt} ({self.t('Pausa', 'Paused')}) #{pomo['sessions']}")
                self.btn_pomo_toggle.set_label(self.t("󰐊 Reanudar", "󰐊 Resume"))
                self.lbl_hdr_pomo.set_text(f"󰏤 {clock_txt}")
                new_frac = max(0.0, min(1.0, 1.0 - float(pomo["remaining"]) / pomo_total))
            else:
                clock_txt = f"{int(pomo['work_min']):02d}:00"
                self.lbl_pomo_phase.set_text(f"󰔟 Pomodoro ({self.t('Inactivo', 'Idle')}) #{pomo['sessions']}")
                self.btn_pomo_toggle.set_label(self.t("󰐊 Iniciar", "󰐊 Start"))
                self.lbl_hdr_pomo.set_text("")
                new_frac = 0.0

            pomo_changed = (
                abs(new_frac - self.pomo_frac) > 0.004
                or self.pomo_running != (pomo["status"] == "running")
                or self.pomo_is_break != (pomo["phase"] != "work")
            )
            self.pomo_frac = new_frac
            self.pomo_running = pomo["status"] == "running"
            self.pomo_is_break = pomo["phase"] != "work"
            if pomo_changed:
                if self.expanded and self.stack.get_visible_child_name() == "pomodoro":
                    self.pomo_canvas.queue_draw()
                elif not self.expanded and self.cfg["collapsed_style"] == "bar":
                    self.hover_strip.queue_draw()

            self.lbl_pomo_clock.set_text(clock_txt)
            clk_ctx = self.lbl_pomo_clock.get_style_context()
            clk_ctx.remove_class("break")
            clk_ctx.remove_class("idle")
            if pomo["status"] == "idle":
                clk_ctx.add_class("idle")
            elif pomo["phase"] != "work":
                clk_ctx.add_class("break")

            # 3. Live zero-subprocess telemetry when viewing Sys tab
            if self.expanded and self.stack.get_visible_child_name() == "sys":
                self.sys_tel = read_sys_telemetry_fast()
                self.lbl_sys_cpu.set_text(f"{self.sys_tel['cpu_pct']}%")
                self.lbl_sys_mem.set_text(str(self.sys_tel["mem_str"]))
                bp = int(self.sys_tel["bat_pct"])
                if bp >= 0:
                    bolt = "⚡" if self.sys_tel["bat_charging"] else ""
                    self.lbl_sys_bat.set_text(f"{bolt}{bp}%")
                else:
                    self.lbl_sys_bat.set_text("AC")
                self.tel_cpu_canvas.queue_draw()
                self.tel_mem_canvas.queue_draw()
                self.tel_bat_canvas.queue_draw()

            # 4. Update collapsed mini-pill text if in mini mode
            if not self.expanded and self.cfg["collapsed_style"] == "mini":
                parts = []
                if st["active"] and st["status"] == "Playing":
                    parts.append(f"󰓇 {st['title'][:18]}")
                if pomo["status"] == "running":
                    parts.append(f"󰔟 {clock_txt}")
                self.lbl_mini.set_text(" · ".join(parts) if parts else "󰀻")

            return True

        def quit(self, *_args) -> None:
            self.stop_event.set()
            if self.caffeine_proc is not None and self.caffeine_proc.poll() is None:
                try:
                    self.caffeine_proc.terminate()
                except Exception:
                    pass
            try:
                PID_FILE.unlink(missing_ok=True)
            except Exception:
                pass
            Gtk.main_quit()

    app = IslandApp()

    def _register_unix_signal(sig, cb):
        try:
            gi.require_version("GLibUnix", "2.0")
            from gi.repository import GLibUnix  # type: ignore
            GLibUnix.signal_add(GLib.PRIORITY_DEFAULT, sig, cb)
        except Exception:
            GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, sig, cb)

    _register_unix_signal(signal.SIGUSR1, app.handle_toggle_signal)
    _register_unix_signal(signal.SIGUSR2, app.handle_reload_signal)
    _register_unix_signal(signal.SIGTERM, lambda: (app.quit(), False)[1])
    _register_unix_signal(signal.SIGINT, lambda: (app.quit(), False)[1])

    Gtk.main()
    return 0


def main() -> int:
    if "--check" in sys.argv:
        import gi  # type: ignore
        gi.require_version("Gdk", "3.0")
        gi.require_version("Gtk", "3.0")
        gi.require_version("GtkLayerShell", "0.1")
        from gi.repository import Gdk, Gtk, GtkLayerShell  # type: ignore
        assert Gdk is not None and Gtk is not None and GtkLayerShell is not None
        cfg = load_island_config()
        pal = load_palette()
        print(
            f"island.py OK | primary={pal['primary']} | hover={cfg['hover_open']} "
            f"| show_ms={cfg['show_delay_ms']} | hide_ms={cfg['hide_delay_ms']} "
            f"| auto_hide_app={cfg['auto_hide_on_app']} | style={cfg['collapsed_style']} | width={cfg['width']}"
        )
        return 0

    pid = get_running_pid()

    if "--stop" in sys.argv:
        if pid:
            os.kill(pid, signal.SIGTERM)
        return 0

    if "--reload" in sys.argv:
        if pid:
            os.kill(pid, signal.SIGUSR2)
        return 0

    if "--autostart" in sys.argv:
        cfg = load_island_config()
        if not cfg.get("autostart", True):
            return 0
        if pid:
            return 0
        return run_gui(start_expanded=False)

    if "--start-collapsed" in sys.argv:
        if pid:
            return 0
        return run_gui(start_expanded=False)

    tab_override = None
    if "--tab" in sys.argv:
        idx = sys.argv.index("--tab")
        if idx + 1 < len(sys.argv):
            tab_override = sys.argv[idx + 1]

    if "--toggle" in sys.argv or len(sys.argv) == 1:
        if pid:
            if tab_override:
                CMD_FILE.write_text(tab_override, encoding="utf-8")
            else:
                CMD_FILE.unlink(missing_ok=True)
            os.kill(pid, signal.SIGUSR1)
            return 0
        return run_gui(start_expanded=True, tab_override=tab_override)

    return run_gui(start_expanded=True, tab_override=tab_override)


if __name__ == "__main__":
    sys.exit(main())
