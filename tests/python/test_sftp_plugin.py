"""The SFTP plugin through FakeApp, against a server made with paramiko. Needs
what plugins/sftp/plugin.json requires; skipped without it.
"""
import json
import os
import pathlib
import posixpath
import stat
import sys
import time
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "resources" / "python"), str(ROOT / "tests" / "python")]

import test_ssh_plugin as ssh  # noqa: E402
from pybenchide_plugin import RpcError  # noqa: E402
from pybenchide_plugin.testing import FakeApp  # noqa: E402

PLUGIN = ROOT / "plugins" / "sftp"
# plugins/ssh has the ones to edit. Then, from the top of the repository:
#   cp plugins/ssh/{algorithms,connection,hostkeys,prompter,sessions}.py plugins/sftp/
FILES = ("algorithms.py", "connection.py", "hostkeys.py", "prompter.py", "sessions.py")

if ssh.READY:
    import paramiko
    from paramiko import SFTP_OK, SFTPAttributes, SFTPHandle, SFTPServer, SFTPServerInterface

    def answer(call):
        """What paramiko wants instead of an OSError."""
        def wrapped(*a):
            try:
                got = call(*a)
                return SFTP_OK if got is None else got
            except OSError as e:
                return SFTPServer.convert_errno(e.errno)
        return wrapped

    class Files(SFTPServerInterface):
        """A folder of the test's, as the server's "/". `server` is the Device."""

        def __init__(self, server, *a, **kw):
            super().__init__(server, *a, **kw)
            self.device = server
            server.channels += 1

        def _at(self, path):
            return str(self.device.root) + posixpath.normpath("/" + path.lstrip("/"))

        def canonicalize(self, path):
            path = posixpath.normpath("/" + path.lstrip("/"))
            if path.count("/") == 1 and os.path.islink(str(self.device.root) + path):
                return "/" + os.readlink(str(self.device.root) + path)  # enough for a test
            return path

        @answer
        def list_folder(self, path):
            out = []
            time.sleep(self.device.thinks)
            for name in os.listdir(self._at(path)):
                a = SFTPAttributes.from_stat(os.lstat(os.path.join(self._at(path), name)))
                a.filename = name
                out.append(a)
            for name in self.device.names:
                a = SFTPAttributes()
                a.filename, a.st_mode, a.st_size = name, stat.S_IFREG | 0o644, 3
                out.append(a)
            return out

        @answer
        def stat(self, path):
            return SFTPAttributes.from_stat(os.stat(self._at(path)))

        @answer
        def lstat(self, path):
            return SFTPAttributes.from_stat(os.lstat(self._at(path)))

        @answer
        def open(self, path, flags, attr):
            f = os.fdopen(os.open(self._at(path), flags | getattr(os, "O_BINARY", 0), 0o644),
                          "rb" if not flags & (os.O_WRONLY | os.O_RDWR) else "wb")
            handle = Handle(flags)
            handle.device = self.device
            handle.readfile = handle.writefile = f
            return handle

        @answer
        def remove(self, path):
            os.remove(self._at(path))

        @answer
        def rename(self, old, new):
            if os.path.lexists(self._at(new)):
                raise FileExistsError(17, "there")
            os.rename(self._at(old), self._at(new))

        def posix_rename(self, old, new):
            if not self.device.replaces:
                return paramiko.SFTP_OP_UNSUPPORTED
            return answer(os.replace)(self._at(old), self._at(new))

        @answer
        def mkdir(self, path, attr):
            os.mkdir(self._at(path))

        @answer
        def chattr(self, path, attr):
            SFTPServer.set_file_attr(self._at(path), attr)

    class Handle(SFTPHandle):
        def read(self, offset, length):
            time.sleep(self.device.slow)
            return super().read(offset, length)

        def write(self, offset, data):
            time.sleep(self.device.slow)
            self.device.written += len(data)
            if self.device.full and self.device.written > self.device.full:
                return paramiko.SFTP_FAILURE
            return super().write(offset, data)


