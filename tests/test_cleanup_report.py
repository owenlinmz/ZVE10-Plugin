"""Standalone host checks. Never import the device tool or run a cleanup command."""
import ast
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "tools" / "probe_zve10_runtime.py"
tree = ast.parse(SOURCE.read_text(encoding="utf-8"))
helpers = [n for n in tree.body if isinstance(n, ast.FunctionDef)
           and n.name in ("_cleanup_check", "_cleanup_result")]
assert len(helpers) == 2
ns = {"shlex": shlex}
exec(compile(ast.Module(body=helpers, type_ignores=[]), str(SOURCE), "exec"), ns)
check, result = ns["_cleanup_check"], ns["_cleanup_result"]
OK = "CLEANED: NONE\nTARGET_MAPPED=0\nZVP_CLEAN_CHECK=clear\n"


class TestCleanupReport(unittest.TestCase):
    def test_evidence(self):
        cases = [
            (OK, "", 0), (OK.replace("\n", "\r\n"), "", 0),
            (OK.replace("NONE", "file1 file2"), "", 0),
            (OK, "permission denied", 3), ("", "", 3),
            (OK.replace("clear", "remaining"), "", 2),
            (OK.replace("clear", "unknown"), "", 3),
            (OK.replace("=0", "=1"), "", 2), (OK.replace("=0", "=10"), "", 3),
            (OK.replace("=0", "=2"), "", 3), (OK.replace("clear", "clear?"), "", 3),
            (OK.replace("CLEANED:", "INCOMPLETE:"), "", 3),
            (OK.split("ZVP_CLEAN")[0], "", 3),
            (OK + "ZVP_CLEAN_CHECK=clear\n", "", 3),
            (OK + "TARGET_MAPPED=1\n", "", 2),
            (OK + "TARGET_MAPPED=0\n", "", 3),
            (OK + "CLEANED: NONE\n", "", 3),
            (OK + "ZVP_CLEAN_CHECK=remaining\n", "", 2),
        ]
        for out, err, expected in cases:
            with self.subTest(out=out, err=err):
                code, message = result(out, err)
                self.assertEqual(code, expected)
                self.assertNotIn("[成功]", message)

    @unittest.skipUnless(os.name == "posix", "needs POSIX test builtins")
    def test_read_only_reporting(self):
        # Only the new read-only predicate runs. All paths are synthetic.
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            note = root / "unrelated.jpg"
            note.write_bytes(b"preserve")
            normal = root / "missing"
            awkward = root / "sample ' a ; $.tmp"
            awkward.write_bytes(b"stay")
            dangling = root / "dangling"
            dangling.symlink_to(normal)
            nonempty = root / "custom"
            nonempty.mkdir()
            (nonempty / "keep").write_bytes(b"user")
            for path, parent, expected in [
                (normal, root, "clear"), (normal, root/"absent", "unknown"),
                (awkward, root, "remaining"), (dangling, root, "remaining"),
                (nonempty, root, "remaining"),
            ]:
                stmt = check((str(path),), (str(parent),))
                self.assertFalse(set(shlex.split(stmt)) & {"rm", "mv", "rmdir", "unlink"})
                output = subprocess.check_output(["sh", "-c", stmt], cwd=root, text=True)
                self.assertEqual(output.strip(), "ZVP_CLEAN_CHECK=" + expected)
            self.assertEqual(awkward.read_bytes(), b"stay")
            self.assertTrue(dangling.is_symlink())
            self.assertEqual(note.read_bytes(), b"preserve")
            self.assertEqual((nonempty / "keep").read_bytes(), b"user")


if __name__ == "__main__":
    unittest.main()
