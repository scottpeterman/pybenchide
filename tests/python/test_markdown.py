"""The Markdown plugin: its blocks, and the tab. Needs what
plugins/markdown/plugin.json requires; skipped without it."""
import importlib.util
import json
import os
import pathlib
import sys
import tempfile
import time
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "resources" / "python"))
PLUGIN = ROOT / "plugins" / "markdown"
READY = bool(importlib.util.find_spec("markdown_it") and importlib.util.find_spec("linkify_it"))
if not READY and os.environ.get("PYBENCHIDE_NEED_MARKDOWN"):
    raise ImportError("markdown-it-py[linkify] is not installed")

from pybenchide_plugin import RpcError  # noqa: E402
from pybenchide_plugin.testing import FakeApp  # noqa: E402

if READY:
    spec = importlib.util.spec_from_file_location("markdown_blocks", PLUGIN / "blocks.py")
    blocks = importlib.util.module_from_spec(spec)
    sys.modules["markdown_blocks"] = blocks  # dataclasses look for it
    spec.loader.exec_module(blocks)


@unittest.skipUnless(READY, "needs markdown-it-py[linkify]")
class Blocks(unittest.TestCase):
    def parse(self, text, **kw):
        return blocks.parse(text, lambda src: "/here/" + src if src.endswith(".png") else None, **kw)

    def one(self, text):
        got = self.parse(text).blocks
        self.assertEqual(len(got), 1, got)
        return got[0]

    def test_text(self):
        self.assertEqual(self.one("a **b *c*** `d` ~~e~~\nf  \ng")["text"], [
            "a ", {"text": "b ", "bold": True}, {"text": "c", "bold": True, "italic": True}, " ",
            {"text": "d", "code": True}, " ", {"text": "e", "strike": True}, " f", {"break": True}, "g"])

    def test_links_and_what_only_looks_like_one(self):
        self.assertEqual(self.one("[a](b.md#c) main.py dc1.net a@b.net https://example.com/x")["text"], [
            {"text": "a", "link": "b.md#c"}, " main.py dc1.net a@b.net ",
            {"text": "https://example.com/x", "link": "https://example.com/x"}])

    def test_headings(self):
        p = self.parse("---\ntitle: x\n---\n# A `b` & c!\n\ntext\n\nD\n---\n\n## D\n")
        self.assertEqual([(h.level, h.text, h.anchor, h.line) for h in p.headings],
                         [(1, "A b & c!", "a-b--c", 4), (2, "D", "d", 8), (2, "D", "d-1", 11)])
        self.assertEqual(p.blocks[0], {"type": "code", "text": "title: x"})
        # A rule at the top is not front matter.
        self.assertEqual(self.parse("---\nhello\n\n---\n").blocks[0]["type"], "rule")

    def test_callouts(self):
        for text, tone in (("Validate: x", "good"), ("GATE : x", "good"), ("Warning: x", "warning"),
                           ("**Stop:** x", "danger"), ("Tip: x", "note"),
                           ("> [!CAUTION]\n> x", "danger"), ("> [!note] x", "note")):
            b = self.one(text)
            self.assertEqual((b["type"], b["tone"]), ("quote", tone), text)
            self.assertTrue(b["blocks"][0]["text"][0]["bold"], text)
        self.assertEqual(self.one("Notes: x")["type"], "paragraph")
        self.assertNotIn("tone", self.one("> x"))

    def test_lists(self):
        b = self.one("3. a\n4. b\n   - c\n")
        self.assertEqual((b["ordered"], b["start"], len(b["items"])), (True, 3, 2))
        self.assertEqual(b["items"][1]["blocks"][1]["items"][0]["blocks"][0]["text"], ["c"])
        p = self.parse("- [ ] a\n  - [x] b\n- [X] **c**\n- d\n", ticked={0: True})
        items = p.blocks[0]["items"]
        self.assertEqual([(i.get("item"), i.get("checked")) for i in items],
                         [(0, True), (2, True), (None, None)])
        self.assertEqual(items[0]["blocks"][0]["text"], ["a"])
        self.assertEqual(p.tasks, ["a", "b", "**c**"])

    def test_tables(self):
        b = self.one("| a | b | c |\n|:-:|--:|---|\n| 1<br>2 | `x\\|y` | <b>z</b> |\n| 3 |\n")
        self.assertEqual(b["align"], ["center", "right", ""])
        self.assertEqual(b["header"], [["a"], ["b"], ["c"]])
        self.assertEqual(b["rows"][0], [["1", {"break": True}, "2"], [{"text": "x|y", "code": True}],
                                        [{"text": "z", "bold": True}]])
        self.assertEqual(b["rows"][1], [["3"], [], []])

    def test_code(self):
        self.assertEqual(self.one("```junos\nset a\n\n  b <c>\n```"),
                         {"type": "code", "text": "set a\n\n  b <c>", "language": "junos"})

    def test_pictures(self):
        self.assertEqual(self.one("![map](a.png)")["text"], [{"image": "/here/a.png", "text": "map"}])
        self.assertEqual(self.one("![map](https://x.example/a.gif)")["text"],
                         [{"text": "[map]", "link": "https://x.example/a.gif"}])

    def test_html(self):
        self.assertEqual(self.one('<p align="center">\n  <img src="a.png" width="80">\n  <b>Hi</b> &amp; bye\n</p>')["text"],
                         [" ", {"image": "/here/a.png", "text": "picture"}, " ", {"text": "Hi", "bold": True}, " & bye "])
        self.assertEqual(self.parse("<!-- gone -->\n\n<script>alert(1)</script>\n").blocks, [])
        self.assertEqual(self.one("a <!-- b --> <kbd>c</kbd> <d")["text"], ["a  c <d"])

    def test_nothing_makes_it_fall_over(self):
        for text in ("", "\n", "- ", "- [ ]", "- [ ] ", "|a|\n|-|", "> ", "#", "[](", "![]()", "***", "1.",
                     "<br>", "<", "\0", "> " * 60 + "x", "- " * 60 + "x", "[a]: b\n", "- [ ] <!-- x -->"):
            json.dumps(self.parse(text).blocks)


