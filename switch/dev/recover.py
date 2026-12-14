#!/usr/bin/env python3
"""Bring the Switch back to a running nxdev with no hands on the console.

Every step is checked against a screenshot (sys-botbase pixelPeek) before any
confirming button is pressed, so a misstep cannot start driving a real game:

  HOME menu -> close the running title -> select a game hbloader may take over
  (found by its picture, below) -> hold R + A on it (hbmenu title takeover)
  -> Y (netloader) -> nxlink nxdev.nro -> wait for 5555

The tile is found by what HOME shows, never by counting d-pad presses: HOME's
row gains and loses tiles (a game, a forwarder), wraps round, and puts the game
started last first, so no count of presses reaches the same tile twice.

  recover.py [--dry-run] [nxdev.nro]
      --dry-run (or NX_DRY_RUN=1) looks, and reports every button it would
      press and every program it would run; it presses and runs nothing.
  recover.py --home [--dry-run]
      only moves HOME's selection to the nearest known host game.
  recover.py --save-ref NAME [--host]
      adds the selected HOME tile, as a 16 x 16 colour thumbnail of its picture,
      to ref/home_tiles.json under NAME; --host marks a game hbloader may take
      over (a real game, never a forwarder).
"""
import argparse, base64, binascii, collections, io, json, os, socket, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bot import Bot  # noqa: E402
from PIL import Image, ImageChops, ImageStat  # noqa: E402

HOST = os.environ.get("NX_HOST", "192.168.1.242")
HERE = os.path.dirname(os.path.abspath(__file__))
REF = os.path.join(HERE, "ref")
NXDEV_NRO = os.path.join(HERE, "nxdev", "nxdev.nro")
NXLINK = os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "tools", "bin", "nxlink")
SHOTS = os.environ.get("NX_SHOTS", "/tmp")
# A dry run looks (screenshots, the running title) and says what it would press or run; it presses nothing.
DRY = os.environ.get("NX_DRY_RUN") == "1"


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


# ---- HOME's row of tiles --------------------------------------------------------
# 1280x720 capture. HOME shows five tiles, 198 px squares 231 px apart. The selected
# one has a white frame round its picture (5 px wide, 204 px square) and its name under
# it; the picture keeps its size, selected or not. Pictures are compared as 16 x 16
# colour thumbnails of the frame's inside (normalized cross-correlation): two different
# tiles score under 0.3, one tile, selected or not, 1.0.
FRAME, BAR, PITCH = 204, 5, 231
INSET, SIDE = 14, 16
ROW_LEFT, ROW_RIGHT = 40, 1240   # a tile whose frame does not fit between these is not shown
WHITE, COVER = 205, 204          # the frame's pixels: every channel >= WHITE; a bar of it: COVER/255 of a row
MATCH = 0.8
TILES = os.path.join(REF, "home_tiles.json")
Row = collections.namedtuple("Row", "names hosts selected")


def tap(b, btn, wait=0.25):
    """One click on the pad; in a dry run only the line saying it would be."""
    if DRY:
        log("DRY-RUN: would press", btn)
    else:
        b.click(btn, wait)


def _runs(values, lo, widths):
    """(first, last) of every run of `values` >= lo whose length is in `widths`."""
    out, start = [], None
    for i, v in enumerate(list(values) + [0]):
        if v >= lo and start is None:
            start = i
        elif v < lo and start is not None:
            if i - start in widths:
                out.append((start, i - 1))
            start = None
    return out


def _hd(img):
    img = img.convert("RGB")
    return img if img.size == (1280, 720) else img.resize((1280, 720))


def find_frame(img):
    """(left, top) of the white frame round HOME's selected tile, None when there is none: two
    vertical bars 199 px apart, and between them two horizontal ones 200 px apart."""
    r, g, b = _hd(img).split()
    white = ImageChops.darker(ImageChops.darker(r, g), b).point(lambda v: 255 if v >= WHITE else 0)
    apart = range(FRAME - BAR - 3, FRAME - BAR + 4)
    # rows 300-420 cut the vertical bars clear of the frame's rounded corners
    cols = white.crop((0, 300, 1280, 420)).resize((1280, 1), Image.BOX).tobytes()
    lefts = [s for s, _ in _runs(cols, COVER, range(3, 9))]
    for i, left in enumerate(lefts):
        if not any(x - left in apart for x in lefts[i + 1:]):
            continue
        rows = white.crop((left + 40, 0, left + 160, 720)).resize((1, 720), Image.BOX).tobytes()
        tops = [s for s, _ in _runs(rows, COVER, range(3, 9))]
        for j, top in enumerate(tops):
            if any(y - top in apart for y in tops[j + 1:]):
                return left, top
    return None


def _inside(img, left, top):
    return img.crop((left + INSET, top + INSET, left + FRAME - INSET, top + FRAME - INSET))


