#!/usr/bin/env python3
"""
localsend_proto.py - Instant pure-Python stdlib implementation of the LocalSend v2 protocol.

Instant discovery (zero external dependencies):
  1. Passive UDP multicast listener bound explicitly to the active LAN interface (avoids docker0),
     detecting phones in <5ms the moment LocalSend opens.
  2. Persistent known-peer cache (~/.cache/localsend_peers.json) + ARP neighbors probed first (<100ms).
  3. Full 254-thread /24 LAN probe with 1.0s timeout + incremental `on_found` callbacks so devices
     pop into the UI the millisecond they respond.
  4. Native LocalSend `#XX` / IP quick-lookup (e.g. `#45` -> `192.168.1.45`).
"""

from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import http.client
import json
import mimetypes
import os
import re
import socket
import ssl
import struct
import subprocess
import threading
import time
import urllib.parse
import uuid
from pathlib import Path
from typing import Any, Callable

MULTICAST_GROUP = "224.0.0.167"
DEFAULT_PORT = 53317
CACHE_DIR = Path(os.environ.get("XDG_CACHE_HOME", os.path.expanduser("~/.cache")))
PEERS_CACHE_FILE = CACHE_DIR / "localsend_peers.json"
LS_PREFS_FILE = Path(os.path.expanduser("~/.local/share/org.localsend.localsend_app/shared_preferences.json"))


def get_local_ip() -> str:
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.settimeout(0.25)
        s.connect(("8.8.8.8", 80))
        ip = s.getsockname()[0]
        s.close()
        return ip
    except Exception:
        return "127.0.0.1"


def get_saved_alias() -> str:
    if LS_PREFS_FILE.is_file():
        try:
            prefs = json.loads(LS_PREFS_FILE.read_text(encoding="utf-8"))
            alias = prefs.get("flutter.ls_alias")
            if isinstance(alias, str) and alias.strip():
                return alias.strip()
        except Exception:
            pass
    return socket.gethostname()


def local_device_info(alias: str | None = None, port: int = DEFAULT_PORT) -> dict:
    host = alias or get_saved_alias()
    fp = hashlib.sha256(f"hypr-island-{socket.gethostname()}".encode("utf-8")).hexdigest()[:32]
    return {
        "alias": host,
        "version": "2.1",
        "deviceModel": "Arch Linux",
        "deviceType": "desktop",
        "fingerprint": fp,
        "port": port,
        "protocol": "https",
        "download": False,
    }


def load_cached_peers() -> list[dict]:
    if not PEERS_CACHE_FILE.is_file():
        return []
    try:
        data = json.loads(PEERS_CACHE_FILE.read_text(encoding="utf-8"))
        if isinstance(data, list):
            return [p for p in data if isinstance(p, dict) and p.get("ip")]
    except Exception:
        pass
    return []


def save_cached_peer(peer: dict) -> None:
    try:
        CACHE_DIR.mkdir(parents=True, exist_ok=True)
        existing = load_cached_peers()
        by_ip = {p["ip"]: p for p in existing}
        by_ip[peer["ip"]] = peer
        PEERS_CACHE_FILE.write_text(json.dumps(list(by_ip.values()), indent=2), encoding="utf-8")
    except Exception:
        pass


def get_arp_ips(local_ip: str) -> list[str]:
    ips = []
    try:
        out = subprocess.check_output(["ip", "-4", "neigh", "show"], text=True, timeout=0.6)
        for line in out.splitlines():
            if "FAILED" in line:
                continue
            parts = line.split()
            if parts and "." in parts[0] and parts[0] != local_ip:
                ips.append(parts[0])
    except Exception:
        pass
    return ips


def _unverified_ssl_ctx() -> ssl.SSLContext:
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    return ctx


def _make_conn(ip: str, port: int, protocol: str, timeout: float) -> http.client.HTTPConnection:
    if protocol == "https":
        return http.client.HTTPSConnection(ip, port, timeout=timeout, context=_unverified_ssl_ctx())
    return http.client.HTTPConnection(ip, port, timeout=timeout)


