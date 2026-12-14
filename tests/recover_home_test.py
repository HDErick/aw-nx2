"""The Switch's HOME row of tiles (switch/dev/recover.py): the selected tile is found by its white frame, every
tile is named by its picture, and the selection is walked to a game hbloader may take over whatever the tiles'
number and order are -- the hbmenu takeover had pressed DLEFT four times, which is the first tile only while
HOME has four. HOME is drawn here from the thumbnails in switch/dev/ref/home_tiles.json; no console is reached."""
import base64
import importlib.util
import io
import random
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("recover", ROOT / "switch/dev/recover.py")
recover = importlib.util.module_from_spec(spec)
spec.loader.exec_module(recover)

KNOWN = recover.load_tiles()
SIDE = recover.SIDE


def known_picture(name):
    """A known tile's picture as far as the thumbnail goes: the 16 x 16 colours of ref/home_tiles.json."""
    import json
    raw = base64.b64decode(json.loads(Path(recover.TILES).read_text())["tiles"][name]["rgb"])
    return Image.frombytes("RGB", (SIDE, SIDE), raw)


def unknown_picture(seed):
    """A tile the thumbnails do not know: random colour blocks."""
    rnd = random.Random(seed)
    return Image.frombytes("RGB", (SIDE, SIDE), bytes(rnd.randrange(256) for _ in range(SIDE * SIDE * 3)))


def home(pictures, selected):
    """HOME as the console draws it (1280x720): the dark grey screen, the panel, the tiles' pictures 198 px wide
    231 px apart and the white frame, 5 px wide and 204 px square, round the selected one."""
    img = Image.new("RGB", (1280, 720), (30, 30, 30))
    draw = ImageDraw.Draw(img)
    draw.rounded_rectangle((35, 150, 1245, 522), 24, fill=(52, 52, 52))
    for k, pic in enumerate(pictures):
        img.paste(pic.resize((198, 198), Image.BILINEAR), (79 + 231 * k, 261))
    x = 76 + 231 * selected
    draw.rectangle((x, 258, x + 203, 461), outline=(255, 255, 255), width=5)
    return img


class Console:
    """HOME's row for select_host_tile: five tiles are on screen, the d-pad moves the selection by one and the row
    wraps round and scrolls when there are more."""

    def __init__(self, pictures, selected):
        self.pictures, self.selected, self.first, self.pressed = pictures, selected, 0, []

    def look(self):
        return home(self.pictures[self.first:self.first + 5], self.selected - self.first)

    def press(self, btn):
        assert btn in ("DLEFT", "DRIGHT"), f"{btn}: only the d-pad moves the selection"
        self.pressed.append(btn)
        self.selected = (self.selected + (1 if btn == "DRIGHT" else -1)) % len(self.pictures)
        self.first = min(max(self.first, self.selected - 4), self.selected)
        self.first = min(self.first, max(len(self.pictures) - 5, 0))


def names(*tiles):
    return [known_picture(t) if isinstance(t, str) else unknown_picture(t) for t in tiles]


ROW5 = ("mk8d", "aw", "sports", "sphaira", "smash")      # the console's HOME on 14 December
ROW4 = ("mk8d", "sports", "sphaira", "smash")            # and before the AW forwarder's tile


class FindingTiles(unittest.TestCase):
    def test_the_known_tiles_are_told_apart(self):
        self.assertEqual({n for n, (host, _) in KNOWN.items() if host}, {"mk8d", "smash"})
        for a in KNOWN:
            for b in KNOWN:
                score = sum(p * q for p, q in zip(KNOWN[a][1], KNOWN[b][1]))
                self.assertGreater(score, 0.99) if a == b else self.assertLess(score, 0.4, (a, b))

    def test_each_selection_is_found_with_every_tile_named(self):
        for selected in range(5):
            row = recover.read_home_row(home(names(*ROW5), selected), KNOWN)
            self.assertEqual((row.names, row.selected), (list(ROW5), selected))
            self.assertEqual(row.hosts, [True, False, False, False, True])

    def test_a_row_of_fewer_tiles_ends_at_the_panel(self):
        row = recover.read_home_row(home(names("aw", "sports", "mk8d"), 1), KNOWN)
        self.assertEqual((row.names, row.selected), (["aw", "sports", "mk8d"], 1))

    def test_a_tile_not_in_the_file_is_not_a_host(self):
        row = recover.read_home_row(home(names(11, "aw", "mk8d", 12), 0), KNOWN)
        self.assertEqual((row.names, row.hosts), (["?", "aw", "mk8d", "?"], [False, False, True, False]))
        self.assertNotIn("?", {n for n, (_, _) in KNOWN.items()})
        self.assertLess(max(sum(p * q for p, q in zip(KNOWN[n][1], recover._unit(recover._rgb(unknown_picture(s)))))
                            for n in KNOWN for s in (11, 12)), recover.MATCH)

    def test_no_frame_no_row(self):
        self.assertIsNone(recover.find_frame(Image.new("RGB", (1280, 720), (30, 30, 30))))
        pic = home(names(*ROW5), 0)
        ImageDraw.Draw(pic).rectangle((76, 258, 279, 461), outline=(52, 52, 52), width=7)   # the frame painted over
        self.assertIsNone(recover.read_home_row(pic, KNOWN))

    def test_the_frame_survives_the_jpeg_of_a_screenshot(self):
        for quality in (85, 50, 30):
            buf = io.BytesIO()
            home(names(*ROW5), 3).save(buf, "JPEG", quality=quality)
            row = recover.read_home_row(Image.open(io.BytesIO(buf.getvalue())), KNOWN)
            self.assertEqual((row.names, row.selected), (list(ROW5), 3), quality)

    def test_a_screenshot_of_another_size_is_read_as_1280_by_720(self):
        small = home(names(*ROW5), 1).resize((640, 360), Image.LANCZOS)
        self.assertEqual(recover.read_home_row(small, KNOWN).selected, 1)


