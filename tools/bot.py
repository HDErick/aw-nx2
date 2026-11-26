#!/usr/bin/env python3
"""sys-botbase helper: screenshots and controller input for the Switch (TCP 6000)."""
import argparse, binascii, os, socket, sys, time

HOST = os.environ.get("NX_HOST", "192.168.1.242")
PORT = 6000


class Bot:
    def __init__(self, host=HOST, timeout=15):
        self.s = socket.create_connection((host, PORT), timeout=timeout)

    def cmd(self, c, reply=False):
        self.s.sendall(c.encode() + b"\r\n")
        if not reply:
            return None
        buf = b""
        while not buf.endswith(b"\n"):
            d = self.s.recv(1 << 20)
            if not d:
                break
            buf += d
        return buf.strip()

    def shot(self, path):
        data = binascii.unhexlify(self.cmd("pixelPeek", reply=True))
        with open(path, "wb") as f:
            f.write(data)
        return len(data)

    def click(self, btn, wait=0.25):
        self.cmd(f"click {btn}")
        time.sleep(wait)

    def press(self, btn):
        self.cmd(f"press {btn}")

    def release(self, btn):
        self.cmd(f"release {btn}")

    def close(self):
        self.s.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=HOST)
    sub = ap.add_subparsers(dest="op", required=True)
    p = sub.add_parser("shot"); p.add_argument("out")
    p = sub.add_parser("click"); p.add_argument("buttons", nargs="+")
    p = sub.add_parser("hold"); p.add_argument("hold"); p.add_argument("click"); p.add_argument("--secs", type=float, default=1.5)
    sub.add_parser("version")
    sub.add_parser("raw").add_argument("line")
    a = ap.parse_args()
    b = Bot(a.host)
    if a.op == "shot":
        print(f"{b.shot(a.out)} bytes -> {a.out}")
    elif a.op == "click":
        for x in a.buttons:
            if x.replace(".", "").isdigit():
                time.sleep(float(x))
            else:
                b.click(x)
    elif a.op == "hold":
        b.press(a.hold); time.sleep(0.3)
        b.click(a.click); time.sleep(a.secs)
        b.release(a.hold)
    elif a.op == "version":
        print(b.cmd("getVersion", reply=True).decode())
    elif a.op == "raw":
        r = b.cmd(a.line, reply=True)
        print(r[:400])
    b.close()


if __name__ == "__main__":
    main()
