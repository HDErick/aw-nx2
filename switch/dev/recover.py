#!/usr/bin/env python3
"""Bring the Switch back to a running nxdev with no hands on the console.

Every step is checked against a screenshot (sys-botbase pixelPeek) before any
confirming button is pressed, so a misstep cannot start driving a real game:

  HOME menu -> close the running title -> hold R + A on the first tile
  (hbmenu title takeover) -> Y (netloader) -> nxlink nxdev.nro -> wait for 5555
"""
import binascii, io, os, shlex, socket, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bot import Bot  # noqa: E402
from PIL import Image  # noqa: E402

HOST = os.environ.get("NX_HOST", "192.168.1.242")
HERE = os.path.dirname(os.path.abspath(__file__))
REF = os.path.join(HERE, "ref")
# NXDEV_NRO and NXLINK say where they are on another machine: from Windows nxlink is WSL's
# (NXLINK="wsl -d Ubuntu-24.04 -u root -- /opt/devkitpro/tools/bin/nxlink", and the NRO's path as WSL sees it).
NXDEV_NRO = os.environ.get("NXDEV_NRO") or os.path.join(HERE, "nxdev", "nxdev.nro")
NXLINK = shlex.split(os.environ.get("NXLINK", "")) or [
    os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "tools", "bin", "nxlink")]
SHOTS = os.environ.get("NX_SHOTS", "/tmp")


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def port_open(port, timeout=1.5):
    try:
        socket.create_connection((HOST, port), timeout=timeout).close()
        return True
    except OSError:
        return False


def nxdev_alive():
    try:
        s = socket.create_connection((HOST, 5555), timeout=3)
        s.settimeout(5)
        s.sendall(b"INFO\n")
        ok = b"firmware" in s.recv(4096)
        s.sendall(b"BYE\n")
        s.close()
        return ok
    except OSError:
        return False


def wait_for(fn, secs, step=1.0):
    end = time.time() + secs
    while time.time() < end:
        if fn():
            return True
        time.sleep(step)
    return False


class Screen:
    def __init__(self, bot):
        self.b = bot
        self.sig = Image.open(os.path.join(REF, "hbmenu_sig.png")).convert("L")
        self.okbox = Image.open(os.path.join(REF, "hbmenu_okbox.png")).convert("L")

    def grab(self, name=None):
        raw = binascii.unhexlify(self.b.cmd("pixelPeek", reply=True))
        if name:
            with open(os.path.join(SHOTS, name), "wb") as f:
                f.write(raw)
        return Image.open(io.BytesIO(raw)).convert("RGB")

    @staticmethod
    def avg(img, x, y, r=6):
        px = [img.getpixel((i, j)) for i in range(x - r, x + r) for j in range(y - r, y + r)]
        return tuple(sum(c[k] for c in px) // len(px) for k in range(3))

    @staticmethod
    def ncc(img, ref, box):
        # Normalized cross-correlation: insensitive to the dimming of dialogs.
        a, b = img.convert("L").crop(box).tobytes(), ref.tobytes()
        n = len(a)
        ma, mb = sum(a) / n, sum(b) / n
        num = da = db = 0.0
        for x, y in zip(a, b):
            dx, dy = x - ma, y - mb
            num += dx * dy; da += dx * dx; db += dy * dy
        return num / ((da * db) ** 0.5 + 1e-9)

    def is_home(self, img):
        # Bottom bar circles (red news, yellow eShop, blue album) on dark grey.
        r, y, bl, bg = (self.avg(img, 440, 617), self.avg(img, 540, 617),
                        self.avg(img, 640, 617), self.avg(img, 640, 140))
        return (r[0] - r[1] > 45 and r[0] - r[2] > 45 and y[0] - y[2] > 50
                and y[1] - y[2] > 35 and bl[2] - bl[0] > 25
                and all(12 < c < 60 for c in bg))

    def is_hbmenu(self, img):
        return self.ncc(img, self.sig, (30, 30, 240, 90)) > 0.8

    def hbmenu_dialog(self, img):
        return self.ncc(img, self.okbox, (255, 436, 1025, 506)) > 0.8


def title_running(b):
    tid = b.cmd("getTitleID", reply=True).decode(errors="replace").strip()
    return tid if tid and set(tid) - {"0"} and all(c in "0123456789abcdefABCDEF" for c in tid) else None


def goto_home(b, scr, tries=5):
    # HOME toggles between the menu and a suspended app, so re-check every press.
    for i in range(tries):
        if scr.is_home(scr.grab(f"recover_{i}.jpg")):
            return True
        b.click("HOME", 3.0)
    return scr.is_home(scr.grab("recover_home.jpg"))


def launch_hbmenu(b, scr):
    for attempt in range(3):
        if not goto_home(b, scr):
            for _ in range(3):  # lock screen after boot: any button x3
                b.click("ZL", 0.4)
            if not goto_home(b, scr):
                log("could not reach HOME menu")
                return False
        tid = title_running(b)
        if tid:
            log("closing running title", tid)
            b.click("X", 2.0)
            b.click("A", 5.0)  # "Close" is the default button of the dialog
            if title_running(b) or not scr.is_home(scr.grab("recover_closed.jpg")):
                log("title still running after close")
                continue
        for _ in range(4):
            b.click("DLEFT", 0.3)
        log("launching hbmenu via title takeover (hold R + A)")
        b.press("R")
        time.sleep(0.4)
        b.click("A", 0.2)
        time.sleep(5.0)
        b.release("R")
        for _ in range(10):
            img = scr.grab("recover_hbmenu.jpg")
            if scr.is_hbmenu(img):
                log("hbmenu is up")
                return True
            time.sleep(1.0)
        log("hbmenu not detected (real game launched?), retrying")
    return False


def recover(nro=NXDEV_NRO):
    if nxdev_alive():
        log("nxdev already alive")
        return True
    log("waiting for sys-botbase...")
    if not wait_for(lambda: port_open(6000), 300, 3):
        log("sys-botbase not reachable; console may be off or stuck in hekate")
        return False
    time.sleep(2)
    b = Bot(HOST)
    scr = Screen(b)
    b.click("ZL", 1.0)  # attaches the virtual controller (first input is eaten)
    img = scr.grab("recover_start.jpg")
    if not scr.is_hbmenu(img) and not launch_hbmenu(b, scr):
        b.close()
        return False
    ok = False
    for attempt in range(6):
        img = scr.grab(f"recover_nx_{attempt}.jpg")
        if not scr.is_hbmenu(img):
            log("left hbmenu unexpectedly")
            break
        if scr.hbmenu_dialog(img):
            log("dismissing hbmenu message box")
            b.click("A", 1.0)
        b.click("Y", 2.5)
        # Never probe 28280 with a bare connect: hbmenu's netloader accepts it
        # as the client, reads EOF and errors out ("Error getting name length").
        log("nxlink", os.path.basename(nro), "attempt", attempt)
        try:
            r = subprocess.run(NXLINK + ["-a", HOST, nro], capture_output=True, text=True, timeout=90)
            msg = (r.stdout + r.stderr).strip().splitlines()
            log("  nxlink rc", r.returncode, msg[-1] if msg else "")
        except subprocess.TimeoutExpired:
            log("  nxlink timed out")
        if wait_for(nxdev_alive, 25, 1.5):
            ok = True
            break
    b.close()
    log("nxdev alive" if ok else "nxdev did not come up")
    return ok


if __name__ == "__main__":
    sys.exit(0 if recover(sys.argv[1] if len(sys.argv) > 1 else NXDEV_NRO) else 1)