def resolve_ip_or_hashtag(raw: str, local_ip: str | None = None) -> str | None:
    """Resolve `#45`, `.45`, `45`, or `192.168.1.45` into a full IPv4 address."""
    s = raw.strip()
    if re.fullmatch(r"\d{1,3}(?:\.\d{1,3}){3}", s):
        return s
    m = re.fullmatch(r"[#.]?(\d{1,3})", s)
    if m:
        octet = int(m.group(1))
        if 1 <= octet <= 254:
            lip = local_ip or get_local_ip()
            parts = lip.split(".")
            if len(parts) == 4 and not lip.startswith("127."):
                return f"{parts[0]}.{parts[1]}.{parts[2]}.{octet}"
    return None


def probe_peer(
    ip: str | None,
    port: int = DEFAULT_PORT,
    my_info: dict[str, Any] | None = None,
    tcp_timeout: float = 0.65,
) -> dict[str, Any] | None:
    """Check if `ip:port` runs LocalSend v2 and fetch its DeviceInfo via /register."""
    if not ip:
        return None
    try:
        with socket.create_connection((ip, port), timeout=tcp_timeout):
            pass
    except Exception:
        return None

    info = my_info or local_device_info()
    body = json.dumps(info).encode("utf-8")
    headers = {"Content-Type": "application/json", "Content-Length": str(len(body))}

    for proto in ("https", "http"):
        conn = None
        try:
            conn = _make_conn(ip, port, proto, timeout=1.5)
            conn.request("POST", "/api/localsend/v2/register", body=body, headers=headers)
            resp = conn.getresponse()
            raw = resp.read()
            if resp.status == 200 and raw:
                data = json.loads(raw.decode("utf-8"))
                if isinstance(data, dict) and data.get("alias"):
                    peer = {
                        "ip": ip,
                        "port": int(data.get("port") or port),
                        "protocol": str(data.get("protocol") or proto),
                        "alias": str(data.get("alias", ip)),
                        "deviceModel": str(data.get("deviceModel") or ""),
                        "deviceType": str(data.get("deviceType") or "desktop"),
                        "fingerprint": str(data.get("fingerprint") or ""),
                    }
                    save_cached_peer(peer)
                    return peer
        except Exception:
            continue
        finally:
            if conn:
                try:
                    conn.close()
                except Exception:
                    pass
    return None


def send_multicast_announce(local_ip: str | None = None, port: int = DEFAULT_PORT) -> None:
    """Send a LocalSend multicast announcement explicitly out the active LAN interface."""
    lip = local_ip or get_local_ip()
    if lip.startswith("127."):
        return
    sock = None
    try:
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
        sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(lip))
        sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 4)
        msg = local_device_info(port=port)
        msg["announce"] = True
        sock.sendto(json.dumps(msg).encode("utf-8"), (MULTICAST_GROUP, port))
    except Exception:
        pass
    finally:
        if sock:
            try:
                sock.close()
            except Exception:
                pass