def _rgb(pic):
    """A picture as the bytes of its SIDE x SIDE colour thumbnail."""
    return pic.convert("RGB").resize((SIDE, SIDE), Image.BILINEAR).tobytes()


def _unit(raw):
    mean = sum(raw) / len(raw)
    v = [c - mean for c in raw]
    norm = sum(c * c for c in v) ** 0.5 or 1.0
    return [c / norm for c in v]


def load_tiles():
    """{name: (may be taken over, unit vector)} of the tiles in ref/home_tiles.json. It holds a colour
    thumbnail (16 x 16, base64) of each tile's picture, not the picture. "host": true is a game
    hbloader may take over (a real game, never a forwarder); the others are only named in what is
    reported. `recover.py --save-ref NAME [--host]` adds the selected tile."""
    with open(TILES) as f:
        return {n: (t["host"], _unit(base64.b64decode(t["rgb"]))) for n, t in json.load(f)["tiles"].items()}


def read_home_row(img, tiles=None):
    """Row(names, hosts, selected) of the tiles HOME shows, left to right: each one's name from ref/
    ('?' when its picture is not there), whether it may be taken over, and which one is selected.
    None when there is no selection frame."""
    tiles = load_tiles() if tiles is None else tiles
    img = _hd(img)
    found = find_frame(img)
    if found is None:
        return None
    left, top = found
    names, hosts, selected = [], [], None
    x = left - PITCH * ((left - ROW_LEFT) // PITCH)    # the row's first slot
    while x + FRAME <= ROW_RIGHT:
        pic = _inside(img, x, top)
        if ImageStat.Stat(pic.convert("L")).stddev[0] < 6:    # the panel's own grey: no tile here
            break
        vec, name, host, best = _unit(_rgb(pic)), "?", False, MATCH
        for n, (h, ref) in tiles.items():
            score = sum(p * q for p, q in zip(vec, ref))
            if score >= best:
                name, host, best = n, h, score
        if x == left:
            selected = len(names)
        names.append(name)
        hosts.append(host)
        x += PITCH
    return Row(names, hosts, selected) if selected is not None else None


def plan_to_host(row):
    """The d-pad buttons from the selected tile to the nearest host game (the left one of two as
    near): [] when the selected tile is one, None when no tile on screen is."""
    near = [(abs(i - row.selected), i) for i, host in enumerate(row.hosts) if host]
    if not near:
        return None
    i = min(near)[1]
    return ["DLEFT"] * (row.selected - i) if i < row.selected else ["DRIGHT"] * (i - row.selected)


def select_host_tile(look, press, dry_run=False, say=None, max_steps=12):
    """Move HOME's selection to a tile hbloader may take over. look() returns a screenshot of HOME
    (None when the screen is not HOME); press(btn) presses one d-pad button and waits for the
    selection to settle. Every press follows a new look and a new plan, so a press that did not
    register, or a row that scrolls, costs a round and not a wrong tile; after max_steps presses it
    gives up. A dry run presses nothing: it says which buttons it would press and returns whether the
    screen shows the way. True: a host tile is selected (dry run: one is in reach)."""
    say = say or log
    tiles = load_tiles()
    pressed = 0
    while True:
        row = None
        for _ in range(3):    # a frame caught between two tiles is not a row yet
            img = look()
            row = read_home_row(img, tiles) if img is not None else None
            if row is not None:
                break
            time.sleep(0.5)
        if row is None:
            say("HOME's row of tiles is not on screen: nothing pressed")
            return False
        say("HOME row:", " ".join(f"[{n}]" if i == row.selected else n for i, n in enumerate(row.names)))
        plan = plan_to_host(row)
        if plan == []:
            say(f"{row.names[row.selected]} is selected: a game hbloader may take over")
            return True
        if dry_run:
            if plan is None:
                say(f"DRY-RUN: no tile on screen may be taken over; would press DRIGHT up to {max_steps} times, looking each time")
                return False
            to = row.selected + (len(plan) if plan[0] == "DRIGHT" else -len(plan))
            say(f"DRY-RUN: would press {' '.join(plan)} to select {row.names[to]} (now {row.names[row.selected]})")
            return True
        if pressed >= max_steps:
            say(f"no host tile selected after {pressed} presses: stopping")
            return False
        press(plan[0] if plan else "DRIGHT")
        pressed += 1


def save_ref(img, name, host=False):
    """Add the selected tile to ref/home_tiles.json; None when HOME shows no selection frame."""
    found = find_frame(img)
    if found is None:
        return None
    try:
        with open(TILES) as f:
            data = json.load(f)
    except FileNotFoundError:
        data = {"tiles": {}}
    data["tiles"][name] = {"host": host, "rgb": base64.b64encode(_rgb(_inside(_hd(img), *found))).decode()}
    with open(TILES, "w") as f:
        json.dump(data, f, indent=1, sort_keys=True)
        f.write("\n")
    return TILES


def home_looker(scr):
    """look() for select_host_tile: a screenshot, kept as recover_tile<n>.jpg, and None unless it is HOME."""
    n = [0]

    def look():
        n[0] += 1
        img = scr.grab(f"recover_tile{n[0]}.jpg")
        return img if scr.is_home(img) else None

    return look


def title_running(b):
    tid = b.cmd("getTitleID", reply=True).decode(errors="replace").strip()
    return tid if tid and set(tid) - {"0"} and all(c in "0123456789abcdefABCDEF" for c in tid) else None


def goto_home(b, scr, tries=5):
    # HOME toggles between the menu and a suspended app, so re-check every press.
    for i in range(tries):
        if scr.is_home(scr.grab(f"recover_{i}.jpg")):
            return True
        if DRY:
            log(f"DRY-RUN: this is not HOME; would press HOME up to {tries} times, a screenshot after each")
            return False
        b.click("HOME", 3.0)
    return scr.is_home(scr.grab("recover_home.jpg"))


def launch_hbmenu(b, scr):
    look = home_looker(scr)

    for attempt in range(3):
        if not goto_home(b, scr):
            if DRY:
                return False
            for _ in range(3):  # lock screen after boot: any button x3
                b.click("ZL", 0.4)
            if not goto_home(b, scr):
                log("could not reach HOME menu")
                return False
        tid = title_running(b)
        if tid:
            log("closing running title", tid)
            tap(b, "X", 2.0)
            tap(b, "A", 5.0)  # "Close" is the default button of the dialog
            if DRY:
                log("DRY-RUN: HOME's tiles are read again once the title is closed")
            elif title_running(b) or not scr.is_home(scr.grab("recover_closed.jpg")):
                log("title still running after close")
                continue
        if not select_host_tile(look, lambda btn: b.click(btn, 0.6), DRY):
            return False
        log("launching hbmenu via title takeover (hold R + A)")
        if DRY:
            log("DRY-RUN: would hold R, press A, wait 5 s, release R and look for hbmenu")
            return True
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
    if not os.path.isfile(nro):
        log("the NRO to push is not there:", nro, "(make -C switch/dev/nxdev builds nxdev.nro)")
        return False
    log("waiting for sys-botbase...")
    if not wait_for(lambda: port_open(6000), 300, 3):
        log("sys-botbase not reachable; console may be off or stuck in hekate")
        return False
    time.sleep(2)
    b = Bot(HOST)
    scr = Screen(b)
    tap(b, "ZL", 1.0)  # attaches the virtual controller (first input is eaten)
    img = scr.grab("recover_start.jpg")
    at_hbmenu = scr.is_hbmenu(img)
    if not at_hbmenu and not launch_hbmenu(b, scr):
        b.close()
        return False
    if DRY:
        if at_hbmenu and scr.hbmenu_dialog(img):
            log("DRY-RUN: would press A to dismiss hbmenu's message box")
        log("DRY-RUN: would press Y, run", " ".join([NXLINK, "-a", HOST, nro]), "and wait up to 25 s for nxdev on 5555")
        b.close()
        return True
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
            r = subprocess.run([NXLINK, "-a", HOST, nro], capture_output=True, text=True, timeout=90)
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


def home(args):
    """--home / --save-ref: HOME's row alone, no takeover."""
    b = Bot(HOST)
    scr = Screen(b)
    look = home_looker(scr)

    try:
        if args.save_ref:
            img = look()
            path = save_ref(img, args.save_ref, args.host) if img is not None else None
            log("saved", path) if path else log("HOME is not showing a selected tile")
            return path is not None
        tap(b, "ZL", 1.0)  # attaches the virtual controller (first input is eaten)
        return select_host_tile(look, lambda btn: b.click(btn, 0.6), DRY)
    finally:
        b.close()


def main(argv=None):
    global DRY
    ap = argparse.ArgumentParser(description="Bring the Switch back to a running nxdev, no hands on the console.")
    ap.add_argument("nro", nargs="?", default=NXDEV_NRO, help="the NRO nxlink pushes (nxdev's)")
    ap.add_argument("--dry-run", action="store_true", help="look only: report every button it would press, run nothing")
    ap.add_argument("--home", action="store_true", help="only move HOME's selection to a host game's tile")
    ap.add_argument("--save-ref", metavar="NAME", help="add the selected HOME tile to ref/home_tiles.json as NAME")
    ap.add_argument("--host", action="store_true", help="with --save-ref: a game hbloader may take over")
    args = ap.parse_args(argv)
    DRY = DRY or args.dry_run
    if args.home or args.save_ref:
        return 0 if home(args) else 1
    return 0 if recover(args.nro) else 1


if __name__ == "__main__":
    sys.exit(main())
