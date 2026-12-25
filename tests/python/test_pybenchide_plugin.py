"""The Python half of plugins, through FakeApp: no Qt and no pybenchide.

    PYTHONPATH=resources/python python -m unittest discover -s tests/python

Standard library only; pytest runs it too. test_pluginclient.cpp runs it as
part of pybenchide_tests.
"""
import json
import pathlib
import sys
import tempfile
import textwrap
import threading
import time
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "resources" / "python"))

from pybenchide_plugin import RpcError, _table, column, field, label, split  # noqa: E402
from pybenchide_plugin._parts import check_screen  # noqa: E402
from pybenchide_plugin.testing import FakeApp  # noqa: E402

SCRATCH = ROOT / "tests" / "fixtures" / "plugins" / "scratchdb" / "main.py"
# Long enough that only an interrupt ends it in time.
ENDLESS = "with recursive n(i) as (select 1 union all select i+1 from n) select count(*) from n"


class PluginCase(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.tmp = pathlib.Path(folder.name)
        (self.tmp / "data").mkdir()

    def open(self, main, **kw):
        app = FakeApp(main, self.tmp / "data", **kw)
        self.addCleanup(app._stderr.close)
        self.addCleanup(app.close)
        return app

    def plugin(self, body, **kw):
        """A plugin with one button, `go`, and what `body` adds."""
        main = self.tmp / "main.py"
        main.write_text("from pybenchide_plugin import *\nplugin = Plugin()\n"
                        "@plugin.on_start\n"
                        "def start(ctx):\n"
                        "    ctx.show(column(button('go', 'Go'), button('other', 'Other'),\n"
                        "                    tree('t'), table('r'), label('', id='said')))\n"
                        + textwrap.dedent(body) + "\nplugin.run()\n", encoding="utf-8")
        return self.open(main, **kw)


class Example(PluginCase):
    def test_a_query_pages_and_goes_on_from_where_it_was(self):
        app = self.open(SCRATCH)
        self.assertEqual(app.root["type"], "column")
        app.event("query", "run", text="with recursive n(i) as (select 0 union all select i+1 "
                                       "from n where i < 2499) select i, 'edge'||i as device from n")
        self.assertEqual(app.columns("result"), ["i", "device"])
        self.assertEqual([c["kind"] for c in app.parts["result"]["columns"]], ["number", "text"])
        first = app.page("result")
        self.assertEqual((len(first["rows"]), first["rows"][0], first["more"]),
                         (200, [0, "edge0"], True))
        self.assertEqual(app.rows("result", 2400), [[i, f"edge{i}"] for i in range(2400, 2500)])
        self.assertFalse(app.page("result", 2400)["more"])
        self.assertEqual(app.rows("result", 0, 1), [[0, "edge0"]])  # back again
        self.assertEqual(app.page("result", 9000), {"rows": [], "count": 2500, "more": False})

    def test_a_page_far_ahead_says_how_many_rows_there_are(self):
        app = self.open(SCRATCH)
        app.event("query", "run", text="with recursive n(i) as (select 0 union all select i+1 "
                                       "from n where i < 99999) select i from n")
        page = app.page("result", 50000, 10)
        self.assertEqual((page["rows"][0], page["count"], page["more"]), ([50000], 50011, True))

    def test_an_error_is_the_answer_and_the_plugin_lives(self):
        app = self.open(SCRATCH)
        with self.assertRaisesRegex(RpcError, "no such table"):
            app.event("query", "run", text="select * from nowhere")
        self.assertIn("Traceback", app.stderr)
        app.event("query", "run", text="select 1")
        self.assertEqual(app.rows("result"), [[1]])

    def test_a_long_query_can_be_stopped(self):
        app = self.open(SCRATCH)
        pending = app.send_event("query", "run", text=ENDLESS)
        waiting = app.send_event("query", "run", text="select 'second'")
        time.sleep(0.5)
        self.assertIsNone(pending.answer)
        begun = time.monotonic()
        pending.cancel()
        with self.assertRaises(RpcError) as stopped:
            pending.wait(5)
        self.assertEqual(stopped.exception.code, -32800)
        self.assertLess(time.monotonic() - begun, 2)
        waiting.wait(5)
        self.assertEqual(app.rows("result"), [["second"]])

    def test_stopping_one_that_waits_leaves_the_running_one(self):
        app = self.open(SCRATCH)
        running = app.send_event("query", "run", text=ENDLESS)
        waiting = app.send_event("query", "run", text="select 2")
        time.sleep(0.3)
        waiting.cancel()
        time.sleep(0.3)
        self.assertIsNone(running.answer)
        running.cancel()
        with self.assertRaises(RpcError):
            running.wait(5)
        with self.assertRaises(RpcError):
            waiting.wait(5)

    def test_a_page_that_takes_for_ever_can_be_stopped(self):
        # The first 250 rows are quick, and then there are none. Not 200:
        # sqlite3 looks one row ahead of what it was asked for.
        app = self.open(SCRATCH)
        app.event("query", "run", text="with recursive n(i) as (select 1 union all select i+1 "
                                       "from n) select i from n where i <= 250")
        page = app.request("table/rows", {"id": "result", "version": 1, "offset": 0, "limit": 300})
        time.sleep(0.3)
        page.cancel()
        with self.assertRaises(RpcError) as stopped:
            page.wait(5)
        self.assertEqual(stopped.exception.code, -32800)

    def test_a_page_of_an_older_result_is_stale(self):
        app = self.open(SCRATCH)
        app.event("query", "run", text="select 1")
        app.event("query", "run", text="select 2")
        old = app.request("table/rows", {"id": "result", "version": 1, "offset": 0, "limit": 9})
        self.assertEqual(old.wait(), {"stale": True})

    def test_a_statement_without_rows_empties_the_table(self):
        app = self.open(SCRATCH)
        app.event("query", "run", text="select 1")
        app.event("query", "run", text="create table t (a)")
        self.assertEqual(app.columns("result"), [])
        self.assertEqual(app.rows("result"), [])

    def test_closing_stops_a_running_query(self):
        app = self.open(SCRATCH)
        app.send_event("query", "run", text=ENDLESS)
        time.sleep(0.3)
        begun = time.monotonic()
        self.assertEqual(app.close(), 0)
        self.assertLess(time.monotonic() - begun, 2)


class Module(PluginCase):
    def test_nothing_written_to_stdout_reaches_the_protocol(self):
        app = self.plugin("""
            import os, subprocess, sys
            print("at import")
            @plugin.on("go", "click")
            def go(ctx, event):
                print("from print")
                os.write(1, b"from descriptor 1\\n")
                subprocess.run([sys.executable, "-c", "import sys; print('from a child', repr(sys.stdin.read()))"])
            """)
        app.event("go", "click")
        for said in ("at import", "from print", "from descriptor 1", "from a child ''"):
            self.assertIn(said, app.stderr)

    def test_a_slow_part_does_not_hold_up_another(self):
        app = self.plugin("""
            import threading
            gate = threading.Event()
            @plugin.on("go", "click")
            def go(ctx, event):
                gate.wait(20)
            @plugin.on("other", "click")
            def other(ctx, event):
                gate.set()
            """)
        slow = app.send_event("go", "click")
        app.event("other", "click")
        slow.wait(5)

    def test_one_part_does_one_thing_at_a_time_in_order(self):
        app = self.plugin("""
            import time
            seen = []
            @plugin.on("go", "click")
            def go(ctx, event):
                seen.append(event.n); time.sleep(0.01); seen.append(event.n)
                ctx.update("said", text=repr(seen))
            """)
        for p in [app.send_event("go", "click", n=n) for n in range(5)]:
            p.wait()
        self.assertEqual(app.parts["said"]["text"], "[0, 0, 1, 1, 2, 2, 3, 3, 4, 4]")

    TREE = """
            import threading, time
            gate = threading.Event()
            picked = []
            @plugin.children("t")
            def kids(ctx, key):
                gate.wait(20)
                return []
            @plugin.on("t", "select")
            def select(ctx, event):
                time.sleep(0.3)
                picked.append(event.node)
            @plugin.on("go", "click")
            def go(ctx, event):
                ctx.update("said", text=repr(picked))
            @plugin.on("other", "click")
            def other(ctx, event):
                gate.set()
            """

    def test_a_button_knows_what_was_selected_before_it(self):
        # While a folder is still being read, and with a select that is slow.
        app = self.plugin(self.TREE)
        reading = app.request("tree/children", {"id": "t", "node": None})
        sent = [app.send_event("t", "select", node=n) for n in ("a", "b")]
        app.event("go", "click")
        self.assertEqual(app.parts["said"]["text"], "['a', 'b']")
        self.assertIsNone(reading.answer)
        app.event("other", "click")
        for p in (*sent, reading):
            p.wait(5)

    def test_one_that_waits_for_a_selection_can_be_stopped(self):
        app = self.plugin(self.TREE.replace("time.sleep(0.3)", "gate.wait(20)"))
        selecting = app.send_event("t", "select", node="a")
        going = app.send_event("go", "click")
        going.cancel()
        with self.assertRaises(RpcError):
            going.wait(5)
        self.assertEqual(app.parts["said"]["text"], "")
        self.assertIsNone(selecting.answer)

    def test_the_user_is_asked_and_answers(self):
        app = self.plugin("""
            @plugin.on("go", "click")
            def go(ctx, event):
                ctx.update("said", text=f"{ctx.confirm('Sure?')} {ctx.pick_file()}")
            """)
        app.answers["host/pickFile"] = "/tmp/x.db"
        app.event("go", "click")
        self.assertEqual(app.parts["said"]["text"].replace("\\", "/"), "True /tmp/x.db")
        self.assertEqual([m for m, _ in app.asked], ["host/confirm", "host/pickFile"])

    def test_closing_while_a_question_is_open(self):
        app = self.plugin("""
            @plugin.on("go", "click")
            def go(ctx, event):
                ctx.confirm("Sure?")
            @plugin.on_stop
            def stop(ctx):
                print("stopped")
            """)
        del app.answers["host/confirm"]
        asked = threading.Event()
        handle = app._handle
        app._handle = lambda m: asked.set() if m.get("method") == "host/confirm" else handle(m)
        app.send_event("go", "click")
        self.assertTrue(asked.wait(10))
        self.assertEqual(app.close(), 0)
        self.assertEqual(app.stderr.count("stopped"), 1)

    def test_a_handler_that_exits_still_answers(self):
        app = self.plugin("""
            import sys
            @plugin.on("go", "click")
            def go(ctx, event):
                sys.exit("enough")
            """)
        with self.assertRaisesRegex(RpcError, "enough"):
            app.event("go", "click")
        with self.assertRaisesRegex(RpcError, "enough"):
            app.event("go", "click")

    def test_an_error_in_on_start_is_in_the_status_line(self):
        main = self.tmp / "main.py"
        main.write_text("from pybenchide_plugin import *\nplugin = Plugin()\n"
                        "@plugin.on_start\ndef start(ctx):\n    raise OSError('no driver')\n"
                        "plugin.run()\n")
        app = self.open(main)
        self.assertEqual(app.tab, {"status": "no driver", "error": True})

    def test_a_plugin_that_cannot_start_says_so(self):
        main = self.tmp / "main.py"
        main.write_text("import no_such_driver\n")
        with self.assertRaisesRegex(AssertionError, "No module named 'no_such_driver'"):
            FakeApp(main, self.tmp / "data")
        main.write_text("x = 1\n")
        with self.assertRaisesRegex(AssertionError, "plugin.run"):
            FakeApp(main, self.tmp / "data")

    def test_a_plugin_imports_its_own_files_not_its_data(self):
        (self.tmp / "helper.py").write_text("where = 'app'\n")
        (self.tmp / "data" / "helper.py").write_text("where = 'data'\n")
        app = self.plugin("""
            import helper
            @plugin.on("go", "click")
            def go(ctx, event):
                ctx.update("said", text=helper.where)
            """)
        app.event("go", "click")
        self.assertEqual(app.parts["said"]["text"], "app")

    def test_a_tree_opens_a_node_at_a_time(self):
        app = self.plugin("""
            @plugin.children("t")
            def kids(ctx, key):
                if key is None:
                    return [node("main", menu=["Refresh"])]
                return [node(key + "/devices", "devices", leaf=True)]
            """)
        self.assertEqual(app.children("t"), [{"key": "main", "text": "main", "leaf": False,
                                              "menu": ["Refresh"]}])
        self.assertEqual(app.children("t", "main")[0]["key"], "main/devices")

    def test_unknown_methods_and_events(self):
        app = self.plugin("")
        self.assertIsNone(app.event("go", "click"))  # nobody listens
        with self.assertRaises(RpcError) as e:
            app.request("table/sort", {}).wait()
        self.assertEqual(e.exception.code, -32601)


class Terminals(PluginCase):
    def term(self, body):
        main = self.tmp / "main.py"
        main.write_text("from pybenchide_plugin import *\nimport threading, time\nplugin = Plugin()\n"
                        "@plugin.on_start\ndef start(ctx):\n"
                        "    ctx.show(column(button('go', 'Go'), label('', id='said'), terminal('term')))\n"
                        + textwrap.dedent(body) + "\nplugin.run()\n", encoding="utf-8")
        return self.open(main)

    def test_typing_comes_in_order_and_goes_back(self):
        app = self.term("""
            @plugin.on_input("term")
            def typed(ctx, data):
                ctx.terminal("term").write(data.upper())
            """)
        for c in "show version \u00e9\r":
            app.type("term", c)
        app.wait_output("term", "SHOW VERSION \u00e9\r".encode())

    def test_the_size_is_known_and_followed(self):
        app = self.term("""
            @plugin.on("go", "click")
            def go(ctx, event):
                ctx.update("said", text=str(ctx.terminal("term").size))
            @plugin.on_resize("term")
            def resized(ctx, cols, rows):
                ctx.terminal("term").write(f"[{cols}x{rows}]")
            """)
        app.wait_output("term", "[80x24]")
        app.resize("term", 132, 50)
        app.wait_output("term", "[132x50]")
        app.event("go", "click")
        self.assertEqual(app.parts["said"]["text"], "(132, 50)")

    def test_a_flood_waits_for_the_terminal_and_typing_still_works(self):
        app = self.term("""
            @plugin.on("go", "click")
            def go(ctx, event):
                ctx.terminal("term").write(b"x" * 5_000_000)
            @plugin.on_input("term")
            def typed(ctx, data):
                ctx.update("said", text=data.decode())
            """)
        app.show_output = False
        flood = app.send_event("go", "click")
        time.sleep(0.7)
        held = len(app.output["term"])
        self.assertLess(held, 300_000)
        app.type("term", "\x03")
        app.wait(lambda: app.parts["said"]["text"] == "\x03", 5, "the key")
        self.assertIsNone(flood.answer)
        app.show_output = True
        app.notify("terminal/ack", {"id": "term", "bytes": held})
        flood.wait(20)
        app.wait(lambda: len(app.output["term"]) == 5_000_000, 10, "all of it")

    def test_a_flood_can_be_stopped_and_closed(self):
        body = """
            @plugin.on("go", "click")
            def go(ctx, event):
                while True:
                    ctx.terminal("term").write(b"x" * 100_000)
            """
        app = self.term(body)
        app.show_output = False
        flood = app.send_event("go", "click")
        time.sleep(0.4)
        flood.cancel()
        with self.assertRaises(RpcError):
            flood.wait(5)
        app.send_event("go", "click")
        time.sleep(0.2)
        self.assertEqual(app.close(), 0)

    def test_a_bad_handler_does_not_make_the_keyboard_dead(self):
        app = self.term("""
            @plugin.on_input("term")
            def typed(ctx, data):
                if data == b"!":
                    raise OSError("lost")
                ctx.terminal("term").write(data)
            """)
        app.type("term", "!")
        app.type("term", "ok")
        app.wait_output("term", "ok")
        self.assertEqual(app.tab["status"], "lost")


class Values(unittest.TestCase):
    def test_no_value_loses_digits_or_breaks_json(self):
        import datetime
        import decimal
        for value, want in [(None, None), (True, True), (5, 5), (2**53, 2**53),
                            (2**53 + 1, "9007199254740993"), (0.5, 0.5), (float("nan"), "nan"),
                            (decimal.Decimal("1.10"), "1.10"), (b"abc", "<3 bytes>"),
                            (datetime.datetime(2026, 12, 23, 9, 5), "2026-12-23 09:05:00"),
                            (datetime.date(2026, 12, 23), "2026-12-23"), ("", "")]:
            got = _table.cell(value)
            self.assertEqual((type(got), got), (type(want), want))
            json.dumps(got, allow_nan=False)
        self.assertEqual(len(_table.cell("x" * 5000)), 1001)
        self.assertEqual(_table.whole("x" * 5000), "x" * 5000)
        self.assertEqual(_table.whole(b"\x00\xff"), "00 ff")

    def test_mistakes_in_a_screen_are_errors(self):
        with self.assertRaisesRegex(ValueError, "two parts"):
            check_screen(column(label("a", id="x"), split(label("b", id="x"))))
        with self.assertRaises(ValueError):
            split(label("a"), sizes=[1, 2])
        with self.assertRaises(ValueError):
            field("mode", kind="choice")
        with self.assertRaises(ValueError):
            field("mode", kind="slider")


if __name__ == "__main__":
    unittest.main()