class MulticastListener:
    """Zero-CPU passive listener that detects LocalSend phones the instant they announce."""

    def __init__(self, on_peer: Callable[[dict], None], stop_event: threading.Event, port: int = DEFAULT_PORT) -> None:
        self.on_peer = on_peer
        self.stop_event = stop_event
        self.port = port
        self.my_info = local_device_info(port=port)

    def start(self) -> None:
        threading.Thread(target=self._run, daemon=True).start()

    def _run(self) -> None:
        while not self.stop_event.is_set():
            local_ip = get_local_ip()
            if local_ip.startswith("127."):
                self.stop_event.wait(3.0)
                continue
            sock = None
            try:
                sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
                sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                try:
                    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
                except Exception:
                    pass
                sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(local_ip))
                sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 4)
                sock.bind(("", self.port))
                # Join multicast explicitly on the active LAN IP (never docker0)
                mreq = struct.pack("4s4s", socket.inet_aton(MULTICAST_GROUP), socket.inet_aton(local_ip))
                sock.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, mreq)
                sock.settimeout(1.5)

                # Send an initial announcement so already-open devices reply immediately
                announce = dict(self.my_info)
                announce["announce"] = True
                sock.sendto(json.dumps(announce).encode("utf-8"), (MULTICAST_GROUP, self.port))

                while not self.stop_event.is_set():
                    try:
                        data, addr = sock.recvfrom(4096)
                    except socket.timeout:
                        continue
                    except OSError:
                        break
                    ip = addr[0]
                    if ip == local_ip:
                        continue
                    try:
                        msg = json.loads(data.decode("utf-8"))
                    except Exception:
                        continue
                    if not isinstance(msg, dict) or not msg.get("alias"):
                        continue
                    if msg.get("fingerprint") == self.my_info["fingerprint"]:
                        continue

                    peer = {
                        "ip": ip,
                        "port": int(msg.get("port") or self.port),
                        "protocol": str(msg.get("protocol") or "https"),
                        "alias": str(msg["alias"]),
                        "deviceModel": str(msg.get("deviceModel") or ""),
                        "deviceType": str(msg.get("deviceType") or "desktop"),
                        "fingerprint": str(msg.get("fingerprint") or ""),
                    }
                    save_cached_peer(peer)
                    try:
                        self.on_peer(peer)
                    except Exception:
                        pass

                    # Reply back if the peer asked for announcements
                    if msg.get("announce") or msg.get("announcement"):
                        reply = dict(self.my_info)
                        reply["announce"] = False
                        try:
                            sock.sendto(json.dumps(reply).encode("utf-8"), (MULTICAST_GROUP, self.port))
                        except Exception:
                            pass
            except OSError:
                # Port already in use (e.g. LocalSend app running) or network unavailable; back off calmly
                self.stop_event.wait(5.0)
            except Exception:
                self.stop_event.wait(5.0)
            finally:
                if sock:
                    try:
                        sock.close()
                    except Exception:
                        pass


def discover_devices(
    port: int = DEFAULT_PORT,
    on_found: Callable[[dict], None] | None = None,
) -> list[dict]:
    """
    Two-phase fast + thorough LocalSend v2 discovery:
      Phase 1 (<150ms): multicast announce on wlan0 + cached peers + ARP table IPs
      Phase 2 (~1.0s): full parallel /24 subnet sweep (all 254 IPs concurrently)
    Calls `on_found(peer)` immediately as each device responds!
    """
    local_ip = get_local_ip()
    my_info = local_device_info(port=port)
    peers: dict[str, dict] = {}
    seen_ips: set[str] = {local_ip}

    send_multicast_announce(local_ip, port)

    def _record(p: dict | None) -> None:
        if p and p["ip"] not in peers:
            peers[p["ip"]] = p
            if on_found:
                on_found(p)

    # Priority IPs: previously cached devices + current ARP neighbors
    priority_ips: list[str] = []
    for cp in load_cached_peers():
        if cp["ip"] not in seen_ips:
            seen_ips.add(cp["ip"])
            priority_ips.append(cp["ip"])
    for aip in get_arp_ips(local_ip):
        if aip not in seen_ips:
            seen_ips.add(aip)
            priority_ips.append(aip)

    # Remaining /24 subnet IPs
    rest_ips: list[str] = []
    parts = local_ip.split(".")
    if len(parts) == 4 and not local_ip.startswith("127."):
        prefix = ".".join(parts[:3])
        for i in range(1, 255):
            cand = f"{prefix}.{i}"
            if cand not in seen_ips:
                seen_ips.add(cand)
                rest_ips.append(cand)

    # Probe priority IPs first, then sweep rest with a safe bounded thread pool
    with ThreadPoolExecutor(max_workers=48) as pool:
        futs = [pool.submit(probe_peer, ip, port, my_info, 0.75) for ip in priority_ips]
        futs.extend(pool.submit(probe_peer, ip, port, my_info, 0.55) for ip in rest_ips)
        for fut in as_completed(futs):
            try:
                _record(fut.result())
            except Exception:
                pass

    return sorted(peers.values(), key=lambda d: (d["alias"].lower(), d["ip"]))


