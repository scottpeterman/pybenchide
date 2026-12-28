"""The Images and Mermaid plugins, through FakeApp. The parts that need
resvg_py or naiad are skipped without them.

    python -m pip install "resvg_py>=0.6,<0.7" "pynaiad>=0.2.2,<0.3"

shown.py is in both. After changing it:

    cp plugins/images/shown.py plugins/mermaid/
"""
import gzip
import importlib.util
import os
import pathlib
import struct
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "resources" / "python"))
PLUGINS = ROOT / "plugins"

from pybenchide_plugin import RpcError  # noqa: E402
from pybenchide_plugin.testing import FakeApp  # noqa: E402


def module(path):
    spec = importlib.util.spec_from_file_location(f"tested_{path.stem}", path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def have(name):
    # In CI a missing one is a failure, not a skip.
    return bool(os.environ.get("PYBENCHIDE_NEED_PICTURES")) or importlib.util.find_spec(name) is not None


def png_size(path):
    return struct.unpack(">II", pathlib.Path(path).read_bytes()[16:24])


SVG = ('<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="50">'
       '<rect width="40" height="50" fill="red"/></svg>')
FLOW = "flowchart LR\n  A --> B\n"
PAGE = """# Site

```python
flow = "```mermaid"
```

## Core

```mermaid
flowchart LR
  A --> B
```

> ## Not a heading here
> ```mermaid
> sequenceDiagram
>   A->>B: hi
> ```

- one

  ~~~ {.mermaid}
  pie
    "a" : 1
  ~~~

## Last

````mermaid
stateDiagram-v2
  [*] --> Idle
"""


class Case(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.tmp = pathlib.Path(folder.name).resolve()
        (self.tmp / "data").mkdir()

    def app(self, name, **kw):
        app = FakeApp(PLUGINS / name / "main.py", self.tmp / "data", **kw)
        self.addCleanup(app._stderr.close)
        self.addCleanup(app.close)
        return app

    def file(self, name, text):
        path = self.tmp / name
        path.write_bytes(text if isinstance(text, bytes) else text.encode("utf-8"))
        return path


class Shared(Case):
    def test_the_copies_are_the_same(self):
        self.assertEqual((PLUGINS / "images" / "shown.py").read_bytes(),
                         (PLUGINS / "mermaid" / "shown.py").read_bytes())

    def test_scale(self):
        shown = module(PLUGINS / "images" / "shown.py")
        self.assertEqual(shown.scale_for((100, 50), 3), 3)
        for size in ((40000, 10), (10, 40000), (9000, 9000), (0, 0)):
            s = shown.scale_for(size, 32)
            self.assertLessEqual(max(size) * s, shown.SIDE + 1)
            self.assertLessEqual(size[0] * size[1] * s * s, shown.DOTS + 1)
        self.assertTrue(shown.worth_drawing_again((100, 50), 2, 4))
        self.assertFalse(shown.worth_drawing_again((100, 50), 2, 1))
        # As sharp as it gets already.
        self.assertFalse(shown.worth_drawing_again((9000, 9000), shown.scale_for((9000, 9000), 8), 32))


class Finding(unittest.TestCase):
    def setUp(self):
        self.d = module(PLUGINS / "mermaid" / "diagrams.py")

    def test_in_markdown(self):
        found = self.d.find(PAGE, ".md")
        self.assertEqual([self.d.kind(d.source) for d in found],
                         ["flowchart", "sequenceDiagram", "pie", "stateDiagram-v2"])
        self.assertEqual([d.heading for d in found], ["Core", "Core", "Core", "Last"])
        lines = PAGE.splitlines()
        for d in found:  # each says where it begins
            self.assertIn(d.source.splitlines()[0], lines[d.line - 1])
        self.assertEqual(found[1].source, "sequenceDiagram\n  A->>B: hi\n")
        self.assertEqual(found[2].source, 'pie\n  "a" : 1\n')

    def test_a_file_of_its_own(self):
        self.assertEqual([d.source for d in self.d.find(FLOW, ".mmd")], [FLOW])
        self.assertEqual(self.d.find(" \n", ".mmd"), [])
        self.assertEqual(self.d.kind("---\ntitle: x\n---\n%% note\ngraph TD; A-->B"), "graph")


@unittest.skipUnless(have("resvg_py"), "needs resvg_py")
class Images(Case):
    def test_an_svg_is_drawn_again_when_zoomed(self):
        app = self.app("images")
        app.open(self.file("a.svg", SVG.format(w=80)))
        p = app.parts["picture"]
        self.assertEqual(p["size"], [80, 50])
        self.assertEqual(p["zoom"], "fit")
        self.assertEqual(png_size(p["path"]), (160, 100))
        first = p["path"]
        app.event("picture", "zoom", zoom=1, fit=True, dots=1)
        self.assertEqual(p["path"], first)
        app.event("picture", "zoom", zoom=5, fit=False, dots=10)
        self.assertEqual(png_size(p["path"]), (800, 500))
        self.assertEqual(p["size"], [80, 50])
        self.assertIn("500%", app.tab["status"])
        folder = pathlib.Path(p["path"]).parent
        app.close()
        self.assertFalse(folder.exists())

    def test_svgz_html_and_one_that_is_broken(self):
        app = self.app("images")
        app.open(self.file("a.svgz", gzip.compress(SVG.format(w=80).encode())))
        self.assertEqual(app.parts["picture"]["size"], [80, 50])
        app.open(self.file("b.svg", SVG.format(w=80).replace("</svg>", "<foreignObject/></svg>")))
        self.assertIn("HTML", app.tab["status"])
        with self.assertRaisesRegex(RpcError, "c.svg can't be drawn"):
            app.open(self.file("c.svg", "<svg"))
        self.assertEqual(app.tab["title"], "b.svg")

    def test_next_and_previous(self):
        app = self.app("images")
        for name in ("p10.png", "p2.jpg", "p1.svg"):
            self.file(name, SVG.format(w=80))
        self.file("notes.txt", "")
        app.open(self.tmp / "p1.svg")
        seen = []
        for _ in range(3):
            app.event("next", "click")
            seen.append(app.tab["title"])
        self.assertEqual(seen, ["p2.jpg", "p10.png", "p1.svg"])
        app.event("previous", "click")
        self.assertEqual(app.tab["title"], "p10.png")
        self.assertEqual(app.parts["picture"]["path"], str(self.tmp / "p10.png"))
        self.assertIsNone(app.parts["picture"]["size"])

    def test_it_follows_the_file(self):
        app = self.app("images")
        path = self.file("a.svg", SVG.format(w=80))
        app.open(path)
        path.write_text(SVG.format(w=1200))
        app.wait(lambda: app.parts["picture"]["size"] == [1200, 50], 10)


@unittest.skipUnless(have("naiad"), "needs pynaiad")
class Mermaid(Case):
    def test_a_page_of_them(self):
        app = self.app("mermaid")
        app.open(self.file("a.md", PAGE))
        self.assertTrue(app.parts["list"]["visible"])
        names = [n["text"] for n in app.children("list")]
        self.assertEqual(names, ["1  Core", "2  Core", "3  Core", "4  Last"])
        self.assertIn("flowchart", app.tab["status"])
        app.event("list", "select", node=1)
        self.assertIn("sequenceDiagram", app.tab["status"])
        app.event("list", "menu", node=1, item="Edit Here")
        self.assertEqual(app.asked[-1][1]["line"], 16)

    def test_sharper_and_dark(self):
        app = self.app("mermaid")
        app.open(self.file("a.mmd", FLOW))
        p = app.parts["picture"]
        light = pathlib.Path(p["path"]).read_bytes()
        self.assertFalse(app.parts["list"]["visible"])
        app.event("picture", "zoom", zoom=4, fit=False, dots=8)
        self.assertAlmostEqual(png_size(p["path"])[0], p["size"][0] * 8, delta=8)
        before = p["path"]
        app.notify("appearance", {"appearance": "dark"})
        app.wait(lambda: p["path"] != before, 10)
        self.assertNotEqual(pathlib.Path(p["path"]).read_bytes()[:2000], light[:2000])

    def test_a_mistake_says_its_line_and_keeps_the_picture(self):
        app = self.app("mermaid")
        path = self.file("a.md", "# T\n\n```mermaid\n" + FLOW + "```\n")
        app.open(path)
        good = app.parts["picture"]["path"]
        path.write_text("# T\n\n```mermaid\nflowchart LR\n  A --> [B\n```\n")
        app.wait(lambda: app.tab.get("error"), 10)
        self.assertIn("Line 5:", app.tab["status"])
        self.assertEqual(app.parts["picture"]["path"], good)
        self.assertTrue(os.path.exists(good))
        app.event("edit", "click")
        self.assertEqual(app.asked[-1][1]["line"], 5)
        path.write_text("# T\n\n```mermaid\nflowchart LR\n  A --> C\n```\n")
        app.wait(lambda: app.parts["picture"]["path"] != good, 10)
        app.wait(lambda: not app.tab.get("error"), 10)

    def test_nothing_to_draw(self):
        app = self.app("mermaid")
        app.open(self.file("a.md", "# T\n"))
        self.assertIn("no Mermaid", app.parts["picture"]["text"])
        app.open(self.file("b.mmd", "hello\n"))
        self.assertTrue(app.tab["error"])
        self.assertIn("Line 1", app.parts["picture"]["text"])

    def test_export(self):
        app = self.app("mermaid", dark=True)
        app.open(self.file("a.mmd", FLOW))
        app.answers["host/pickFile"] = str(self.tmp / "out")
        app.event("export", "click")
        svg = (self.tmp / "out.svg").read_text(encoding="utf-8")
        self.assertTrue(svg.startswith("<svg"))
        self.assertNotIn("var(--", svg)
        app.answers["host/pickFile"] = str(self.tmp / "out.png")
        app.event("export", "click")
        self.assertEqual((self.tmp / "out.png").read_bytes()[:4], b"\x89PNG")
        app.answers["host/pickFile"] = str(self.tmp / "out.gif")
        with self.assertRaisesRegex(RpcError, "not .gif"):
            app.event("export", "click")
        self.assertEqual([p.name for p in self.tmp.glob("*.part")], [])


if __name__ == "__main__":
    unittest.main()
