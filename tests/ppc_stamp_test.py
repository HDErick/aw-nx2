"""The stamp that ties a recompiled ppc_* tree to the tools that made it, and the
link-time look at the counter read it is about (switch/ppc_stamp.sh,
switch/check_timebase.sh). Before the stamp switch/build.sh skipped the recompile
whenever the folder existed, so updating from v0.3.3 by `git pull` plus the same
setup.sh relinked game code whose mftb still read the ARM counter raw -- and CNTVCT
is not enabled for the Switch's homebrew context, so the program trapped at its
start. A fake repository and a fake objdump: no game, no console, no toolchain."""
import hashlib
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
STAMP_SH = ROOT / "switch" / "ppc_stamp.sh"
GUARD_SH = ROOT / "switch" / "check_timebase.sh"
VERSION = "2"
COMMIT = "ddd128bcca99fe8bfbb99bea583c972351fa6ace"
NO_STAMP = ("The recompiled game code in {f} has no .recomp-stamp: an older version of the tools "
            "made it, or a recompile stopped part-way; making it again (about 5 minutes).")
OLDER = ("The recompiled game code in {f} was made by an older version of the tools; "
         "making it again (about 5 minutes).")


def run(cmd, env=None, **kwargs):
    e = dict(os.environ)
    e.update(env or {})
    return subprocess.run(cmd, capture_output=True, text=True, env=e, **kwargs)


def fake_objdump(dir, body):
    """An objdump that prints `body`'s shell as its disassembly (and exits with its status)."""
    p = Path(dir) / "objdump"
    p.write_text("#!/bin/sh\n" + body + "\n")
    p.chmod(0o755)
    return p


class FakeRepo:
    """The repository's part of the stamp's decision: build.sh's two lines, the
    patch, and the real ppc_stamp.sh working over them."""

    def __init__(self, path):
        self.path = Path(path)
        (self.path / "patches").mkdir(parents=True)
        patch = "the repository's patch to the recompiler\n"
        (self.path / "patches/xenonrecomp-mw2.patch").write_text(patch)
        self.patch_sha = hashlib.sha256(patch.encode()).hexdigest()
        (self.path / "build.sh").write_text(f"RECOMP_STAMP_VERSION={VERSION}\nXENON_COMMIT={COMMIT}\n")
        (self.path / "switch").mkdir()
        shutil.copy(STAMP_SH, self.path / "switch" / "ppc_stamp.sh")

    def ppc(self, name):
        d = self.path / name
        d.mkdir(parents=True, exist_ok=True)
        return d

    def stamp_sh(self):
        return str(self.path / "switch" / "ppc_stamp.sh")

    def need(self, ppc):
        return run(["bash", self.stamp_sh(), "need", str(self.path), str(ppc)])

    def write(self, ppc):
        r = run(["bash", self.stamp_sh(), "write", str(self.path), str(ppc)])
        r.check_returncode()
        return ppc / ".recomp-stamp"


class StampTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.repo = FakeRepo(tmp.name)
        self.ppc = self.repo.ppc("ppc_aw_mp_tu17")

    def test_a_folder_that_is_not_there_needs_no_explaining(self):
        r = self.repo.need(self.repo.path / "ppc_aw")   # never made: silent, recompile
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, "")

    def test_a_current_folder_is_skipped_in_silence(self):
        self.repo.write(self.ppc)
        r = self.repo.need(self.ppc)                    # exit 1: build.sh keeps its skip
        self.assertEqual(r.returncode, 1)
        self.assertEqual(r.stdout, "")

    def test_the_stamp_is_the_three_facts(self):
        stamp = self.repo.write(self.ppc)
        self.assertEqual(stamp.read_text(),
                         f"stamp {VERSION}\nrecompiler {COMMIT}\nrecompiler-patch {self.repo.patch_sha}\n")
        self.assertFalse((self.ppc / ".recomp-stamp.tmp").exists())

    def test_a_folder_with_no_stamp_is_made_again(self):
        r = self.repo.need(self.ppc)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, NO_STAMP.format(f="ppc_aw_mp_tu17") + "\n")

    def test_an_older_stamp_says_older_tools(self):
        stamp = self.repo.write(self.ppc)
        stamp.write_text(stamp.read_text().replace(f"stamp {VERSION}", "stamp 1"))
        r = self.repo.need(self.ppc)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, OLDER.format(f="ppc_aw_mp_tu17") + "\n")

    def test_a_changed_patch_makes_the_tree_stale_too(self):
        self.repo.write(self.ppc)
        (self.repo.path / "patches/xenonrecomp-mw2.patch").write_text("the patch grew a line\n")
        r = self.repo.need(self.ppc)
        self.assertEqual(r.returncode, 0)
        self.assertIn("older version of the tools", r.stdout)

    def test_a_stamp_with_windows_line_endings_is_current(self):
        stamp = self.repo.write(self.ppc)
        stamp.write_bytes(stamp.read_text().replace("\n", "\r\n").encode())
        self.assertEqual(self.repo.need(self.ppc).returncode, 1)

    def whole_tree(self, source):
        (self.ppc / "ppc_recomp.0.cpp").write_text(source)
        (self.ppc / "stubs_generated.cpp").write_text("// stubs\n")

    def test_a_whole_tree_that_already_has_the_timebase_call_is_stamped_not_remade(self):
        self.whole_tree("ctx.r3.u64 = PPC_QUERY_TIMEBASE();\n")
        r = self.repo.need(self.ppc)
        self.assertEqual((r.returncode, r.stdout), (1, ""))
        self.assertEqual((self.ppc / ".recomp-stamp").read_text(),
                         f"stamp {VERSION}\nrecompiler {COMMIT}\nrecompiler-patch {self.repo.patch_sha}\n")

    def test_a_tree_with_the_raw_read_is_not_adopted(self):
        self.whole_tree("ctx.r3.u64 = __rdtsc();\nPPC_QUERY_TIMEBASE();\n")
        r = self.repo.need(self.ppc)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, NO_STAMP.format(f="ppc_aw_mp_tu17") + "\n")
        self.assertFalse((self.ppc / ".recomp-stamp").exists())

    def test_a_tree_stopped_before_its_last_step_is_not_adopted(self):
        self.whole_tree("ctx.r3.u64 = PPC_QUERY_TIMEBASE();\n")
        (self.ppc / "stubs_generated.cpp").unlink()
        self.assertEqual(self.repo.need(self.ppc).returncode, 0)

    def test_a_missing_patch_is_an_error_not_a_stale_tree(self):
        (self.repo.path / "patches/xenonrecomp-mw2.patch").unlink()
        self.assertEqual(self.repo.need(self.ppc).returncode, 2)


class TimebaseGuardTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.elf = self.dir / "awmp17.elf"
        self.elf.write_text("a linked program\n")

    def check(self, body=None, objdump=None):
        if body is not None:
            objdump = str(fake_objdump(self.dir, body))
        return run(["bash", str(GUARD_SH), str(self.elf)], env={"OBJDUMP": objdump} if objdump else {})

    def test_the_raw_reads_are_named_with_their_number(self):
        r = self.check(body='echo "  1128b40:  d53be048    mrs x8, cntvct_el0"\n'
                            'echo "  1128b50:  d53be049    mrs x9, cntvct_el0"')
        self.assertEqual(r.returncode, 1)
        self.assertIn("2 raw reads of the ARM counter", r.stdout)
        self.assertIn("predates the recompiler's timebase patch", r.stdout)

    def test_the_other_system_registers_pass(self):
        # A working program reads plenty of system registers (measured on a good
        # awmp17.elf: 288 tpidrro_el0, 83 cntpct_el0, 16 fpcr): only the counter
        # the guest cannot have on the Switch is the trap.
        r = self.check(body='echo "mrs x0, tpidrro_el0"\necho "mrs x1, cntpct_el0"\necho "mrs x2, fpcr"')
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, "")

    def test_no_objdump_says_so_and_passes(self):
        r = self.check(objdump="/nonexistent/objdump")
        self.assertEqual(r.returncode, 0)
        self.assertIn("skipped", r.stdout)

    def test_a_disassembler_that_fails_fails_the_build(self):
        r = self.check(body="exit 93")
        self.assertEqual(r.returncode, 1)
        self.assertIn("could not disassemble", r.stdout)

    def test_a_program_that_was_never_linked_is_no_program(self):
        r = run(["bash", str(GUARD_SH), str(self.dir / "never-linked.elf")])
        self.assertEqual(r.returncode, 2)
        self.assertIn("no ", r.stdout)


RECOMP_STUB = """#!/usr/bin/env bash
# what switch/recomp.sh does for this test: make the tree, then stamp it.
set -euo pipefail
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
: > recomp-ran
for t in $TITLES; do
    case "$t" in
        aw)     PPC=ppc_aw ;;
        awmp)   PPC=ppc_aw_mp ;;
        awmp17) PPC=ppc_aw_mp_tu17 ;;
    esac
    rm -rf "$PPC" && mkdir "$PPC"
    echo '/* recompiled */' > "$PPC/ppc_recomp.0.cpp"
    echo '// stubs' > "$PPC/stubs_generated.cpp"
    bash switch/ppc_stamp.sh write "$REPO" "$PPC"
done
"""