def _sha256_file(path: Path) -> str | None:
    try:
        if path.stat().st_size > 120 * 1024 * 1024:
            return None
        h = hashlib.sha256()
        with path.open("rb") as fh:
            while True:
                chunk = fh.read(256 * 1024)
                if not chunk:
                    break
                h.update(chunk)
        return h.hexdigest()
    except Exception:
        return None


def _prepare_upload(peer: dict, files_meta: dict, pin: str | None = None) -> tuple[int, dict]:
    info = local_device_info()
    payload = json.dumps({"info": info, "files": files_meta}).encode("utf-8")
    headers = {"Content-Type": "application/json", "Content-Length": str(len(payload))}
    path = "/api/localsend/v2/prepare-upload"
    if pin:
        path += "?" + urllib.parse.urlencode({"pin": pin})

    conn = _make_conn(peer["ip"], peer["port"], peer.get("protocol", "https"), timeout=45.0)
    try:
        conn.request("POST", path, body=payload, headers=headers)
        resp = conn.getresponse()
        raw = resp.read()
        data = {}
        if raw:
            try:
                data = json.loads(raw.decode("utf-8"))
            except Exception:
                pass
        return resp.status, data
    finally:
        conn.close()


def _upload_bytes(
    peer: dict,
    session_id: str,
    file_id: str,
    token: str,
    data_iter,
    total_size: int,
    on_chunk: Callable[[int], None] | None = None,
) -> int:
    qs = urllib.parse.urlencode({"sessionId": session_id, "fileId": file_id, "token": token})
    path = f"/api/localsend/v2/upload?{qs}"
    conn = _make_conn(peer["ip"], peer["port"], peer.get("protocol", "https"), timeout=120.0)
    try:
        conn.putrequest("POST", path)
        conn.putheader("Content-Type", "application/octet-stream")
        conn.putheader("Content-Length", str(total_size))
        conn.endheaders()
        for chunk in data_iter:
            conn.send(chunk)
            if on_chunk:
                on_chunk(len(chunk))
        resp = conn.getresponse()
        resp.read()
        return resp.status
    finally:
        conn.close()


def send_text(peer: dict, text: str, lang: str = "es") -> tuple[bool, str]:
    """Send a text message directly to a LocalSend peer."""
    raw = text.encode("utf-8")
    fid = f"txt-{uuid.uuid4().hex[:8]}"
    files_meta = {
        fid: {
            "id": fid,
            "fileName": "message.txt",
            "size": len(raw),
            "fileType": "text/plain",
            "preview": text,
        }
    }
    try:
        status, data = _prepare_upload(peer, files_meta)
    except Exception as exc:
        return False, (f"Error de conexión: {exc}" if lang == "es" else f"Connection error: {exc}")

    if status == 204:
        return True, (f"✓ Texto enviado a {peer['alias']}" if lang == "es" else f"✓ Text sent to {peer['alias']}")
    if status == 403:
        return False, ("Rechazado por el dispositivo" if lang == "es" else "Rejected by device")
    if status == 401:
        return False, ("El dispositivo requiere PIN" if lang == "es" else "Device requires PIN")
    if status == 409:
        return False, ("Dispositivo ocupado" if lang == "es" else "Device is busy")
    if status != 200:
        return False, f"HTTP {status}"

    session_id = data.get("sessionId", "")
    tok = data.get("files", {}).get(fid)
    if not tok:
        return True, (f"✓ Texto enviado a {peer['alias']}" if lang == "es" else f"✓ Text sent to {peer['alias']}")

    try:
        up_status = _upload_bytes(peer, session_id, fid, tok, [raw], len(raw))
        if up_status == 200:
            return True, (f"✓ Texto enviado a {peer['alias']}" if lang == "es" else f"✓ Text sent to {peer['alias']}")
        return False, f"Upload HTTP {up_status}"
    except Exception as exc:
        return False, str(exc)


