#!/usr/bin/env python3
"""Localhost TCP <-> PTY (/bin/bash) bridge for Symphony bash_term.asm.

Usage:
    python3 tools/bash_tcp_bridge.py [port]   # default port: 2324
"""
import fcntl
import os
import pty
import select
import signal
import socket
import struct
import sys
import termios

HOST = "127.0.0.1"
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 2324
ROWS, COLS = 40, 96


def set_winsize(fd: int, rows: int, cols: int) -> None:
    winsize = struct.pack("HHHH", rows, cols, 0, 0)
    fcntl.ioctl(fd, termios.TIOCSWINSZ, winsize)


def handle_client(conn: socket.socket, addr) -> None:
    print(f"[bridge] Symphony connected from {addr}")
    pid, master_fd = pty.fork()
    if pid == 0:
        env = os.environ.copy()
        env["TERM"] = "xterm-256color"
        env["COLORTERM"] = "truecolor"
        env["COLUMNS"] = str(COLS)
        env["LINES"] = str(ROWS)
        env["PS1"] = r"\[\e[1;32m\]symphony\[\e[0m\]:\[\e[1;36m\]\w\[\e[0m\]\$ "
        os.execvpe("/bin/bash", ["/bin/bash", "--norc", "-i"], env)

    set_winsize(master_fd, ROWS, COLS)
    conn.setblocking(False)
    try:
        while True:
            r, _, _ = select.select([conn, master_fd], [], [], 0.2)
            if conn in r:
                try:
                    data = conn.recv(1024)
                except OSError:
                    break
                if not data:
                    break
                os.write(master_fd, data)
            if master_fd in r:
                try:
                    out = os.read(master_fd, 4096)
                except OSError:
                    break
                if not out:
                    break
                conn.sendall(out)
    finally:
        print(f"[bridge] Symphony disconnected")
        try:
            os.close(master_fd)
        except OSError:
            pass
        try:
            os.kill(pid, signal.SIGHUP)
            os.waitpid(pid, 0)
        except OSError:
            pass
        conn.close()


def main() -> None:
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((HOST, PORT))
    srv.listen(1)
    print(f"[bridge] Listening on {HOST}:{PORT} for Symphony bash_term.asm ...")
    try:
        while True:
            conn, addr = srv.accept()
            handle_client(conn, addr)
    except KeyboardInterrupt:
        print("\n[bridge] Bye.")
    finally:
        srv.close()


if __name__ == "__main__":
    main()
