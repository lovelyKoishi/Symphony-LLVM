#!/usr/bin/env python3
"""Host video/window capture + remote input feeder for Symphony vcap.so & semihost.so.

Writes frames to /dev/shm/tc_frame:
  Header (16 bytes): <4I = (0x42464354 'TCFB', width, height, seq)
  Pixels (width*height*4 bytes): little-endian uint32 0xRRGGBB00 (xBGR -> Symphony Pixel32)

Optionally listens on TCP 127.0.0.1:2325 to receive Symphony keyboard/mouse events
from vcap_view.asm and inject them into the target window / virtual screen.

Modes:
  python3 tools/tc_vcap_feed.py remote [--size 800x600]
      KDE/Wayland RemoteDesktop + ScreenCast portal (view + mouse/keyboard control).

  python3 tools/tc_vcap_feed.py virtual [cmd...] [--size 800x600]
      Isolated Xvfb virtual screen + xdotool (no focus stealing! e.g. virtual firefox).

  python3 tools/tc_vcap_feed.py window [--size 800x600]
      View-only KDE/Wayland ScreenCast portal.

  python3 tools/tc_vcap_feed.py video <path_or_/dev/video0> [--size 640x480] [--fps 30]
      Streams any video file or webcam via ffmpeg.

  python3 tools/tc_vcap_feed.py test [--size 320x240] [--fps 30]
      Generates an animated color gradient test pattern.
"""
import argparse
import mmap
import os
import select
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time

SHM_PATH = "/dev/shm/tc_frame"
SHM_MAGIC = 0x42464354  # "TCFB"
INPUT_PORT = 2325

# Symphony event types (docs/architecture.md section 9)
EV_KEY_DOWN = 0
EV_KEY_UP = 1
EV_MOUSE_L_DOWN = 4
EV_MOUSE_L_UP = 5
EV_MOUSE_R_DOWN = 6
EV_MOUSE_R_UP = 7
EV_MOUSE_M_DOWN = 8
EV_MOUSE_M_UP = 9
EV_SCROLL_DOWN = 10
EV_SCROLL_UP = 11
EV_MOUSE_MOVE = 12

# Symphony special ASCII key codes -> (X11 keysym, xdotool key name)
SPECIAL_KEYS = {
    10: (0xFF0D, "Return"),      # Enter
    13: (0xFF08, "BackSpace"),   # Backspace in Symphony
    9:  (0xFF09, "Tab"),
    27: (0xFF1B, "Escape"),
    1:  (0xFF52, "Up"),
    2:  (0xFF53, "Right"),
    3:  (0xFF54, "Down"),
    4:  (0xFF51, "Left"),
    127: (0xFFFF, "Delete"),
}


class ShmWriter:
    def __init__(self, width: int, height: int) -> None:
        self.width = width
        self.height = height
        self.frame_bytes = width * height * 4
        self.total_bytes = 16 + self.frame_bytes
        self.seq = 0

        tmp = SHM_PATH + ".tmp"
        fd = os.open(tmp, os.O_CREAT | os.O_RDWR | os.O_TRUNC, 0o644)
        os.ftruncate(fd, self.total_bytes)
        os.replace(tmp, SHM_PATH)
        self.fd = fd
        self.mm = mmap.mmap(fd, self.total_bytes, mmap.MAP_SHARED, mmap.PROT_WRITE | mmap.PROT_READ)
        struct.pack_into("<4I", self.mm, 0, SHM_MAGIC, width, height, 0)

    def push(self, frame_bytes: bytes) -> None:
        if len(frame_bytes) != self.frame_bytes:
            return
        self.mm[16 : 16 + self.frame_bytes] = frame_bytes
        self.seq = (self.seq + 1) & 0xFFFFFFFF
        struct.pack_into("<I", self.mm, 12, self.seq)

    def close(self) -> None:
        self.mm.close()
        os.close(self.fd)