@unittest.skipUnless(READY, "needs markdown-it-py[linkify]")
class Tab(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = pathlib.Path(tmp.name).resolve()
        self.docs = self.tmp / "docs"
        (self.docs / "sub").mkdir(parents=True)
        (self.docs / "venv").mkdir()
        (self.docs / "venv" / "no.md").write_text("no")
        (self.docs / "a.md").write_text("# A\n\n## One\n\n### Deep\n\n## Two\n\n- [ ] x\n- [ ] y\n\n"
                                        "[b](sub/b.md#there) [py](x.py) [up](#one)\n")
        (self.docs / "sub" / "b.md").write_text("# B\n\n## There\n")
        (self.docs / "x.py").write_text("pass\n")
        (self.tmp / "data").mkdir()
        self.app = self.start()

    def start(self):
        app = FakeApp(PLUGIN / "main.py", self.tmp / "data", project_dir=self.docs)
        self.addCleanup(app._stderr.close)
        self.addCleanup(app.close)
        return app

    def text(self):
        return json.dumps(self.app.parts["doc"]["blocks"])

    def test_opening_contents_and_back(self):
        app = self.app
        self.assertIn("Open in Markdown", self.text())
        self.assertEqual(app.children("contents"), [])
        app.open(self.docs / "a.md")
        self.assertEqual((app.tab["title"], app.parts["doc"]["scroll"]), ("a.md", ""))
        self.assertEqual([(n["key"], n["leaf"], n["open"]) for n in app.children("contents")],
                         [("a", False, True)])
        self.assertEqual([(n["key"], n["leaf"]) for n in app.children("contents", "a")],
                         [("one", False), ("two", True)])
        self.assertEqual([n["key"] for n in app.children("contents", "one")], ["deep"])
        app.event("contents", "select", node="two")
        self.assertEqual(app.parts["doc"]["scroll"], "two")
        app.event("contents", "menu", node="two", item="Edit Here")
        self.assertEqual(app.asked[-1], ("host/openFile", {"path": str(self.docs / "a.md"), "line": 7}))

        app.event("doc", "link", href="sub/b.md#there")
        self.assertEqual((app.tab["title"], app.parts["doc"]["scroll"]), ("b.md", "there"))
        app.event("back", "click")
        self.assertEqual(app.tab["title"], "a.md")
        self.assertFalse(app.parts["back"]["enabled"])
        app.event("doc", "link", href="x.py")
        self.assertEqual(app.asked[-1][1]["path"], str(self.docs / "x.py"))

    def test_links_that_are_refused(self):
        self.app.open(self.docs / "a.md")
        for href in ("javascript:alert(1)", "\\\\server\\share\\a.md", "file://server/share/a.md",
                     "ftp://x.example/a", "gone.md", "sub"):
            with self.assertRaises(RpcError, msg=href):
                self.app.event("doc", "link", href=href)
        self.assertEqual(self.app.tab["title"], "a.md")

    def test_files(self):
        app = self.app
        self.assertEqual([n["key"] for n in app.children("files")], ["project"])
        self.assertEqual([n["text"] for n in app.children("files", "project")],
                         ["a.md", os.path.join("sub", "b.md")])
        app.event("files", "activate", node=app.children("files", "project")[1]["key"])
        self.assertEqual(app.tab["title"], "b.md")
        self.assertEqual([n["text"] for n in app.children("files", "recent")], ["b.md"])
        app.close()
        self.app = app = self.start()
        recent = app.children("files", "recent")
        app.event("files", "menu", node=recent[0]["key"], item="Remove from Recent")
        self.assertEqual([n["key"] for n in app.children("files")], ["project"])

    def test_a_change_on_disk_and_ticks(self):
        app = self.app
        path = self.docs / "a.md"
        app.open(path)
        app.parts["doc"].pop("scroll")
        app.event("doc", "check", item=1, checked=True)
        self.assertIn('"item": 1, "checked": true', self.text())
        self.assertIn("- [ ] y", path.read_text())  # the file is left alone
        path.write_text(path.read_text().replace("- [ ] x\n", "- [ ] new\n- [ ] x\n"))
        app.wait(lambda: '"new"' in self.text(), 10, "the new item")
        # The tick is on y still, which is another number now; and nothing scrolled.
        self.assertIn('"item": 2, "checked": true', self.text())
        self.assertEqual(self.text().count('"checked": true'), 1)
        self.assertNotIn("scroll", app.parts["doc"])
        path.unlink()
        time.sleep(1.3)
        self.assertIn('"new"', self.text())
        path.write_text("# Again\n")
        app.wait(lambda: "Again" in self.text(), 10, "the file again")

    def test_files_it_does_not_take(self):
        (self.docs / "big.md").write_bytes(b"x" * (2 * 1024 * 1024 + 1))
        (self.docs / "bin.md").write_bytes(b"a\0b")
        for name in ("big.md", "bin.md", "gone.md"):
            with self.assertRaises(RpcError):
                self.app.open(self.docs / name)
        (self.docs / "u.md").write_bytes("# Zürich".encode("utf-16"))
        self.app.open(self.docs / "u.md")
        self.assertIn("Z\\u00fcrich", self.text())


if __name__ == "__main__":
    unittest.main()
