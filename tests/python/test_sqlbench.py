"""SQL Bench through FakeApp."""
import csv
import pathlib
import sqlite3
import sys
import time
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "resources" / "python"), str(ROOT / "plugins" / "sqlbench"),
                str(ROOT / "tests" / "python")]

import editing  # noqa: E402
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
        top = self.app.children("schema")[0]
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
        top = self.app.children("schema")[0]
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
        top = self.app.children("schema")[0]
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
        top, recent = again.children("schema")
        again.event("schema", "menu", node=top["key"], item="Remove from List")
        self.assertEqual(again.children("schema"), [recent])
        self.assertTrue(self.db.exists())
        again.close()
        (self.tmp / "data" / "connections.json").write_text('[{"nope": 1}]')
        self.assertEqual(self.open(MAIN).children("schema"), [recent])

    def test_split(self):
        trigger = "create trigger t after insert on a begin select 1; select 2; end;"
        text = trigger + " select 3 -- ; not here\n;"
        self.assertEqual([text[a:b].strip() for a, b in sqlite.split(text)],
                         [trigger, "select 3 -- ; not here\n;"])
        self.assertEqual(sqlite.split("  \n"), [])
        self.assertEqual(sqlite.statement_at("", 0), "")

    # --- changing values ---

    def allow(self):
        self.app.answers["host/confirm"] = True
        self.app.event("changes", "click")

    def edit(self, row, column, value, **data):
        self.app.event("result", "edit", **{"row": row, "column": column, "value": value,
                                            "version": self.app.parts["result"]["version"], **data})

    def in_db(self, sql):
        c = sqlite3.connect(self.db)
        try:
            return c.execute(sql).fetchall()
        finally:
            c.close()

    def setup_sql(self, sql):
        c = sqlite3.connect(self.db)
        c.executescript(sql)
        c.close()

    def test_a_value_is_changed_and_put_back(self):
        self.open_db()
        self.run_sql("select * from devices")
        self.assertEqual(self.app.parts["result"]["editable"], [])  # read-only
        self.allow()  # which reads it again
        self.assertEqual(self.app.parts["result"]["editable"], [1, 2])  # not the key
        self.assertEqual(self.app.columns("result"), ["id", "name", "mtu"])
        self.edit(1, 2, "9000")
        self.assertEqual(self.app.parts["result"]["changed"], [1])
        self.assertEqual(self.app.rows("result")[1], [2, "seattle1", 9000])
        self.assertEqual(self.in_db("select mtu, typeof(mtu) from devices order by id"),
                         [(9192, "integer"), (9000, "integer")])
        self.assertEqual(self.app.tab["status"], "devices.mtu: 1500 is now 9000")
        self.app.event("result", "menu", row=0, column=2, item="Set to NULL",
                       version=self.app.parts["result"]["version"])
        self.assertIsNone(self.app.rows("result")[0][2])
        self.app.event("undo", "click")
        self.app.event("undo", "click")
        self.assertIs(self.app.parts["undo"]["enabled"], False)
        self.assertEqual(self.app.rows("result"), [[1, "denver1", 9192], [2, "seattle1", 1500]])
        self.assertEqual(self.in_db("select mtu from devices order by id"), [(9192,), (1500,)])

    def test_the_row_that_is_changed_is_the_one_on_the_screen(self):
        self.open_db()
        self.allow()
        self.run_sql("select mtu, d.name from devices as d where mtu > 1 order by 2 desc")
        self.assertEqual(self.app.rows("result"), [[1500, "seattle1"], [9192, "denver1"]])
        self.edit(0, 1, "tampa1")
        self.assertEqual(self.in_db("select id, name from devices order by id"),
                         [(1, "denver1"), (2, "tampa1")])

    def test_changes_that_are_refused(self):
        self.setup_sql("create table t (k text primary key, n int, r real, d date, x, b blob);"
                       "insert into t values ('a', 1, 1.5, '2026-12-24', 7, x'00ff')")
        self.open_db()
        self.allow()
        self.run_sql("select * from t")
        old = self.app.parts["result"]["version"]
        for column, value, why in ((1, "abc", "needs a number"), (1, "", "Set to NULL"),
                                   (1, "9223372036854775808", "can hold"), (2, "1e999", "can hold"),
                                   (5, "00", "holds bytes")):
            with self.subTest(value), self.assertRaisesRegex(RpcError, why):
                self.edit(0, column, value)
        for column, value in ((3, "2027-01-01"), (4, "8"), (2, "2"), (0, "007")):
            self.edit(0, column, value)
        self.assertEqual(self.in_db("select k, n, r, d, x, typeof(x) from t"),
                         [("007", 1, 2.0, "2027-01-01", 8, "integer")])
        # Changed by another program since.
        self.setup_sql("update t set n = 5")
        with self.assertRaisesRegex(RpcError, "not as it was"):
            self.edit(0, 3, "2028-01-01")
        self.run_sql("select * from devices")
        with self.assertRaisesRegex(RpcError, "not the ones"):
            self.edit(0, 1, "x", version=old)
        self.app.event("changes", "click")  # read-only again
        with self.assertRaisesRegex(RpcError, "not the ones"):
            self.edit(0, 1, "x")
        self.assertEqual(self.in_db("select name from devices where id = 1"), [("denver1",)])

    def test_a_constraint_and_a_trigger(self):
        self.setup_sql("create table t (n int check (n < 10), seen text);"
                       "create trigger up after update of n on t begin "
                       "update t set seen = 'by trigger' where rowid = new.rowid; end;"
                       "insert into t values (1, null)")
        self.open_db()
        self.allow()
        self.run_sql("select n, seen from t")
        with self.assertRaisesRegex(RpcError, "CHECK"):
            self.edit(0, 0, "11")
        self.edit(0, 0, "2")
        self.assertEqual(self.app.rows("result"), [[2, "by trigger"]])
        self.app.event("undo", "click")
        self.assertEqual(self.in_db("select n from t"), [(1,)])

    def test_which_results_can_be_changed(self):
        self.setup_sql("""create table wr (a text, b int, c int as (b * 2), primary key (a, b)) without rowid;
            create table odd (rowid text, v); create table "group" ("from" text, "a,b" text);""")
        c = sqlite3.connect(self.db, isolation_level=None)
        self.addCleanup(c.close)
        for sql, want in (
                ("select * from devices", [1, 2]),
                ("SELECT name, mtu FROM \"devices\" WHERE mtu > 5 ORDER BY 1 LIMIT 5, 10;", [0, 1]),
                ("select d.name -- from x, y\nfrom devices d /* join */", [0]),
                ("select name from devices where id in (select id from big group by id)", [0]),
                ("select * from wr", []), ("select v, rowid from odd", [0, 1]),
                ('select "from", [a,b] from "group"', [0, 1]),
                ("select * from devices where name not in ('a')", [1, 2]),
                *((sql, None) for sql in (
                    "select * from devices, wr", "select * from devices join wr",
                    "select * from devices left join wr on 1", "select count(*) from devices",
                    "select name, count(*) from devices group by name", "select distinct name from devices",
                    "select upper(name) from devices", "select name as mtu from devices",
                    "select mtu + 1 from devices", "select * from big", "select 'x' from devices",
                    'select "nope" from devices', "select name from devices union select 1",
                    "select * from devices where 1 except select 1, 2, 3",
                    "with t as (select 1) select * from t", "select * from (select * from devices)",
                    "select * from main.devices", "select x.name from devices d",
                    "select * from pragma_table_info('devices')", "select * from sqlite_master",
                    "select max(mtu) over () from devices", "delete from devices", "", "select",
                    "select * from", "select * from devices as", "select name, from devices",
                    "select 1; select * from devices"))):
            with self.subTest(sql):
                got = editing.origin(c, sql)
                self.assertEqual(got and got.editable(), want)
                if got:
                    self.assertEqual(len(c.execute(got.sql).description), len(got.columns) + len(got.keys))
        c.execute("create temp table devices (id, name, mtu)")
        self.assertIsNone(editing.origin(c, "select * from devices"))

    def test_a_table_without_rowids(self):
        self.setup_sql("create table wr (a text, b int, v text, primary key (a, b)) without rowid;"
                       "insert into wr values ('x', 1, 'one'), ('x', 2, 'two')")
        self.open_db()
        self.allow()
        self.run_sql("select v, b from wr order by b desc")
        self.assertEqual(self.app.parts["result"]["editable"], [0])
        self.edit(0, 0, "TWO")
        self.assertEqual(self.in_db("select v from wr order by b"), [("one",), ("TWO",)])

    def test_a_transaction(self):
        self.open_db()
        self.allow()
        self.run_sql("begin")
        self.assertIn("in a transaction", self.app.parts["where"]["text"])
        self.assertIs(self.app.tab["busy"], True)
        self.run_sql("select * from devices")
        self.edit(0, 2, "1")
        self.assertEqual(self.in_db("select mtu from devices where id = 1"), [(9192,)])
        self.run_sql("rollback")
        self.assertIs(self.app.tab["busy"], False)
        with self.assertRaisesRegex(RpcError, "not as it was"):
            self.app.event("undo", "click")
        self.run_sql("begin; update devices set mtu = 3", selection="begin; update devices set mtu = 3")
        self.app.answers["host/confirm"] = False
        self.app.event("changes", "click")
        self.assertIn("in a transaction", self.app.parts["where"]["text"])
        self.app.answers["host/confirm"] = True
        self.app.event("changes", "click")
        self.assertIn("read-only", self.app.parts["where"]["text"])
        self.setup_sql("update devices set mtu = 4")  # and the file is not locked

    # --- the rest ---

    def test_find(self):
        self.setup_sql("insert into devices values (3, '100%_a', 7), (4, 'it''s \\ here', 1009)")
        self.open_db()
        with self.assertRaisesRegex(RpcError, "Double-click a table"):
            self.app.event("find", "submit", values={"text": "x"})
        self.app.event("schema", "activate", node=[str(self.db), "devices"])
        for text, ids in (("DENVER", [1]), ("100", [3, 4]), ("%", [3]), ("_", [3]), ("it's \\", [4]),
                          ("nope", []), ("", [1, 2, 3, 4])):
            with self.subTest(text):
                self.app.event("find", "submit", values={"text": text})
                self.assertEqual([r[0] for r in self.app.rows("result")], ids)
        self.run_sql("select 1")
        self.assertIs(self.app.parts["find"]["enabled"], False)

    def test_export(self):
        self.setup_sql("create table many (n, t); insert into many "
                       "with recursive c(n) as (select 1 union all select n + 1 from c where n < 5000) "
                       "select n, 'a,\"b\"' || char(10) || n from c; update many set t = null where n = 2")
        self.open_db()
        self.run_sql("select * from many")
        self.app.answers["host/pickFile"] = str(self.tmp / "out")
        self.app.event("export", "click")
        self.assertIn("Wrote 5,000 rows", self.app.tab["status"])
        with (self.tmp / "out.csv").open(newline="", encoding="utf-8") as f:
            rows = list(csv.reader(f))
        self.assertEqual(rows[0], ["n", "t"])
        self.assertEqual((rows[1], rows[2]), (["1", 'a,"b"\n1'], ["2", ""]))
        self.assertEqual(len(rows), 5001)
        self.assertEqual([p.name for p in self.tmp.glob("*.part")], [])
        self.assertEqual(self.app.rows("result", 4999), [[5000, 'a,"b"\n5000']])

    def test_indexes_triggers_and_counting(self):
        self.setup_sql("create unique index by_name on devices (name, mtu);"
                       "create trigger tr after insert on devices begin select 1; end;")
        self.open_db()
        path = str(self.db)
        last = self.app.children("schema", [path, "devices"])[-2:]
        self.assertEqual([n["text"] for n in last],
                         ["by_name  (name, mtu)  \u00b7 unique index", "tr   \u00b7 trigger"])
        for n, want in zip(last, ("create unique index by_name", "create trigger tr")):
            self.app.event("schema", "menu", node=n["key"], item="Show CREATE")
            self.assertIn(want, self.app.cell("result", 0, 0).lower())
        self.app.event("schema", "menu", node=[path, "devices"], item="Count Rows")
        self.assertEqual(self.app.tab["status"], "devices: 2 rows")

    def test_recent_queries(self):
        self.open_db()
        for n in (1, 2, 1):
            self.run_sql(f"select {n}")
        got = self.app.children("schema", "recent")
        self.assertEqual([n["text"] for n in got], ["select 1", "select 2"])
        self.app.event("schema", "menu", node=got[1]["key"], item="Run")
        self.assertEqual(self.app.rows("result"), [[2]])
        self.app.answers["host/confirm"] = True
        self.app.event("schema", "activate", node=got[1]["key"])
        self.assertEqual(self.app.parts["query"]["text"], "select 2")
        self.app.event("schema", "menu", node="recent", item="Remove All")
        self.assertEqual(len(self.app.children("schema")), 1)


if __name__ == "__main__":
    unittest.main()