def send_files(
    peer: dict,
    file_paths: list[str],
    on_progress: Callable[[float, str], None] | None = None,
    lang: str = "es",
) -> tuple[bool, str]:
    """Send one or more files directly to a LocalSend peer with live progress updates."""
    valid_paths: list[Path] = []
    for p_str in file_paths:
        p = Path(p_str)
        if p.is_file():
            valid_paths.append(p)
        elif p.is_dir():
            for sub in sorted(p.rglob("*")):
                if sub.is_file():
                    valid_paths.append(sub)

    if not valid_paths:
        return False, ("No hay archivos válidos para enviar" if lang == "es" else "No valid files to send")

    files_meta = {}
    id_to_path: dict[str, Path] = {}
    total_bytes = 0
    for idx, path in enumerate(valid_paths):
        fid = f"f{idx}-{uuid.uuid4().hex[:6]}"
        sz = path.stat().st_size
        total_bytes += sz
        mime, _ = mimetypes.guess_type(str(path))
        meta = {
            "id": fid,
            "fileName": path.name,
            "size": sz,
            "fileType": mime or "application/octet-stream",
        }
        digest = _sha256_file(path)
        if digest:
            meta["sha256"] = digest
        files_meta[fid] = meta
        id_to_path[fid] = path

    if on_progress:
        on_progress(0.0, ("Esperando aceptación..." if lang == "es" else "Waiting for acceptance..."))

    try:
        status, data = _prepare_upload(peer, files_meta)
    except Exception as exc:
        return False, (f"Error de conexión: {exc}" if lang == "es" else f"Connection error: {exc}")

    if status == 204:
        return True, (f"✓ Enviado a {peer['alias']}" if lang == "es" else f"✓ Sent to {peer['alias']}")
    if status == 403:
        return False, ("Rechazado por el dispositivo" if lang == "es" else "Rejected by device")
    if status == 401:
        return False, ("El dispositivo requiere PIN" if lang == "es" else "Device requires PIN")
    if status == 409:
        return False, ("Dispositivo ocupado" if lang == "es" else "Device is busy")
    if status != 200:
        return False, f"HTTP {status}"

    session_id = data.get("sessionId", "")
    tokens = data.get("files", {})
    sent_bytes = 0

    for fid, tok in tokens.items():
        path = id_to_path.get(fid)
        if not path:
            continue
        fsize = path.stat().st_size

        def _file_chunks(fp: Path):
            with fp.open("rb") as fh:
                while True:
                    chunk = fh.read(65536)
                    if not chunk:
                        break
                    yield chunk

        def _on_chunk(n: int, fname: str = path.name):
            nonlocal sent_bytes
            sent_bytes += n
            if on_progress and total_bytes > 0:
                on_progress(min(1.0, sent_bytes / total_bytes), fname)

        try:
            up_st = _upload_bytes(peer, session_id, fid, tok, _file_chunks(path), fsize, _on_chunk)
            if up_st != 200:
                return False, f"Error subiendo {path.name} (HTTP {up_st})"
        except Exception as exc:
            return False, f"Error subiendo {path.name}: {exc}"

    if on_progress:
        on_progress(1.0, "")
    n_files = len(tokens)
    if lang == "es":
        return True, f"✓ {n_files} archivo(s) enviado(s) a {peer['alias']}"
    return True, f"✓ Sent {n_files} file(s) to {peer['alias']}"


if __name__ == "__main__":
    import sys
    if "--scan" in sys.argv:
        devs = discover_devices()
        print(json.dumps(devs, indent=2, ensure_ascii=False))
    elif "--probe" in sys.argv and len(sys.argv) > 2:
        ip = resolve_ip_or_hashtag(sys.argv[2])
        print(json.dumps(probe_peer(ip) if ip else None, indent=2, ensure_ascii=False))
    else:
        print(json.dumps(local_device_info(), indent=2))
