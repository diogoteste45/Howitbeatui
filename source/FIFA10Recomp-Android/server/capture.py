"""Phase 0 capture server for the FIFA 10 recomp.

Listens on the Blaze/redirector port(s), accepts every TCP connection the game opens,
never answers, and logs every byte received (hex + ASCII) to server/logs/capture_<time>.log.
Also logs UDP datagrams on the same ports.

Run:  python server/capture.py [--ports 42127,42128,10041] [--host 0.0.0.0]
Then start the game with:  game/run.ps1 -Online
"""
import argparse
import datetime
import os
import socket
import sys
import threading

LOG_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "logs")
_lock = threading.Lock()
_log = None


def log(msg):
    line = f"[{datetime.datetime.now().strftime('%H:%M:%S.%f')[:-3]}] {msg}"
    with _lock:
        print(line, flush=True)
        _log.write(line + "\n")
        _log.flush()


def hexdump(data, width=16):
    out = []
    for i in range(0, len(data), width):
        chunk = data[i:i + width]
        hx = " ".join(f"{b:02X}" for b in chunk)
        asc = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        out.append(f"    {i:06X}  {hx:<{width * 3}} {asc}")
    return "\n".join(out)


def handle_tcp(conn, addr, port):
    log(f"TCP {port}: connection from {addr[0]}:{addr[1]}")
    total = 0
    try:
        conn.settimeout(120)
        while True:
            data = conn.recv(65536)
            if not data:
                break
            total += len(data)
            log(f"TCP {port}: <- {len(data)} bytes from {addr[0]}:{addr[1]}\n{hexdump(data)}")
    except socket.timeout:
        log(f"TCP {port}: idle timeout")
    except OSError as e:
        log(f"TCP {port}: {e}")
    finally:
        conn.close()
        log(f"TCP {port}: closed {addr[0]}:{addr[1]} after {total} bytes")


def tcp_listener(host, port):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((host, port))
    s.listen(16)
    log(f"listening TCP {host}:{port}")
    while True:
        conn, addr = s.accept()
        threading.Thread(target=handle_tcp, args=(conn, addr, port), daemon=True).start()


def udp_listener(host, port):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((host, port))
    log(f"listening UDP {host}:{port}")
    while True:
        data, addr = s.recvfrom(65536)
        log(f"UDP {port}: <- {len(data)} bytes from {addr[0]}:{addr[1]}\n{hexdump(data)}")


def main():
    global _log
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--ports", default="42100,42127,42128,42129,42130,10041,10071,80,443")
    args = ap.parse_args()
    os.makedirs(LOG_DIR, exist_ok=True)
    path = os.path.join(LOG_DIR, f"capture_{datetime.datetime.now():%Y%m%d_%H%M%S}.log")
    _log = open(path, "w", encoding="utf-8")
    log(f"capture log: {path}")
    for p in (int(x) for x in args.ports.split(",") if x):
        for fn in (tcp_listener, udp_listener):
            try:
                threading.Thread(target=fn, args=(args.host, p), daemon=True).start()
            except OSError as e:
                log(f"cannot listen on {p}: {e}")
    try:
        threading.Event().wait()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    sys.exit(main())