class FileServer(ssh.Device):
    def __init__(self, root, **kw):
        self.root = root
        self.names = []       # more that each folder says it has
        self.replaces = True  # has posix-rename
        self.slow = 0         # seconds for each block
        self.thinks = 0       # seconds for each listing
        self.full = 0         # bytes that fit
        self.written = self.channels = 0
        self.most = 99        # channels allowed at a time
        self.sftp = True
        super().__init__(**kw)

    def check_channel_request(self, kind, chanid):
        return (paramiko.OPEN_SUCCEEDED if self.channels < self.most
                else paramiko.OPEN_FAILED_RESOURCE_SHORTAGE)

    def check_channel_subsystem_request(self, channel, name):
        if name != "sftp" or not self.sftp:
            return False
        SFTPServer(channel, name, self, Files).start()
        return True


@unittest.skipUnless(ssh.READY, "paramiko and PyYAML are not installed")
class Sftp(ssh.Ssh):
    """With Ssh's setUp and helpers; its tests are taken out below."""

    def setUp(self):
        super().setUp()
        self.here, self.there = self.tmp / "here", self.tmp / "there"
        self.here.mkdir()
        self.there.mkdir()
        # As ~/.pybenchide/plugins has it: the SSH plugin's is beside it.
        self.data = self.tmp / "plugins" / "sftp" / "data"
        self.data.mkdir(parents=True)

    @property
    def app(self):
        if self._app is None:
            self._app = FakeApp(PLUGIN / "main.py", self.data, project_dir=self.here)
            self.addCleanup(self._app._stderr.close)
            self.addCleanup(self._app.close)
        return self._app

    def server(self, **kw):
        server = FileServer(self.there, keys=[ssh.USER_KEY], **kw)
        self.addCleanup(server.close)
        return server

    def join(self, server, count=1, **kw):
        self.connect(server, key=self.key_file(), **kw)
        self.app.wait(lambda: self.said().count("Connected") >= count, 20, "connected")
        self.app.wait(lambda: self.app.parts["upload"].get("enabled"), 10, "the other side")

    def names(self, part, node=None):
        return [n["text"].split(" \u00b7 ")[0] for n in self.app.children(part, node)]

    def end(self, *texts):
        """Waits for the copy to have ended, and to have said that."""
        self.app.wait(lambda: self.app.parts["stop"].get("visible") is False
                      and all(t in self.app.tab.get("status", "") for t in texts), 30,
                      f"{texts}")
        return self.app.tab["status"]

    def pick(self, part, path):
        self.app.event(part, "select", node=str(path))

    # --- the files that are the SSH plugin's ---

    def test_the_shared_files_are_the_same(self):
        for name in FILES:
            self.assertEqual((PLUGIN / name).read_bytes(),
                             (ROOT / "plugins" / "ssh" / name).read_bytes(),
                             f"{name}: edit the one in plugins/ssh, and copy it to plugins/sftp")
        ours, theirs = [json.loads((ROOT / "plugins" / p / "plugin.json").read_text())["requires"]
                        for p in ("sftp", "ssh")]
        self.assertEqual(ours, theirs)

    def test_the_ssh_plugins_sessions_and_defaults(self):
        server = self.server()
        book = self.tmp / "s.yaml"
        book.write_text(f"- folder: denver\n  sessions:\n    - {{display_name: files1, "
                        f"host: 127.0.0.1, port: {server.port}}}\n")
        beside = self.data.parent.parent / "ssh" / "data"
        beside.mkdir(parents=True)
        (beside / "settings.json").write_text(json.dumps(
            {"sessions": str(book), "user": "scott", "key": self.key_file()}))
        app = self.app
        self.assertEqual(self.names("sessions"), ["denver"])
        app.event("sessions", "activate", node=app.children("sessions", "denver")[0]["key"])
        app.wait_output("term", "Connected")
        app.wait(lambda: "files1" in app.parts["where"]["text"], 5, "its name")

    # --- looking around ---

    def test_both_sides(self):
        (self.here / "zeta").mkdir()
        (self.here / "a.zip").write_bytes(b"x" * 2048)
        (self.there / "images").mkdir()
        (self.there / "images" / "boot.swi").write_bytes(b"12345")
        self.assertEqual([n["text"] for n in self.app.children("local")], ["zeta", "a.zip \u00b7 2.0 KB"])
        self.assertEqual(self.app.children("remote"), [])
        self.assertIs(self.app.parts["upload"]["enabled"], False)
        self.join(self.server())
        self.assertEqual(self.names("remote"), ["images"])
        self.assertEqual(self.names("remote", "/images"), ["boot.swi"])
        self.assertIs(self.app.parts["pane"]["visible"], False)
        self.app.event("remote", "activate", node="/images")
        self.assertEqual(self.names("remote"), ["boot.swi"])
        self.assertEqual(self.app.parts["remote_go"]["values"], {"path": "/images"})
        self.app.event("remote_up", "click")
        self.assertEqual(self.names("remote"), ["images"])
        self.app.event("remote_go", "submit", values={"path": "images"})
        self.assertEqual(self.names("remote"), ["boot.swi"])
        for path, said in (("/nowhere", "/nowhere"), ("/images/boot.swi", "not a folder")):
            with self.assertRaisesRegex(RpcError, said):
                self.app.event("remote_go", "submit", values={"path": path})
        self.assertEqual(self.app.parts["remote_go"]["values"], {"path": "/images"})
        self.app.event("local", "activate", node=str(self.here / "zeta"))
        self.assertEqual(self.names("local"), [])

    def test_filters(self):
        for top in (self.here, self.there):
            for name in ("login_audit_1", "login_audit_2", ".idea"):
                (top / name).mkdir()
            (top / "login_audit_1" / "notes").write_text("n")
            for name in ("Tool.ZIP", "zipped.txt", "app.py"):
                (top / name).write_text("x")
        self.join(self.server())
        for part, base in (("local", str(self.here) + os.sep), ("remote", "/")):
            with self.subTest(part):
                self.names(part)
                self.pick(part, base + "app.py")

                def find(text):
                    self.app.event(f"{part}_filter", "submit", values={"name": text})
                    return self.names(part)
                self.assertEqual(find("zip"), ["Tool.ZIP", "zipped.txt"])
                self.app.wait(lambda: self.app.tab["status"] == "2 of 6 match zip", 5, "a count")
                self.assertEqual(find("*.zip"), ["Tool.ZIP"])
                with self.assertRaisesRegex(RpcError, "Select a file"):  # it is not shown now
                    self.app.event("upload" if part == "local" else "download", "click")
                # What is in a folder that was found is all there.
                self.assertEqual(find("audit_1"), ["login_audit_1"])
                self.assertEqual(self.names(part, base + "login_audit_1"), ["notes"])
                here = self.app.parts[f"{part}_go"].get("values") or {"path": str(self.here)}
                self.app.event(f"{part}_go", "submit", values=here)  # reads it again
                self.assertEqual(self.names(part), ["login_audit_1"])
                self.app.event(part, "activate", node=base + "login_audit_1")
                self.assertEqual(self.names(part), ["notes"])
                self.assertEqual(self.app.parts[f"{part}_filter"]["values"], {"name": ""})
                self.app.event(f"{part}_up", "click")
                self.assertEqual(len(find("")), 6)

    def test_dotfiles(self):
        (self.here / "proj").mkdir()
        for name in (".env", "a"):
            (self.here / "proj" / name).write_text("x")
        (self.there / ".ssh").mkdir()
        (self.data / "settings.json").write_text('{"sessions": "/gone.yaml"}')
        self.join(self.server())
        self.assertEqual(self.names("remote"), [".ssh"])
        self.app.event("dotfiles", "click")
        self.assertEqual(self.app.parts["dotfiles"]["text"], "Show Dotfiles")
        self.assertEqual(self.names("remote"), [])
        proj = str(self.here / "proj")
        self.names("local")
        self.assertEqual(self.names("local", proj), ["a"])
        # Hidden is not left out.
        self.app.event("local", "menu", node=proj, item="Upload")
        self.end("Uploaded 2 of 2 files")
        self.assertTrue((self.there / "proj" / ".env").is_file())
        self.assertEqual(json.loads((self.data / "settings.json").read_text()),
                         {"sessions": "/gone.yaml", "dotfiles": "hide"})

    def test_a_server_without_sftp(self):
        server = self.server()
        server.sftp = False
        self.connect(server, key=self.key_file())
        self.down()
        self.assertIn("no SFTP to offer", self.app.tab["status"])

    def test_a_server_that_gives_one_channel(self):
        (self.here / "a").write_bytes(b"a")
        server = self.server()
        server.most = 1
        self.join(server)
        self.app.event("local", "activate", node=str(self.here / "a"))
        self.end("Uploaded a")
        self.assertEqual(self.names("remote"), ["a"])

    def test_the_connection_going_away_and_enter(self):
        (self.there / "images").mkdir()
        server = self.server()
        self.join(server)
        self.names("remote")
        self.app.event("remote", "activate", node="/images")
        server.transports[-1].close()
        self.down()
        self.assertIs(self.app.parts["download"]["enabled"], False)
        self.app.type("term", "\r")
        self.app.wait(lambda: self.app.parts["download"]["enabled"], 20, "connected again")
        self.assertEqual(self.app.parts["remote_go"]["values"], {"path": "/images"})

    # --- copying ---

    def test_a_file_each_way(self):
        data = os.urandom(3_000_000)
        up = self.here / "tool.zip"
        up.write_bytes(data)
        os.utime(up, (1_700_000_000, 1_700_000_000))
        if os.name != "nt":
            up.chmod(0o750)
        (self.there / "srv").mkdir()
        self.join(self.server())
        self.names("remote")
        self.pick("local", up)
        self.pick("remote", "/srv")
        self.assertEqual(self.app.parts["up"]["text"], "tool.zip to /srv")
        self.app.event("upload", "click")
        self.end("Uploaded tool.zip (2.9 MB) to /srv")
        got = self.there / "srv" / "tool.zip"
        self.assertEqual(got.read_bytes(), data)
        self.assertEqual(int(got.stat().st_mtime), 1_700_000_000)
        if os.name != "nt":
            self.assertEqual(got.stat().st_mode & 0o777, 0o750)
        self.assertEqual(os.listdir(self.there / "srv"), ["tool.zip"])

        up.unlink()
        self.names("remote", "/srv")
        self.app.event("remote", "menu", node="/srv/tool.zip", item="Download")
        self.end("Downloaded tool.zip")
        self.assertEqual(up.read_bytes(), data)
        self.assertEqual(int(up.stat().st_mtime), 1_700_000_000)
        self.assertEqual(os.listdir(self.here), ["tool.zip"])

    def test_an_older_pybenchide_is_told(self):
        (self.tmp / "old").mkdir()
        app = FakeApp(ROOT / "plugins" / "sftp" / "main.py", self.tmp / "old", app_version="0.9.3")
        self.addCleanup(app.close)
        self.assertIn("needs pybenchide 0.9.4", app.tab["status"])
        self.assertIsNone(app.root)

    def test_a_folder_selected_while_another_is_still_being_read(self):
        (self.here / "a").write_text("a")
        for name in ("d1", "d2"):
            (self.there / name).mkdir()
        server = self.server()
        self.join(server)
        self.names("remote")
        self.pick("local", self.here / "a")
        server.thinks = 0.7
        reading = [self.app.request("tree/children", {"id": "remote", "node": n})
                   for n in ("/d1", "/d2")]
        selected = self.app.send_event("remote", "select", node="/d2")
        self.app.event("upload", "click")
        self.end("Uploaded a (1 B) to /d2")
        for x in (*reading, selected):
            x.wait()

    def tree(self, top):
        for path, text in (("a.txt", "a"), ("sub/b.txt", "bb"), ("sub/deep/c.txt", ""), ("sub/d", "d")):
            (top / path).parent.mkdir(parents=True, exist_ok=True)
            (top / path).write_text(text)
        (top / "empty").mkdir()

    def same(self, a, b):
        def all_of(top):
            return {str(p.relative_to(top)): p.read_bytes() if p.is_file() else None
                    for p in top.rglob("*")}
        self.assertEqual(all_of(a), all_of(b))

    def test_a_folder_each_way(self):
        self.tree(self.here / "proj")
        self.join(self.server())
        self.app.event("local", "menu", node=str(self.here / "proj"), item="Upload")
        self.end("Uploaded 4 of 4 files")
        self.same(self.here / "proj", self.there / "proj")
        os.rename(self.here / "proj", self.here / "was")
        self.names("remote")
        self.pick("remote", "/proj")
        self.app.event("download", "click")
        self.end("Downloaded 4 of 4 files")
        self.same(self.here / "was", self.here / "proj")

    def test_what_is_there_already(self):
        self.tree(self.here / "proj")
        (self.there / "proj").mkdir()
        (self.there / "proj" / "a.txt").write_text("theirs")
        self.join(self.server())
        upload = {"node": str(self.here / "proj"), "item": "Upload"}
        self.app.answers["host/confirm"] = False
        self.app.event("local", "menu", **upload)
        self.end("Nothing was copied")
        self.assertEqual(os.listdir(self.there / "proj"), ["a.txt"])
        self.app.answers["host/confirm"] = lambda p: p["ok"] == "Copy the Rest"
        self.app.event("local", "menu", **upload)
        self.end("Uploaded 3 of 3")
        self.assertEqual((self.there / "proj" / "a.txt").read_text(), "theirs")
        self.app.answers["host/confirm"] = lambda p: p["ok"] == "Replace All"
        self.app.event("local", "menu", **upload)
        self.end("Uploaded 4 of 4")
        self.same(self.here / "proj", self.there / "proj")

    def test_replacing_on_a_server_without_posix_rename(self):
        (self.here / "a").write_text("new")
        (self.there / "a").write_text("old")
        server = self.server()
        server.replaces = False
        self.join(server)
        self.app.event("local", "activate", node=str(self.here / "a"))
        self.end("Uploaded a")
        self.assertEqual((self.there / "a").read_text(), "new")
        self.assertEqual(os.listdir(self.there), ["a"])

    def test_stopping_an_upload_keeps_the_old_file(self):
        (self.here / "a").write_bytes(b"n" * 4_000_000)
        (self.there / "a").write_text("old")
        server = self.server()
        server.slow = 0.05
        self.join(server)
        self.app.event("local", "activate", node=str(self.here / "a"))
        self.app.wait(lambda: server.written > 100_000, 20, "some of it")
        # The other side can be looked at while it runs.
        self.assertIn("a", self.names("remote"))
        with self.assertRaisesRegex(RpcError, "One copy at a time"):
            self.app.event("local", "activate", node=str(self.here / "a"))
        self.app.event("stop", "click")
        self.end("then stopped")
        self.assertEqual((self.there / "a").read_text(), "old")
        self.assertEqual(os.listdir(self.there), ["a"])

    def test_stopping_a_download_leaves_nothing_to_wait_for(self):
        with open(self.there / "big", "wb") as f:
            f.truncate(200_000_000)
        (self.there / "small").write_text("s")
        server = self.server()
        server.slow = 0.01  # all of it: a minute
        self.join(server)
        self.names("remote")
        self.app.event("remote", "activate", node="/big")
        self.app.wait(lambda: "% " in self.said(), 20, "progress")
        self.app.event("stop", "click")
        self.end("then stopped")
        self.assertEqual(os.listdir(self.here), [])
        began = time.monotonic()
        self.app.event("remote", "activate", node="/small")
        self.end("Downloaded small")
        self.assertLess(time.monotonic() - began, 5)

    def test_a_full_disk(self):
        self.tree(self.here / "proj")
        (self.here / "proj" / "big").write_bytes(b"b" * 500_000)
        server = self.server()
        server.full = 200_000
        self.join(server)
        self.app.event("local", "menu", node=str(self.here / "proj"), item="Upload")
        self.end("failed")
        self.assertTrue(self.app.tab["error"])
        self.assertIn("big: ", self.said())
        self.assertFalse([p for p in self.there.rglob("*") if p.name.startswith("big")])

    def test_the_connection_lost_in_a_copy(self):
        self.tree(self.here / "proj")
        (self.here / "proj" / "a.txt").write_bytes(b"b" * 4_000_000)
        server = self.server()
        server.slow = 0.05
        self.join(server)
        self.app.event("local", "menu", node=str(self.here / "proj"), item="Upload")
        self.app.wait(lambda: server.written > 100_000, 20, "some of it")
        server.transports[-1].close()
        self.down()
        self.assertIn("The connection was lost", self.said())

    def test_names_that_lead_elsewhere(self):
        server = self.server()
        (self.there / "d").mkdir()
        server.names = ["../../escaped", "/tmp/escaped"]
        self.join(server)
        self.names("remote")
        self.app.event("remote", "menu", node="/d", item="Download")
        self.end("2 left out")
        self.assertEqual([p.name for p in self.here.rglob("*")], ["d"])

    @unittest.skipIf(os.name == "nt", "links need a privilege there")
    def test_links(self):
        for top in (self.here, self.there):
            self.tree(top / "proj")
            (top / "proj" / "up").symlink_to("..")
            (top / "proj" / "b").symlink_to("sub/b.txt")
            (top / "proj" / "gone").symlink_to("nowhere")
        self.join(self.server())
        self.assertIn("proj", self.names("remote"))
        self.assertIn("up (link)", self.names("remote", "/proj"))
        os.rename(self.there / "proj", self.there / "proj2")
        self.app.event("local", "menu", node=str(self.here / "proj"), item="Upload")
        self.end("Uploaded 5 of 5 files", "2 left out")
        self.assertFalse((self.there / "proj" / "b").is_symlink())
        self.app.event("remote", "menu", node="/proj2", item="Download")
        self.end("Downloaded 5 of 5 files", "2 left out")
        # One that is replaced stays a link.
        (self.here / "current").write_text("v2")
        (self.there / "v1").write_text("v1")
        (self.there / "current").symlink_to("v1")
        self.app.event("local", "activate", node=str(self.here / "current"))
        self.end("Uploaded current")
        self.assertTrue((self.there / "current").is_symlink())
        self.assertEqual((self.there / "v1").read_text(), "v2")

    def test_closing_the_tab_in_a_copy(self):
        (self.here / "a").write_bytes(b"n" * 30_000_000)
        server = self.server()
        server.slow = 0.005  # it is given a second and a half to tidy up
        self.join(server)
        self.app.event("local", "activate", node=str(self.here / "a"))
        self.app.wait(lambda: server.written > 100_000, 20, "some of it")
        self.assertEqual(self.app.close(), 0)
        time.sleep(0.5)
        self.assertEqual(os.listdir(self.there), [])


for _name in [n for n in dir(ssh.Ssh) if n.startswith("test_")]:
    if _name not in vars(Sftp):
        setattr(Sftp, _name, None)
del _name


if __name__ == "__main__":
    unittest.main()
