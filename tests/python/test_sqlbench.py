"""SQL Bench through FakeApp."""
import pathlib
import sqlite3
import sys
import time
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "resources" / "python"), str(ROOT / "plugins" / "sqlbench"),
                str(ROOT / "tests" / "python")]

import sqlite  # noqa: E402
from pybenchide_plugin import RpcError  # noqa: E402
from test_pybenchide_plugin import ENDLESS, PluginCase  # noqa: E402

MAIN = ROOT / "plugins" / "sqlbench" / "main.py"


class SqlBench(PluginCase):
    def setUp(self):
        super().setUp()
        self.db = self.tmp / "net work.db"  # a space, for the file: URI
        with sqlite3.connect(self.db) as c:
            c.executescript("""
                create table devices (id integer primary key, name text not null, mtu int);
                create table "odd ""name" (a);
                create view big as select * from devices where mtu > 9000;
                insert into devices values (1, 'denver1', 9192), (2, 'seattle1', 1500);""")
        c.close()
        self.app = self.open(MAIN)

    def open_db(self):
        self.app.answers["host/pickFile"] = str(self.db)
        self.app.event("open", "click")

    def run_sql(self, text, selection="", cursor=0):
        self.app.event("query", "run", text=text, selection=selection, cursor=cursor)

    def test_the_tree_and_showing_rows(self):
        self.open_db()
        [top] = self.app.children("schema")
        self.assertEqual(top["text"], "net work.db")
        names = self.app.children("schema", top["key"])
        self.assertEqual([n["text"] for n in names], ["devices", 'odd "name', "big (view)"])
        self.assertEqual([n["text"] for n in self.app.children("schema", names[0]["key"])],
                         ["id  INTEGER  \u00b7 key", "name  TEXT", "mtu  INT"])
        for n, want in ((names[0], [[1, "denver1", 9192], [2, "seattle1", 1500]]), (names[1], []),
                        (names[2], [[1, "denver1", 9192]])):
            self.app.event("schema", "activate", node=n["key"])
            self.assertEqual(self.app.rows("result"), want)
        self.app.event("schema", "menu", node=names[0]["key"], item="Show CREATE")
        self.assertIn("create table devices".lower(), self.app.cell("result", 0, 0).lower())

    def test_it_runs_the_statement_the_caret_is_in(self):
        self.open_db()
        text = "select 'one';\nselect 'two; still two';\n\nselect 'three'"
        for cursor, want in ((0, "one"), (13, "one"), (14, "two; still two"), (60, "three")):
            self.run_sql(text, cursor=cursor)
            self.assertEqual(self.app.rows("result"), [[want]])
        self.run_sql(text, selection="select 5; select 6", cursor=0)
        self.assertEqual(self.app.rows("result"), [[6]])

    def test_read_only_until_the_user_says_otherwise(self):
        self.open_db()
        with self.assertRaisesRegex(RpcError, "readonly"):
            self.run_sql("delete from devices")
        [top] = self.app.children("schema")
        self.app.answers["host/confirm"] = False
        self.app.event("schema", "menu", node=top["key"], item="Allow Changes")
        with self.assertRaisesRegex(RpcError, "readonly"):
            self.run_sql("delete from devices")
        self.app.answers["host/confirm"] = True
        self.app.event("schema", "menu", node=top["key"], item="Allow Changes")
        self.run_sql("update devices set mtu = 9000 where mtu < 9000")
        self.assertIn("1 row changed", self.app.tab["status"])
        with sqlite3.connect(self.db) as c:
            self.assertEqual(c.execute("select min(mtu) from devices").fetchone(), (9000,))
        c.close()
        self.app.event("schema", "menu", node=top["key"], item="Make Read-Only")
        with self.assertRaisesRegex(RpcError, "readonly"):
            self.run_sql("delete from devices")

    def test_a_long_query_stops_and_the_tree_does_not_wait_for_it(self):
        self.open_db()
        [top] = self.app.children("schema")
        pending = self.app.send_event("query", "run", text=ENDLESS, selection="", cursor=0)
        time.sleep(0.3)
        self.assertEqual(len(self.app.children("schema", top["key"])), 3)
        pending.cancel()
        with self.assertRaises(RpcError):
            pending.wait(5)
        self.run_sql("select 1")
        self.assertEqual(self.app.rows("result"), [[1]])

    def test_files_that_are_not_databases(self):
        self.app.answers["host/pickFile"] = str(MAIN)
        with self.assertRaisesRegex(RpcError, "not an SQLite database"):
            self.app.event("open", "click")
        self.app.answers["host/pickFile"] = str(self.tmp / "no.db")
        with self.assertRaisesRegex(RpcError, "not there"):
            self.app.event("open", "click")
        self.assertFalse((self.tmp / "no.db").exists())
        self.assertEqual(self.app.children("schema"), [])
        self.run_sql("select 1")
        self.assertEqual(self.app.tab["status"], "Open a database first.")

    def test_it_remembers_and_a_broken_file_does_not_stop_it(self):
        self.open_db()
        self.run_sql("select 7")
        self.app.close()
        again = self.open(MAIN)
        self.assertEqual(again.parts["query"]["text"], "select 7")
        [top] = again.children("schema")
        again.event("schema", "menu", node=top["key"], item="Remove from List")
        self.assertEqual(again.children("schema"), [])
        self.assertTrue(self.db.exists())
        again.close()
        (self.tmp / "data" / "connections.json").write_text('[{"nope": 1}]')
        self.assertEqual(self.open(MAIN).children("schema"), [])

    def test_split(self):
        trigger = "create trigger t after insert on a begin select 1; select 2; end;"
        text = trigger + " select 3 -- ; not here\n;"
        self.assertEqual([text[a:b].strip() for a, b in sqlite.split(text)],
                         [trigger, "select 3 -- ; not here\n;"])
        self.assertEqual(sqlite.split("  \n"), [])
        self.assertEqual(sqlite.statement_at("", 0), "")


if __name__ == "__main__":
    unittest.main()