def start_input_server(handler, port: int = INPUT_PORT) -> tuple[socket.socket, threading.Event]:
    """Listen on 127.0.0.1:port for 4-byte little-endian Symphony events.
    Always accepts a new connection immediately (replacing any stale socket from a Symphony reset)."""
    stop_ev = threading.Event()
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(4)
    srv.setblocking(False)

    def serve() -> None:
        print(f"[vcap-input] Listening on 127.0.0.1:{port} (click Symphony screen to control)", flush=True)
        conn = None
        buf = bytearray()
        try:
            while not stop_ev.is_set():
                rlist = [srv] + ([conn] if conn is not None else [])
                try:
                    ready, _, _ = select.select(rlist, [], [], 0.2)
                except OSError:
                    break

                if srv in ready:
                    try:
                        new_conn, _ = srv.accept()
                    except OSError:
                        new_conn = None
                    if new_conn is not None:
                        if conn is not None:
                            try:
                                conn.close()
                            except OSError:
                                pass
                            print("[vcap-input] Replaced stale Symphony connection.", flush=True)
                        conn = new_conn
                        conn.setblocking(False)
                        buf.clear()
                        print("[vcap-input] Symphony input client connected!", flush=True)

                if conn is not None and conn in ready:
                    try:
                        chunk = conn.recv(4096)
                    except OSError:
                        chunk = b""
                    if not chunk:
                        try:
                            conn.close()
                        except OSError:
                            pass
                        conn = None
                        buf.clear()
                        print("[vcap-input] Symphony input client disconnected.", flush=True)
                        continue

                    buf.extend(chunk)
                    events = []
                    while len(buf) >= 4:
                        (ev,) = struct.unpack_from("<I", buf, 0)
                        del buf[:4]
                        # Coalesce consecutive mouse moves to avoid lag
                        if events and ((ev >> 24) & 0xFF) == EV_MOUSE_MOVE and ((events[-1] >> 24) & 0xFF) == EV_MOUSE_MOVE:
                            events[-1] = ev
                        else:
                            events.append(ev)
                    for ev in events:
                        try:
                            handler(ev)
                        except Exception as e:
                            print(f"[vcap-input] inject error: {e}", flush=True)
        finally:
            if conn is not None:
                try:
                    conn.close()
                except OSError:
                    pass

    t = threading.Thread(target=serve, daemon=True)
    t.start()
    return srv, stop_ev


def read_exact(stream, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = stream.read(n - len(buf))
        if not chunk:
            return b""
        buf.extend(chunk)
    return bytes(buf)


def stream_raw_stdout(cmd: list[str], width: int, height: int, extra_fds=None) -> None:
    shm = ShmWriter(width, height)
    frame_bytes = width * height * 4
    kwargs = {"stdout": subprocess.PIPE}
    if extra_fds:
        kwargs["pass_fds"] = extra_fds
    proc = subprocess.Popen(cmd, **kwargs)
    print(f"[vcap] Streaming {width}x{height} -> {SHM_PATH} (Ctrl+C to stop)", flush=True)
    frames = 0
    t_last = time.monotonic()
    try:
        assert proc.stdout is not None
        while True:
            data = read_exact(proc.stdout, frame_bytes)
            if not data:
                break
            shm.push(data)
            frames += 1
            now = time.monotonic()
            if frames == 1 or now - t_last >= 2.0:
                print(f"[vcap] frames={frames} seq={shm.seq}", flush=True)
                t_last = now
    except KeyboardInterrupt:
        print("\n[vcap] Stopped.")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=2)
        except subprocess.TimeoutExpired:
            proc.kill()
        shm.close()