class Walking(unittest.TestCase):
    def setUp(self):
        sleep = mock.patch.object(recover.time, "sleep")
        sleep.start()
        self.addCleanup(sleep.stop)

    def walk(self, row, selected, **kw):
        console, said = Console(names(*row), selected), []
        ok = recover.select_host_tile(console.look, console.press, say=lambda *a: said.append(" ".join(map(str, a))), **kw)
        return ok, console, said

    def test_the_plan_from_every_tile_of_todays_row(self):
        plans = {0: [], 1: ["DLEFT"], 2: ["DLEFT", "DLEFT"], 3: ["DRIGHT"], 4: []}
        for selected, plan in plans.items():
            row = recover.read_home_row(home(names(*ROW5), selected), KNOWN)
            self.assertEqual(recover.plan_to_host(row), plan, selected)

    def test_every_start_ends_on_a_host_with_four_tiles_and_with_five(self):
        for row in (ROW4, ROW5, ("aw",) + ROW4, ROW5[1:] + ROW5[:1]):
            for selected in range(len(row)):
                ok, console, _ = self.walk(row, selected)
                self.assertTrue(ok, (row, selected))
                self.assertIn(row[console.selected], ("mk8d", "smash"), (row, selected))
                near = min(abs(i - selected) for i, tile in enumerate(row) if tile in ("mk8d", "smash"))
                self.assertEqual(len(console.pressed), near, (row, selected))    # no press more than the way there

    def test_the_forwarder_is_never_the_one_taken_over(self):
        for selected in range(5):
            _, console, _ = self.walk(ROW5, selected)
            self.assertNotEqual(ROW5[console.selected], "aw")
        _, console, _ = self.walk(ROW5, 1)       # the console of 14 December: on AW after four DLEFT from tile 1
        self.assertEqual((ROW5[console.selected], console.pressed), ("mk8d", ["DLEFT"]))

    def test_a_host_far_off_in_a_row_that_scrolls_is_looked_for(self):
        row = ("aw", "sphaira", "sports", 21, 22, 23, 24, "mk8d")
        ok, console, said = self.walk(row, 0)
        self.assertTrue(ok)
        self.assertEqual((console.selected, console.pressed), (7, ["DRIGHT"] * 7))

    def test_without_a_host_it_stops_after_max_steps_and_took_nothing_over(self):
        ok, console, said = self.walk(("aw", "sports", "sphaira"), 0, max_steps=4)
        self.assertFalse(ok)
        self.assertEqual(console.pressed, ["DRIGHT"] * 4)
        self.assertIn("stopping", said[-1])

    def test_a_dry_run_presses_nothing_and_says_what_it_would(self):
        ok, console, said = self.walk(ROW5, 1, dry_run=True)
        self.assertTrue(ok)
        self.assertEqual(console.pressed, [])
        self.assertEqual(said[-1], "DRY-RUN: would press DLEFT to select mk8d (now aw)")
        ok, console, said = self.walk(ROW5, 2, dry_run=True)
        self.assertIn("would press DLEFT DLEFT to select mk8d", said[-1])
        ok, console, said = self.walk(("aw", "sports"), 0, dry_run=True)
        self.assertFalse(ok)
        self.assertEqual(console.pressed, [])
        ok, console, said = self.walk(ROW5, 0, dry_run=True)
        self.assertTrue(ok)
        self.assertIn("mk8d is selected", said[-1])

    def test_a_screen_that_is_not_home_gets_no_press(self):
        pressed, said = [], []
        ok = recover.select_host_tile(lambda: None, pressed.append, say=lambda *a: said.append(a))
        self.assertFalse(ok)
        self.assertEqual(pressed, [])

    def test_a_press_that_does_not_register_costs_a_round_not_a_wrong_tile(self):
        console = Console(names(*ROW5), 1)
        dropped = []

        def press(btn):
            if not dropped:
                dropped.append(btn)
                return
            console.press(btn)

        said = []
        self.assertTrue(recover.select_host_tile(console.look, press, say=lambda *a: said.append(a)))
        self.assertEqual((ROW5[console.selected], dropped, console.pressed), ("mk8d", ["DLEFT"], ["DLEFT"]))


class KnownTilesFile(unittest.TestCase):
    def test_save_ref_adds_a_tile_that_is_then_named_and_hosts_are_kept_apart(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "home_tiles.json"
            path.write_text(Path(recover.TILES).read_text())
            with mock.patch.object(recover, "TILES", str(path)):
                shot = home(names(31, "aw", "sports"), 0)
                self.assertEqual(recover.save_ref(shot, "newgame", host=True), str(path))
                tiles = recover.load_tiles()
                self.assertTrue(tiles["newgame"][0])
                self.assertEqual(set(tiles) - set(KNOWN), {"newgame"})
                row = recover.read_home_row(shot, tiles)
                self.assertEqual((row.names, row.hosts), (["newgame", "aw", "sports"], [True, False, False]))
                self.assertIsNone(recover.save_ref(Image.new("RGB", (1280, 720)), "nothing"))


if __name__ == "__main__":
    unittest.main()
