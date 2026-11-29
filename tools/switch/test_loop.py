#!/usr/bin/env python3
"""Checks of the loop's readers, with no game and no console: python tools/switch/test_loop.py

The lines are today's runtime's as the console wrote them on 28 November 2026 (shortened), and the base's as its
sources format them (renut.py's header names the files).
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import renut  # noqa: E402
import report  # noqa: E402


def second(at, number, frames, chip, thread):
    return (f"  {at:.3f} [i] report: second {number}: {frames} frames, {frames - 5} on time, the longest 49 ms; a frame:"
            f" the graphics chip {chip} ms, the renderer's thread {thread} ms (0.1 waiting for the chip, 2.4 reading"
            f" textures, 0.0 compiling); the scene at 58% of its width; 977 draws in 17 segments, copied: 919 KB of"
            f" constants, 1001 KB of vertex data, 1996 KB of indices; presented 1.3 ms after it was finished, on screen"
            f" 0.0 ms\n")


def log(cpu=1020.0, gpu=460.8, frames=(40, 44, 48), closing=True):
    text = ("    0.000 [i] --- MW2 recompilation runtime (AW multiplayer (title update 17)) ---\n"
            f"    0.303 [i] clocks: CPU 1020.0 -> {cpu} MHz, GPU 307.2 -> {gpu} MHz, memory 1331.2 -> 1331.2 MHz"
            " (handheld, the console's own rates, asked of Horizon-OC's hoc-clk)\n"
            f"    0.307 [i] power: SoC 38 C, board 41 C, battery 14%, charger low power; CPU {cpu}, GPU {gpu},"
            " memory 1331.2 MHz\n"
            "   50.000 [i] report: second 30: 60 frames, 60 on time, the longest 17 ms; a frame: the graphics chip 5.0"
            " ms, the renderer's thread 4.0 ms (0.0 waiting for the chip, 0.0 reading textures, 0.0 compiling); 100"
            " draws in 3 segments, copied: 1 KB of constants, 1 KB of vertex data, 1 KB of indices; presented 1.0 ms"
            " after it was finished, on screen 0.0 ms\n")
    for index, rate in enumerate(frames):
        text += second(160.0 + index, 140 + index, rate, 18.7, 16.8)
    if closing:
        text += ("  220.886 [i] report: 7177 frames in 186 s, 4022 of them of the world\n"
                 "  220.886 [i] report: in play, 32.5 frames a second on average; the longest frame took 377 ms\n"
                 "  220.886 [i] report: in play, the game's threads in % of one processor thread: gpu ring consumer 71,"
                 " guest thread 3 64\n")
    return text


WINDOW = (158, 163)   # the three seconds of the match the lines have


class Report(unittest.TestCase):
    def test_window_and_figures(self):
        run = report.parse(log(), window=WINDOW)
        self.assertEqual([row.frames for row in run.seconds], [40, 44, 48])   # the lobby's second at 50 s is out
        self.assertAlmostEqual(run.fps, 44.0)
        self.assertAlmostEqual(run.fps_game, 32.5)
        self.assertAlmostEqual(run.chip_ms, 18.7)
        self.assertEqual(run.mode, "handheld")
        self.assertEqual(run.threads, "gpu ring consumer 71, guest thread 3 64")
        self.assertTrue(run.stock)
        self.assertEqual(run.faults, [])
        self.assertIn("against 60 fps", report.text_of(run))

    def test_overclocked_is_refused(self):
        for cpu, gpu in ((1785.0, 460.8), (1020.0, 921.6)):
            run = report.parse(log(cpu=cpu, gpu=gpu), window=WINDOW)
            self.assertFalse(run.stock)
            self.assertTrue(any(fault.startswith("not stock") for fault in run.faults))

    def test_no_clocks_is_not_called_stock(self):
        text = "".join(line + "\n" for line in log().splitlines() if "clocks:" not in line and "power:" not in line)
        self.assertIsNone(report.parse(text).stock)

    def test_a_minute_with_little_play_is_refused(self):
        run = report.parse(log(), window=(155, 213))
        self.assertTrue(any(fault.startswith("little play") for fault in run.faults))

    def test_unfinished_and_empty(self):
        self.assertTrue(any(fault.startswith("unfinished") for fault in report.parse(log(closing=False)).faults))
        empty = report.parse("")
        self.assertTrue(any(fault.startswith("no play") for fault in empty.faults))
        self.assertIsNone(empty.fps)

    def test_compare(self):
        slow = [report.parse(log(frames=(40, 40, 40)), window=WINDOW) for _ in range(2)]
        fast = [report.parse(log(frames=(50, 50, 50)), window=WINDOW) for _ in range(2)]
        text, verdict = report.compare(slow, fast)
        self.assertIn("better", verdict)
        self.assertIn("+10.0 fps", verdict)
        self.assertEqual(report.compare(slow, slow)[1], "no difference")
        bad = [report.parse(log(cpu=1785.0), window=WINDOW)]
        self.assertEqual(report.compare(slow[:1], bad)[1], "not a measurement")


MAIN = ("[renut] 10.0 s: 600 game frames (60.00 fps), render thread busy 9.10 ms a frame (600 frames), GPU 11.20 ms a"
        " frame (600 frames); 840000 draws, SharedConstants reused by 12 (banjo_renut_shared_dedupe)\n"
        "[renut] 10.0 s: 450 game frames (45.00 fps), render thread busy 19.00 ms a frame (450 frames), GPU 21.00 ms a"
        " frame (450 frames); 900000 draws, SharedConstants reused by 12 (banjo_renut_shared_dedupe)\n")
PROFILE = ("==== 10.0 s | mode: menu | game 60.0 fps | CPU total 150% (400% = 4 cores) | faults/s: emulated read 0\n"
           '-- thread 1 "Main": CPU 90.0% | priority 44, preferred core 0, mask 0x7\n'
           "     clocks: CPU 1785.0 MHz, GPU 76.8 MHz, memory 1331.2 MHz | process cores 3 (mask 0x7) | SoC 40.0 C,"
           " board 39.0 C\n"
           "==== 10.0 s | mode: gameplay | game 45.0 fps | CPU total 212% (400% = 4 cores) | faults/s: emulated read 0\n"
           '-- thread 1 "Main": CPU 96.0% | priority 44, preferred core 0, mask 0x7\n'
           '-- thread 2 "Render 82001234": CPU 80.5% | priority 44, preferred core 1, mask 0x7\n'
           "     audio: 0 client blocks mixed | console in handheld mode\n"
           "     clocks: CPU 1020.0 MHz, GPU 460.8 MHz, memory 1331.2 MHz | process cores 3 (mask 0x7) | SoC 40.0 C,"
           " board 39.0 C\n")


class Renut(unittest.TestCase):
    def test_run(self):
        run = renut.run(MAIN, PROFILE, window=(15, 25))
        self.assertEqual([row.frames for row in run.seconds], [45])
        self.assertAlmostEqual(run.renderer_ms, 19.0)
        self.assertAlmostEqual(run.chip_ms, 21.0)
        self.assertAlmostEqual(run.draws, 2000.0)
        self.assertEqual(run.threads, "Main 96, Render 80")
        self.assertEqual(run.mode, "handheld")
        self.assertEqual(run.clocks_seen["cpu"], [1020.0, 1020.0])   # the menu's boost clocks are outside the window
        self.assertTrue(run.stock)
        self.assertEqual(run.faults, [])

    def test_boost_in_the_window_is_refused(self):
        self.assertFalse(renut.run(MAIN, PROFILE.replace("mode: menu", "mode: gameplay"), window=(5, 25)).stock)

    def test_input_script(self):
        self.assertEqual(renut.input_script("8:start,60:a:0.2,110.0:ly+:2.4,112.5:rx-:0.5,120:rt:0.4"),
                         "8:START,60:A,110.0:LSUP@2.4,112.5:RSLEFT@0.5,120:RT@0.4")
        with self.assertRaises(ValueError):
            renut.input_script("3:home")

    def test_settings_file(self):
        base = 'log_level = "warn"\n# input_script = "x"\n[Video]\nvsync = true\n'
        text = renut.settings_file(base, {"log_level": "info", "input_script": "8:START", "log_file_writer": True})
        self.assertEqual(text.count("log_level"), 1)
        self.assertIn('log_level = "info"', text)
        self.assertLess(text.index('input_script = "8:START"'), text.index("[Video]"))
        self.assertIn("log_file_writer = true", text)


if __name__ == "__main__":
    unittest.main()