def run_test(width: int, height: int, fps: int) -> None:
    shm = ShmWriter(width, height)
    print(f"[vcap] Streaming animated test pattern ({width}x{height} @ {fps}fps) -> {SHM_PATH}")
    t0 = time.monotonic()
    try:
        while True:
            t = time.monotonic() - t0
            buf = bytearray(width * height * 4)
            idx = 0
            shift_x = int(t * 90)
            shift_y = int(t * 60)
            for y in range(height):
                g = (y * 255 // height + shift_y) & 255
                for x in range(width):
                    r = (x * 255 // width + shift_x) & 255
                    b = ((x + y) * 255 // (width + height) + shift_x) & 255
                    buf[idx] = 0
                    buf[idx + 1] = b
                    buf[idx + 2] = g
                    buf[idx + 3] = r
                    idx += 4
            shm.push(bytes(buf))
            time.sleep(1.0 / fps)
    except KeyboardInterrupt:
        print("\n[vcap] Stopped.")
    finally:
        shm.close()


def run_video(source: str, width: int, height: int, fps: int) -> None:
    cmd = [
        "ffmpeg", "-loglevel", "error", "-re",
        "-stream_loop", "-1" if not source.startswith("/dev/") else "0",
        "-i", source,
        "-vf", f"scale={width}:{height}:force_original_aspect_ratio=decrease,pad={width}:{height}:(ow-iw)/2:(oh-ih)/2,fps={fps}",
        "-pix_fmt", "0bgr", "-f", "rawvideo", "-",
    ]
    stream_raw_stdout(cmd, width, height)


def _portal_helper(bus, sender: str):
    from gi.repository import Gio, GLib

    def call_portal(proxy, method: str, sig: str, args: tuple):
        loop = GLib.MainLoop()
        tok = f"tc_{os.getpid()}_{int(time.time() * 1000) & 0xFFFFF}_{method}"
        req_path = f"/org/freedesktop/portal/desktop/request/{sender}/{tok}"
        result = {}

        def on_resp(_conn, _sender, _path, _iface, _sig, val):
            code, res = val.unpack()
            result["code"] = code
            result["res"] = res
            loop.quit()

        sub = bus.signal_subscribe(
            "org.freedesktop.portal.Desktop",
            "org.freedesktop.portal.Request",
            "Response",
            req_path,
            None,
            Gio.DBusSignalFlags.NO_MATCH_RULE,
            on_resp,
        )
        opts = dict(args[-1])
        opts["handle_token"] = GLib.Variant("s", tok)
        proxy.call_sync(
            method,
            GLib.Variant(sig, (*args[:-1], opts)),
            Gio.DBusCallFlags.NONE,
            -1,
            None,
        )
        loop.run()
        bus.signal_unsubscribe(sub)
        if result.get("code", 1) != 0:
            raise SystemExit(f"[vcap] Portal {method} cancelled or failed (code={result.get('code')})")
        return result["res"]

    return call_portal


def run_wayland_portal(width: int, height: int, with_remote_input: bool) -> None:
    import gi
    gi.require_version("Gio", "2.0")
    gi.require_version("GLib", "2.0")
    from gi.repository import Gio, GLib

    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    sender = bus.get_unique_name().lstrip(":").replace(".", "_")
    call_portal = _portal_helper(bus, sender)

    sc_portal = Gio.DBusProxy.new_sync(
        bus, Gio.DBusProxyFlags.NONE, None,
        "org.freedesktop.portal.Desktop",
        "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.ScreenCast",
        None,
    )
    rd_portal = None
    if with_remote_input:
        rd_portal = Gio.DBusProxy.new_sync(
            bus, Gio.DBusProxyFlags.NONE, None,
            "org.freedesktop.portal.Desktop",
            "/org/freedesktop/portal/desktop",
            "org.freedesktop.portal.RemoteDesktop",
            None,
        )
        print("[vcap] Opening KDE RemoteDesktop + ScreenCast picker dialog...")
        s_res = call_portal(
            rd_portal, "CreateSession", "(a{sv})",
            ({"session_handle_token": GLib.Variant("s", f"tcrd_{os.getpid()}")},),
        )
        session_handle = s_res["session_handle"]
        # types: 1 = KEYBOARD, 2 = POINTER -> 3 = both
        call_portal(
            rd_portal, "SelectDevices", "(oa{sv})",
            (session_handle, {"types": GLib.Variant("u", 3)}),
        )
        # types: 1 = MONITOR, 2 = WINDOW -> 3 = both
        call_portal(
            sc_portal, "SelectSources", "(oa{sv})",
            (session_handle, {
                "types": GLib.Variant("u", 7),
                "multiple": GLib.Variant("b", False),
                "cursor_mode": GLib.Variant("u", 2),
            }),
        )
        start_res = call_portal(rd_portal, "Start", "(osa{sv})", (session_handle, "", {}))
    else:
        print("[vcap] Opening KDE window/screen picker dialog...")
        s_res = call_portal(
            sc_portal, "CreateSession", "(a{sv})",
            ({"session_handle_token": GLib.Variant("s", f"tcs_{os.getpid()}")},),
        )
        session_handle = s_res["session_handle"]
        call_portal(
            sc_portal, "SelectSources", "(oa{sv})",
            (session_handle, {
                "types": GLib.Variant("u", 7),
                "multiple": GLib.Variant("b", False),
                "cursor_mode": GLib.Variant("u", 2),
            }),
        )
        start_res = call_portal(sc_portal, "Start", "(osa{sv})", (session_handle, "", {}))

    streams = start_res.get("streams", [])
    if not streams:
        raise SystemExit("[vcap] No stream returned from portal.")
    node_id, props = streams[0][0], streams[0][1]
    src_size = props.get("size", (width, height))
    src_w, src_h = int(src_size[0]), int(src_size[1])
    if src_w <= 0 or src_h <= 0:
        src_w, src_h = width, height

    fd_out, fd_list = sc_portal.call_with_unix_fd_list_sync(
        "OpenPipeWireRemote",
        GLib.Variant("(oa{sv})", (session_handle, {})),
        Gio.DBusCallFlags.NONE, -1, None, None,
    )
    pw_fd = fd_list.get(fd_out.unpack()[0])
    print(f"[vcap] Got PipeWire node={node_id}, source={src_w}x{src_h}, fd={pw_fd}", flush=True)

    srv, stop_ev = None, None
    if with_remote_input and rd_portal is not None:
        # Compute letterbox mapping from Symphony (width, height) -> source (src_w, src_h)
        scale = min(width / src_w, height / src_h)
        disp_w = src_w * scale
        disp_h = src_h * scale
        off_x = (width - disp_w) * 0.5
        off_y = (height - disp_h) * 0.5

        def map_xy(sx: int, sy: int) -> tuple[float, float]:
            nx = (sx - off_x) / disp_w * src_w
            ny = (sy - off_y) / disp_h * src_h
            nx = max(0.0, min(float(src_w - 1), nx))
            ny = max(0.0, min(float(src_h - 1), ny))
            return nx, ny

        def inject_rd(ev: int) -> None:
            etype = (ev >> 24) & 0xFF
            val = ev & 0xFFFFFF
            if etype == EV_MOUSE_MOVE:
                x, y = map_xy(val & 0x3FF, (val >> 10) & 0x3FF)
                rd_portal.call_sync(
                    "NotifyPointerMotionAbsolute",
                    GLib.Variant("(oa{sv}udd)", (session_handle, {}, node_id, x, y)),
                    Gio.DBusCallFlags.NONE, -1, None,
                )
            elif etype in (EV_MOUSE_L_DOWN, EV_MOUSE_L_UP, EV_MOUSE_R_DOWN, EV_MOUSE_R_UP, EV_MOUSE_M_DOWN, EV_MOUSE_M_UP):
                x, y = map_xy(val & 0x3FF, (val >> 10) & 0x3FF)
                rd_portal.call_sync(
                    "NotifyPointerMotionAbsolute",
                    GLib.Variant("(oa{sv}udd)", (session_handle, {}, node_id, x, y)),
                    Gio.DBusCallFlags.NONE, -1, None,
                )
                btn_map = {
                    EV_MOUSE_L_DOWN: (272, 1), EV_MOUSE_L_UP: (272, 0),
                    EV_MOUSE_R_DOWN: (273, 1), EV_MOUSE_R_UP: (273, 0),
                    EV_MOUSE_M_DOWN: (274, 1), EV_MOUSE_M_UP: (274, 0),
                }
                btn, state = btn_map[etype]
                rd_portal.call_sync(
                    "NotifyPointerButton",
                    GLib.Variant("(oa{sv}iu)", (session_handle, {}, btn, state)),
                    Gio.DBusCallFlags.NONE, -1, None,
                )
            elif etype in (EV_SCROLL_DOWN, EV_SCROLL_UP):
                steps = 1 if etype == EV_SCROLL_DOWN else -1
                rd_portal.call_sync(
                    "NotifyPointerAxisDiscrete",
                    GLib.Variant("(oa{sv}ui)", (session_handle, {}, 0, steps)),
                    Gio.DBusCallFlags.NONE, -1, None,
                )
            elif etype in (EV_KEY_DOWN, EV_KEY_UP):
                state = 1 if etype == EV_KEY_DOWN else 0
                code = val & 0xFF
                if code in SPECIAL_KEYS:
                    keysym = SPECIAL_KEYS[code][0]
                elif 0x20 <= code <= 0x7E:
                    keysym = code
                else:
                    return
                rd_portal.call_sync(
                    "NotifyKeyboardKeysym",
                    GLib.Variant("(oa{sv}iu)", (session_handle, {}, keysym, state)),
                    Gio.DBusCallFlags.NONE, -1, None,
                )

        srv, stop_ev = start_input_server(inject_rd)

    cmd = [
        "gst-launch-1.0", "-q",
        "pipewiresrc", f"fd={pw_fd}", f"path={node_id}", "!",
        "videoconvert", "!",
        "videoscale", "add-borders=true", "!",
        f"video/x-raw,format=xBGR,width={width},height={height},pixel-aspect-ratio=1/1", "!",
        "fdsink", "fd=1",
    ]
    try:
        stream_raw_stdout(cmd, width, height, extra_fds=(pw_fd,))
    finally:
        if stop_ev is not None:
            stop_ev.set()
        if srv is not None:
            srv.close()
        os.close(pw_fd)


def run_virtual(app_cmd: list[str], width: int, height: int, fps: int) -> None:
    if not shutil.which("Xvfb") or not shutil.which("xdotool"):
        raise SystemExit(
            "[vcap] 'virtual' mode needs Xvfb and xdotool.\n"
            "Install on Arch Linux:\n"
            "  sudo pacman -S xorg-server-xvfb xdotool"
        )

    disp = ":99"
    xvfb = subprocess.Popen(
        ["Xvfb", disp, "-screen", "0", f"{width}x{height}x24", "+extension", "GLX", "+render", "-noreset", "-ac"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    time.sleep(0.5)

    env = os.environ.copy()
    env["DISPLAY"] = disp
    # Force X11 backend for Qt/GTK/Electron/Mozilla apps inside Xvfb
    env.pop("WAYLAND_DISPLAY", None)
    env["GDK_BACKEND"] = "x11"
    env["QT_QPA_PLATFORM"] = "xcb"
    env["MOZ_ENABLE_WAYLAND"] = "0"
    env["MOZ_DBUS_REMOTE"] = "0"

    if not app_cmd:
        app_cmd = ["konsole"] if shutil.which("konsole") else ["xterm"]
    else:
        app_cmd = list(app_cmd)
        prog = os.path.basename(app_cmd[0])
        if prog in ("firefox", "firefox-esr", "librewolf"):
            if "--no-remote" not in app_cmd and "-no-remote" not in app_cmd:
                prof = "/tmp/tc_firefox_profile"
                os.makedirs(prof, exist_ok=True)
                app_cmd = [
                    app_cmd[0], "--no-remote", "--profile", prof,
                    "--width", str(width), "--height", str(height),
                    *app_cmd[1:],
                ]
        elif prog in ("chromium", "google-chrome", "google-chrome-stable", "brave"):
            if not any(a.startswith("--user-data-dir") for a in app_cmd):
                app_cmd = [
                    app_cmd[0],
                    "--user-data-dir=/tmp/tc_chrome_profile",
                    "--window-position=0,0",
                    f"--window-size={width},{height}",
                    *app_cmd[1:],
                ]

    print(f"[vcap-virtual] Starting {app_cmd} on DISPLAY={disp} ({width}x{height})", flush=True)
    app_proc = subprocess.Popen(app_cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def fit_windows() -> None:
        # Without a WM in Xvfb, move & resize newly mapped windows to fill the screen
        for _ in range(15):
            time.sleep(0.5)
            try:
                out = subprocess.check_output(
                    ["xdotool", "search", "--onlyvisible", "--name", ".*"],
                    env=env, stderr=subprocess.DEVNULL, text=True,
                )
                wids = [w.strip() for w in out.splitlines() if w.strip()]
                if wids:
                    for wid in wids:
                        subprocess.run(
                            ["xdotool", "windowmove", wid, "0", "0", "windowsize", wid, str(width), str(height), "windowfocus", wid],
                            env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                        )
                    return
            except Exception:
                pass

    threading.Thread(target=fit_windows, daemon=True).start()

    xdo = subprocess.Popen(
        ["xdotool", "-"],
        env=env,
        stdin=subprocess.PIPE,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        text=True,
        bufsize=1,
    )

    def xdo_send(line: str) -> None:
        if xdo.stdin is not None:
            xdo.stdin.write(line + "\n")
            xdo.stdin.flush()

    def inject_x11(ev: int) -> None:
        etype = (ev >> 24) & 0xFF
        val = ev & 0xFFFFFF
        if etype == EV_MOUSE_MOVE:
            x, y = val & 0x3FF, (val >> 10) & 0x3FF
            xdo_send(f"mousemove {x} {y}")
        elif etype in (EV_MOUSE_L_DOWN, EV_MOUSE_L_UP, EV_MOUSE_R_DOWN, EV_MOUSE_R_UP, EV_MOUSE_M_DOWN, EV_MOUSE_M_UP):
            x, y = val & 0x3FF, (val >> 10) & 0x3FF
            act_map = {
                EV_MOUSE_L_DOWN: ("mousedown", "1"), EV_MOUSE_L_UP: ("mouseup", "1"),
                EV_MOUSE_R_DOWN: ("mousedown", "3"), EV_MOUSE_R_UP: ("mouseup", "3"),
                EV_MOUSE_M_DOWN: ("mousedown", "2"), EV_MOUSE_M_UP: ("mouseup", "2"),
            }
            act, btn = act_map[etype]
            xdo_send(f"mousemove {x} {y} {act} {btn}")
        elif etype in (EV_SCROLL_DOWN, EV_SCROLL_UP):
            btn = "5" if etype == EV_SCROLL_DOWN else "4"
            xdo_send(f"click {btn}")
        elif etype in (EV_KEY_DOWN, EV_KEY_UP):
            act = "keydown" if etype == EV_KEY_DOWN else "keyup"
            code = val & 0xFF
            if code == 0x20:
                kname = "space"
            elif code in SPECIAL_KEYS:
                kname = SPECIAL_KEYS[code][1]
            elif 0x21 <= code <= 0x7E:
                kname = f"U{code:04X}"
            else:
                return
            xdo_send(f"{act} {kname}")

    srv, stop_ev = start_input_server(inject_x11)
    ffmpeg_cmd = [
        "ffmpeg", "-loglevel", "error",
        "-f", "x11grab", "-draw_mouse", "1",
        "-video_size", f"{width}x{height}",
        "-framerate", str(fps),
        "-i", disp,
        "-pix_fmt", "0bgr", "-f", "rawvideo", "-",
    ]
    try:
        stream_raw_stdout(ffmpeg_cmd, width, height)
    finally:
        stop_ev.set()
        srv.close()
        xdo.terminate()
        app_proc.terminate()
        xvfb.terminate()


def main() -> None:
    ap = argparse.ArgumentParser(description="Feed window/video frames + remote input to Symphony")
    ap.add_argument("mode", choices=["remote", "virtual", "window", "video", "test"], help="Capture mode")
    ap.add_argument("source", nargs="*", help="Video path (video mode) or app command (virtual mode)")
    ap.add_argument("--size", default="640x480", help="4:3 output size (default 640x480, max 1024x768)")
    ap.add_argument("--fps", type=int, default=30, help="Target FPS (default 30)")
    args = ap.parse_args()

    try:
        w_s, h_s = args.size.lower().split("x")
        width, height = int(w_s), int(h_s)
    except Exception:
        raise SystemExit(f"Invalid --size '{args.size}', expected WxH like 640x480")

    if width % 4 != 0 or width * 3 != height * 4 or width < 4 or width > 1024:
        raise SystemExit("Symphony Pixel32 requires 4:3 size with width=4*(n+1), up to 1024x768 (e.g. 320x240, 640x480, 800x600, 1024x768)")

    if args.mode == "test":
        run_test(width, height, args.fps)
    elif args.mode == "video":
        if not args.source:
            raise SystemExit("video mode requires a file path or /dev/video0")
        run_video(args.source[0], width, height, args.fps)
    elif args.mode == "window":
        run_wayland_portal(width, height, with_remote_input=False)
    elif args.mode == "remote":
        run_wayland_portal(width, height, with_remote_input=True)
    elif args.mode == "virtual":
        run_virtual(args.source, width, height, args.fps)


if __name__ == "__main__":
    main()