class BuildSkipTest(unittest.TestCase):
    """switch/build.sh with everything slow stubbed out (cmake, ninja, the
    recompile, the icon tool): only its decision to recompile or to link is
    under test, which is exactly where the v0.3.3 tree slipped through."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.repo = FakeRepo(tmp.name)
        root = self.repo.path
        for name in ("build.sh", "tune_ppc.sh", "check_timebase.sh"):
            shutil.copy(ROOT / "switch" / name, root / "switch" / name)
        for name, body in (("recomp.sh", RECOMP_STUB), ("build_ppc.sh", "#!/usr/bin/env bash\nexit 0\n"),
                           ("build_mesa.sh", "#!/usr/bin/env bash\nexit 0\n")):
            p = root / "switch" / name
            p.write_text(body)
            p.chmod(0o755)
        (root / "tools").mkdir()
        (root / "tools" / "nro_icon.py").write_text("# stub\n")
        self.fakebin = root / "fakebin"
        self.fakebin.mkdir()
        for tool in ("cmake", "ninja"):
            p = self.fakebin / tool
            p.write_text("#!/bin/sh\nexit 0\n")
            p.chmod(0o755)
        nvk = root / "nvk"
        (nvk / "lib").mkdir(parents=True)
        (nvk / "lib" / "libvulkan.a").write_text("!<arch>\n")
        out = root / "out" / "switch-awmp17"
        out.mkdir(parents=True)
        (out / "awmp17.elf").write_text("a linked program\n")
        (out / "awmp17.nro").write_text("NAO\n")
        self.nvk = nvk

    def build_sh(self, **env):
        e = {"TITLE": "awmp17", "JOBS": "1", "NVK_SDK": str(self.nvk),
             "DEVKITPRO": str(self.repo.path / "no-devkit"),
             "PATH": str(self.fakebin) + os.pathsep + os.environ["PATH"],
             # the guard has its own tests; here the fake .elf is no .elf to disassemble
             "OBJDUMP": "/nonexistent/objdump"}
        e.update(env)
        return run(["bash", str(self.repo.path / "switch" / "build.sh")], env=e, cwd=str(self.repo.path))

    def ran(self):
        return (self.repo.path / "recomp-ran").exists()

    def stamp(self):
        return self.repo.path / "ppc_aw_mp_tu17" / ".recomp-stamp"

    def test_a_tree_that_is_not_there_is_compiled(self):
        r = self.build_sh()
        r.check_returncode()
        self.assertTrue(self.ran())
        self.assertNotIn("about 5 minutes", r.stdout)

    def test_a_stamped_tree_is_only_linked(self):
        self.build_sh().check_returncode()
        (self.repo.path / "recomp-ran").unlink()
        r = self.build_sh()
        r.check_returncode()
        self.assertFalse(self.ran())
        self.assertNotIn("about 5 minutes", r.stdout)

    def test_a_v033_tree_without_a_stamp_is_compiled_again(self):
        # the incident, in miniature: a folder from before the stamp, about to
        # be relinked into a program that traps at start.
        self.build_sh().check_returncode()
        self.stamp().unlink()
        (self.repo.path / "recomp-ran").unlink()
        r = self.build_sh()
        r.check_returncode()
        self.assertTrue(self.ran())
        self.assertIn(NO_STAMP.format(f="ppc_aw_mp_tu17"), r.stdout)

    def test_a_tree_of_an_older_stamp_is_compiled_again(self):
        self.build_sh().check_returncode()
        self.stamp().write_text(self.stamp().read_text().replace(f"stamp {VERSION}", "stamp 1"))
        (self.repo.path / "recomp-ran").unlink()
        r = self.build_sh()
        r.check_returncode()
        self.assertTrue(self.ran())
        self.assertIn(OLDER.format(f="ppc_aw_mp_tu17"), r.stdout)

    def test_a_program_with_the_raw_read_does_not_ship(self):
        # the backstop, through the real build.sh: even a stamped tree whose
        # link still reads the counter never gets as far as the icon.
        obj = fake_objdump(self.fakebin, 'echo "mrs x8, cntvct_el0"')
        r = self.build_sh(OBJDUMP=str(obj))
        self.assertEqual(r.returncode, 1)
        self.assertIn("raw reads of the ARM counter", r.stdout)
        self.assertIn("and run switch/build.sh again", r.stdout)

    def test_a_whole_tree_with_the_timebase_call_is_linked_without_a_recompile(self):
        self.build_sh().check_returncode()
        (self.repo.path / "ppc_aw_mp_tu17" / "ppc_recomp.0.cpp").write_text("x = PPC_QUERY_TIMEBASE();\n")
        self.stamp().unlink()
        (self.repo.path / "recomp-ran").unlink()
        r = self.build_sh()
        r.check_returncode()
        self.assertFalse(self.ran())
        self.assertNotIn("about 5 minutes", r.stdout)
        self.assertTrue(self.stamp().exists())

    def test_a_stamp_script_that_fails_stops_the_build_instead_of_skipping(self):
        self.build_sh().check_returncode()
        (self.repo.path / "recomp-ran").unlink()
        (self.repo.path / "patches/xenonrecomp-mw2.patch").unlink()
        r = self.build_sh()
        self.assertEqual(r.returncode, 1)
        self.assertIn("ppc_stamp.sh failed (2)", r.stderr)
        self.assertFalse(self.ran())


if __name__ == "__main__":
    unittest.main()
