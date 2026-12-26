"""CSV Peek, the plugin that docs/PLUGINS.md builds, through FakeApp."""
import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "resources" / "python")]

from pybenchide_plugin.testing import FakeApp, RpcError  # noqa: E402

PLUGIN = ROOT / "tests" / "fixtures" / "plugins" / "csvpeek"
MAIN = PLUGIN / "main.py"


class CsvPeek(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = pathlib.Path(tmp.name)
        self.csv = self.tmp / "devices.csv"
        self.csv.write_text("name,mtu\ndenver1,9192\nseattle1,1500\n", encoding="utf-8")

    def test_a_file_from_the_project_tree(self):
        with FakeApp(MAIN, self.tmp) as app:
            app.open(self.csv)
            self.assertEqual(app.columns("rows"), ["name", "mtu"])
            self.assertEqual(app.rows("rows"), [["denver1", "9192"], ["seattle1", "1500"]])
            self.assertEqual(app.tab["title"], "CSV: devices.csv")

    def test_the_open_button(self):
        with FakeApp(MAIN, self.tmp) as app:
            app.answers["host/pickFile"] = str(self.csv)
            app.event("open", "click")
            self.assertEqual(app.parts["where"]["text"], str(self.csv))

    def test_an_empty_file_is_an_error_in_the_tab(self):
        self.csv.write_text("")
        with FakeApp(MAIN, self.tmp) as app:
            with self.assertRaises(RpcError):
                app.open(self.csv)

    def test_the_guide_shows_this_plugin(self):
        guide = (ROOT / "docs" / "PLUGINS.md").read_text(encoding="utf-8")
        for name in ("plugin.json", "main.py"):
            self.assertIn((PLUGIN / name).read_text(encoding="utf-8").strip(), guide)


if __name__ == "__main__":
    unittest.main()
