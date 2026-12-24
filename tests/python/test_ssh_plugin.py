"""The SSH plugin through FakeApp, against servers made to behave like the gear
it is for. Needs what plugins/ssh/plugin.json requires; skipped without it.
"""
import contextlib
import dataclasses
import importlib.util
import io
import json
import os
import pathlib
import socket
import sys
import tempfile
import threading
import time
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
PLUGIN = ROOT / "plugins" / "ssh"
sys.path[:0] = [str(ROOT / "resources" / "python"), str(ROOT / "tests" / "python")]

from pybenchide_plugin import RpcError  # noqa: E402
from test_pybenchide_plugin import PluginCase  # noqa: E402

READY = all(importlib.util.find_spec(m) for m in ("paramiko", "yaml"))
if not READY and os.environ.get("PYBENCHIDE_NEED_PARAMIKO"):
    raise ImportError("paramiko and PyYAML have to be installed here")
if READY:
    import logging
    import warnings
    warnings.filterwarnings("ignore")
    import paramiko
    logging.getLogger("paramiko").setLevel(logging.CRITICAL)
    sys.path.insert(0, str(PLUGIN))
    import algorithms
    import hostkeys
    import sessions

    HOST_KEY = paramiko.RSAKey.generate(2048)
    USER_KEY = paramiko.RSAKey.generate(2048)
    SHA2 = list(algorithms.RSA_SHA2)

    class Quiet(paramiko.Transport):
        """Doesn't say which signatures it takes: any server before RFC 8308."""
        _remote_ext_info = property(lambda self: None, lambda self, v: None)

    class Strict(Quiet):
        """One service request and no more, by RFC 4253: OpenSSH let any number
        pass, and paramiko sends one before each login. `limit` is how many
        failures end the connection, and `hates` what does at once."""
        limit = 99
        hates = ()
        late = 0  # seconds between the last refusal and hanging up

        class Auth(paramiko.auth_handler.AuthHandler):
            asked = failed = 0

            def _parse_service_request(self, m):
                self.asked += 1
                if self.asked > 1:
                    return self._bye("Protocol error: service request")
                super()._parse_service_request(m)

            def _bye(self, text):
                m = paramiko.Message()
                m.add_byte(paramiko.common.cMSG_DISCONNECT)
                m.add_int(2)
                m.add_string(text)
                m.add_string("")
                self.transport._send_message(m)
                self.transport.close()

            def _send_auth_result(self, username, method, result):
                if method in self.transport.hates:
                    return self.transport.close()
                super()._send_auth_result(username, method, result)
                self.failed += result == paramiko.AUTH_FAILED
                if self.failed >= self.transport.limit:
                    time.sleep(self.transport.late)
                    self.transport.close()

        def _parse_newkeys(self, m):
            super()._parse_newkeys(m)
            if type(self.auth_handler) is not self.Auth:
                self.auth_handler = self.Auth(self)


class Device(paramiko.ServerInterface if READY else object):
    """A listening device. One interface object for each connection."""

    def __init__(self, password="ok", keys=(), prompts=None, both=False, limits=None, quiet=False,
                 refuse_sha2=False, refuse_sha1=False, host_key=None, banner=None, forward=False,
                 output=b"", transport=None, open=False):
        self.password, self.keys, self.prompts, self.both = password, keys, prompts, both
        self.limits, self.quiet, self.output = limits, quiet, output
        self.disabled = (SHA2 if refuse_sha2 else []) + (["ssh-rsa"] if refuse_sha1 else [])
        self.host_key = host_key or HOST_KEY
        self.banner, self.forward = banner, forward
        self.transport, self.open = transport, open
        self.tried = []        # each password or answer it was given
        self.connections = 0
        self.received = b""
        self.sizes = []
        self.transports = []
        self._sock = socket.create_server(("127.0.0.1", 0))
        self.port = self._sock.getsockname()[1]
        self.where = f"scott@127.0.0.1:{self.port}"
        threading.Thread(target=self._accept, daemon=True).start()

    def close(self):
        self._sock.close()
        for t in self.transports:
            t.close()

    def _accept(self):
        while True:
            try:
                sock, _ = self._sock.accept()
            except OSError:
                return
            self.connections += 1
            t = (self.transport or (Quiet if self.quiet else paramiko.Transport))(
                sock, disabled_algorithms={"pubkeys": self.disabled})
            t.add_server_key(self.host_key)
            if self.limits:
                o = t.get_security_options()
                o.kex, o.ciphers, o.digests, o.key_types = [
                    (x,) if isinstance(x, str) else x for x in self.limits]
            self.transports.append(t)
            # With an event it doesn't wait for the negotiation: the next
            # connection may come while this one is stuck.
            t.start_server(threading.Event(), server=self)

    # --- what paramiko asks ---

    def get_banner(self):
        return (self.banner, "en-US") if self.banner else (None, None)

    def get_allowed_auths(self, user):
        if self.both:
            return "password"
        return ",".join((["publickey"] if self.keys else []) +
                        (["keyboard-interactive"] if self.prompts is not None else []) +
                        (["password"] if self.password else []))

    def check_auth_none(self, user):
        return paramiko.AUTH_SUCCESSFUL if self.open else paramiko.AUTH_FAILED

    def check_auth_password(self, user, password):
        self.tried.append(password)
        return paramiko.AUTH_SUCCESSFUL if password == self.password else paramiko.AUTH_FAILED

    def check_auth_publickey(self, user, key):
        return paramiko.AUTH_SUCCESSFUL if key in self.keys else paramiko.AUTH_FAILED

    def check_auth_interactive(self, user, submethods):
        if not self.prompts:
            return paramiko.AUTH_FAILED  # hasn't it, or has it and never asks
        return paramiko.InteractiveQuery("Token login", "", *[(p, e) for p, e, _ in self.prompts])

    def check_auth_interactive_response(self, responses):
        self.tried.append(tuple(responses))
        right = tuple(a for _, _, a in self.prompts)
        return paramiko.AUTH_SUCCESSFUL if tuple(responses) == right else paramiko.AUTH_FAILED

    def check_channel_request(self, kind, chanid):
        return paramiko.OPEN_SUCCEEDED

    def check_channel_direct_tcpip_request(self, chanid, origin, destination):
        if not self.forward:
            return paramiko.OPEN_FAILED_ADMINISTRATIVELY_PROHIBITED
        self.forwarded = destination
        threading.Thread(target=self._relay, args=(chanid, destination), daemon=True).start()
        return paramiko.OPEN_SUCCEEDED

    def _relay(self, chanid, destination):
        chan = self.transports[-1].accept(10)
        sock = socket.create_connection(destination)

        def copy(a, b):
            try:
                while data := a.recv(32768):
                    b.sendall(data)
            except OSError:
                pass
            for x in (a, b):
                try:
                    x.close()
                except (OSError, EOFError):
                    pass
        threading.Thread(target=copy, args=(sock, chan), daemon=True).start()
        copy(chan, sock)

    def check_channel_pty_request(self, channel, term, width, height, pw, ph, modes):
        self.sizes.append((width, height))
        return True

    def check_channel_window_change_request(self, channel, width, height, pw, ph):
        self.sizes.append((width, height))
        return True

    def check_channel_shell_request(self, channel):
        threading.Thread(target=self._shell, args=(channel,), daemon=True).start()
        return True

    def _shell(self, channel):
        try:
            channel.sendall(b"denver1# " + self.output)
            while data := channel.recv(1000):
                self.received += data
                if data == b"\x04":
                    channel.send_exit_status(0)
                    channel.close()
                    return
                channel.sendall(data)
        except OSError:
            pass


@unittest.skipUnless(READY, "paramiko and PyYAML are not installed")
class Ssh(PluginCase):
    def setUp(self):
        super().setUp()
        self.known = self.tmp / "users_known_hosts"
        os.environ["PYBENCHIDE_SSH_KNOWN_HOSTS"] = str(self.known)
        os.environ["HOME"], self._home = str(self.tmp), os.environ.get("HOME")
        os.environ["USERPROFILE"], self._profile = str(self.tmp), os.environ.get("USERPROFILE")

        def back():
            for k, v in (("HOME", self._home), ("USERPROFILE", self._profile)):
                if v is None:
                    os.environ.pop(k, None)
                else:
                    os.environ[k] = v
            os.environ.pop("PYBENCHIDE_SSH_KNOWN_HOSTS", None)
        self.addCleanup(back)
        self._app = None

    @property
    def app(self):
        if self._app is None:
            self._app = self.open(PLUGIN / "main.py")
        return self._app

    def device(self, **kw):
        d = Device(**kw)
        self.addCleanup(d.close)
        return d

    def key_file(self, name="id_rsa", passphrase=None, key=None):
        path = self.tmp / name
        (key or USER_KEY).write_private_key_file(str(path), password=passphrase)
        return str(path)

    def connect(self, device, key="", jump="", host=None, login="Key, then password",
                legacy=False):
        self.app.event("connect", "submit", values={"host": host or device.where, "key": key,
                                                    "jump": jump, "login": login, "legacy": legacy})

    def enter(self, prompt, text, count=1):
        self.app.wait(lambda: self.said().count(prompt) >= count, 20, f"{prompt!r} x{count}")
        self.app.type("term", text + "\r")

    def said(self):
        return self.app.output.get("term", b"").decode("utf-8", "replace")

    def up(self):
        self.app.wait_output("term", "denver1# ", 20)
        self.app.wait(lambda: self.app.tab.get("busy"), 10, "busy")

    def down(self, count=1):
        self.app.wait(lambda: self.said().count("Enter connects again") >= count, 20, "the end")

    # --- old gear ---

    def test_nothing_offered_is_missing_from_this_paramiko(self):
        self.assertEqual(algorithms.missing(), [])

    def test_this_is_the_paramiko_it_pins(self):
        # Or the tests below would say nothing of what the plugin runs with.
        pins = json.loads((PLUGIN / "plugin.json").read_text())["requires"]
        self.assertIn(f"paramiko=={paramiko.__version__}", pins)

    def test_servers_that_speak_only_the_old_algorithms(self):
        moduli = self.tmp / "moduli"  # RFC 3526's group 14, for group exchange
        from paramiko.kex_group14 import KexGroup14
        moduli.write_text(f"20260101000000 2 6 100 2047 2 {KexGroup14.P:X}\n")
        self.assertTrue(paramiko.Transport.load_server_moduli(str(moduli)))
        for limits in [("diffie-hellman-group1-sha1", "3des-cbc", "hmac-sha1", "ssh-rsa"),
                       ("diffie-hellman-group1-sha1", "aes128-cbc", "hmac-md5", "ssh-rsa"),
                       ("diffie-hellman-group14-sha1", "aes256-cbc", "hmac-sha1-96", "ssh-rsa"),
                       ("diffie-hellman-group-exchange-sha1", "aes192-cbc", "hmac-sha1", "ssh-rsa")]:
            with self.subTest(limits):
                device = self.device(limits=limits, quiet=True)
                # Not unless it is allowed, and then it says what to do.
                ends = self.said().count("Enter connects")
                self.app.answers["host/confirm"] = lambda p: p["ok"] != "Allow"
                self.connect(device)
                self.down(ends + 1)
                self.assertIn("Check Allow legacy ciphers", self.said()[-400:])
                self.assertIn(limits[0], self.said()[-700:])
                self.assertIn("in common", self.app.tab["status"])
                self.assertEqual(device.connections, 1)
                # Allowed when asked, and then not asked again.
                self.app.answers["host/confirm"] = True
                before = self.said()
                self.connect(device)
                self.enter("password: ", "ok", before.count("password: ") + 1)
                self.app.wait(lambda: self.said().count("denver1# ") > before.count("denver1# "), 20,
                              "the shell")
                self.app.event("disconnect", "click")
                self.down(ends + 2)
                self.app.answers["host/confirm"] = lambda p: p["ok"] != "Allow"
                self.app.type("term", "\r")
                self.enter("password: ", "ok", before.count("password: ") + 2)
                self.app.wait(lambda: self.said().count("denver1# ") > before.count("denver1# ") + 1,
                              20, "the shell")
                self.app.event("disconnect", "click")
                self.down(ends + 3)
                before = self.said()
                self.connect(device, legacy=True)
                self.enter("password: ", "ok", before.count("password: ") + 1)
                self.app.wait(lambda: self.said().count("denver1# ") > before.count("denver1# "), 20,
                              "the shell")
                self.app.wait(lambda: "Old algorithms" in self.app.tab["status"], 5, "the warning")
                self.assertIn(limits[0], self.app.tab["status"])
                self.assertIn(limits[1], self.app.tab["status"])
                ends = self.said().count("Enter connects")
                self.app.event("disconnect", "click")
                self.down(ends + 1)

    def test_allowing_legacy_ciphers_still_prefers_new_ones(self):
        self.connect(self.device(), legacy=True)
        self.enter("password: ", "ok")
        self.up()
        self.app.wait(lambda: self.app.tab["status"] == "Connected", 5, "no warning")

    def test_a_device_that_can_not_do_the_rsa_sha2_it_offers(self):
        class Liar(paramiko.RSAKey):
            def sign_ssh_data(self, data, algorithm=None):
                wrong = b"" if algorithm == "ssh-rsa" else b"?"
                return super().sign_ssh_data(data + wrong, algorithm)
        path = self.key_file("host_rsa", key=HOST_KEY)
        device = self.device(host_key=Liar.from_private_key_file(path))
        self.connect(device)
        self.down()
        self.assertIn("Allow legacy ciphers", self.said())
        self.connect(device, legacy=True)
        self.enter("password: ", "ok")
        self.up()
        self.assertEqual(device.connections, 3)  # the last two are one click
        self.assertIn("ssh-rsa", self.app.tab["status"])

    def test_a_device_that_never_finishes_the_new_key_exchange(self):
        class Slow(paramiko.kex_group14.KexGroup14SHA256):
            def parse_next(self, *a):
                time.sleep(6)
                return super().parse_next(*a)

        class Stuck(paramiko.Transport):
            _kex_info = {**paramiko.Transport._kex_info, "diffie-hellman-group14-sha256": Slow}
        import connection
        was, connection.NEGOTIATE_TIMEOUT = connection.NEGOTIATE_TIMEOUT, 2
        self.addCleanup(setattr, connection, "NEGOTIATE_TIMEOUT", was)
        said = []

        class Ui:
            say = staticmethod(said.append)
            ask = staticmethod(lambda prompt, echo: "ok")
            confirm = staticmethod(lambda text, ok: True)
        device = self.device(limits=(("diffie-hellman-group14-sha256", "diffie-hellman-group14-sha1"),
                                     "aes128-ctr", "hmac-sha1", "ssh-rsa"), transport=Stuck)
        with contextlib.redirect_stdout(io.StringIO()) as log:
            made = connection.Connection(
                sessions.Target(sessions.parse_hop(device.where), legacy=True), [],
                hostkeys.KnownHosts(self.tmp / "known", str(self.known)), Ui)
            self.addCleanup(made.close)
            made.open((80, 24))
        self.assertIn("no agreement on keys and ciphers in 2 s", "".join(said))
        self.assertIn("diffie-hellman-group14-sha1", made.weak)
        self.assertIn("MAC: hmac-sha1", log.getvalue())

    def test_legacy_by_default_and_from_a_session(self):
        device = self.device(limits=("diffie-hellman-group14-sha1", "aes128-cbc", "hmac-sha1", "ssh-rsa"),
                             password=None, quiet=True, prompts=None, open=True)
        file = self.tmp / "s.yaml"
        at = f"host: 127.0.0.1, port: {device.port}, username: scott"
        file.write_text(f"- folder: lab\n  sessions:\n    - {{display_name: r1, {at}}}\n"
                        f"    - {{display_name: r2, {at}, legacy: true}}\n"
                        f"    - {{display_name: r3, {at}, legacy: false}}\n")
        self.app.answers["host/pickFile"] = str(file)
        self.app.event("file", "click")
        self.app.answers["host/confirm"] = lambda p: p["ok"] != "Allow"
        n = 0
        for how, up in [({"name": "activate", "node": 0}, False),
                        ({"name": "menu", "node": 0, "item": "Connect with Legacy Ciphers"}, True),
                        ({"name": "activate", "node": 1}, True),
                        (None, None),
                        ({"name": "activate", "node": 0}, True),
                        ({"name": "activate", "node": 2}, False)]:
            if how is None:
                self.app.event("settings", "submit", values={"user": "scott", "key": "", "jump": "",
                                                             "login": "Password", "legacy": True})
                continue
            shells = self.said().count("denver1# ")
            self.app.event("sessions", **how)
            if up:
                self.app.wait(lambda: self.said().count("denver1# ") > shells, 20, "the shell")
                self.app.event("disconnect", "click")
            n += 1
            self.down(n)
            self.assertEqual(self.said().count("denver1# ") > shells, up)

    def test_an_rsa_key_on_a_device_that_only_checks_sha1(self):
        device = self.device(keys=[USER_KEY], password=None, quiet=True, refuse_sha2=True)
        self.connect(device, key=self.key_file())
        self.up()
        self.assertEqual(device.connections, 1)

    def test_an_rsa_key_on_a_server_that_refuses_sha1(self):
        # It says so: one connection, and no guessing.
        says = self.device(keys=[USER_KEY], password=None, refuse_sha1=True)
        self.connect(says, key=self.key_file())
        self.up()
        self.assertEqual(says.connections, 1)
        self.app.event("disconnect", "click")
        self.down()
        # It doesn't: SHA-1, and then SHA-2 on a second connection.
        silent = self.device(keys=[USER_KEY], password=None, refuse_sha1=True, quiet=True)
        self.connect(silent, key=self.key_file())
        self.app.wait(lambda: self.said().count("denver1# ") == 2, 20, "the shell")
        self.assertEqual(silent.connections, 2)

    # --- logging in ---

    def test_a_device_that_takes_one_service_request(self):
        for how in ({}, {"password": None, "prompts": [("Password: ", False, "ok")]}):
            with self.subTest(how):
                before = self.said().count("denver1# ")
                device = self.device(transport=Strict, **how)
                self.connect(device, login="Password")
                self.enter("assword: ", "ok", self.said().count("assword: ") + 1)
                self.app.wait(lambda: self.said().count("denver1# ") > before, 10, "the shell")
                self.assertEqual(device.connections, 1)
                self.app.event("disconnect", "click")
                self.down(before + 1)

    def test_keys_that_use_up_the_logins_leave_the_password(self):
        (self.tmp / ".ssh").mkdir()
        self.key_file(".ssh/id_ecdsa", key=paramiko.ECDSAKey.generate())
        self.key_file(".ssh/id_rsa")
        n = 0
        # The question how to log in counts, so: after one key, and after both.
        for limit in (2, 3):
            for late in (0, 0.1):
                with self.subTest(limit=limit, late=late):
                    n += 1
                    kind = type("Ios", (Strict,), {"limit": limit, "late": late})
                    device = self.device(keys=[HOST_KEY], transport=kind)
                    self.connect(device)
                    self.enter("password: ", "ok", n)
                    self.app.wait(lambda: self.said().count("denver1# ") == n, 20, "the shell")
                    # With 3, trying the RSA key both ways was a new connection anyway.
                    self.assertEqual(self.said().count("hung up after the key"), min(n, 2))
                    self.assertEqual((device.tried, device.connections), (["ok"], 2))
                    self.app.event("disconnect", "click")
                    self.down(n)

    def test_a_device_that_hangs_up_at_a_method(self):
        for hates in ("none", "keyboard-interactive"):
            with self.subTest(hates):
                before = self.said().count("denver1# ")
                kind = type("Hater", (Strict,), {"hates": (hates,)})
                device = self.device(prompts=[] if hates != "none" else None, transport=kind)
                self.connect(device, login="Password")
                self.enter("password: ", "ok", before + 1)
                self.app.wait(lambda: self.said().count("denver1# ") > before, 10, "the shell")
                self.assertEqual((device.tried, device.connections), (["ok"], 2))
                self.app.event("disconnect", "click")
                self.down(before + 1)

    def test_hanging_up_on_a_password_is_not_called_a_wrong_one(self):
        kind = type("Hater", (Strict,), {"hates": ("password",)})
        device = self.device(transport=kind)
        self.connect(device, login="Password")
        self.enter("password: ", "ok")
        self.down()
        self.assertIn("hung up during the password login for scott", self.said())
        self.assertEqual((device.tried, device.connections), (["ok"], 1))  # never sent twice

    def test_a_wrong_password_that_ends_the_connection_is_called_wrong(self):
        for n, late in enumerate((0, 0.1), 1):
            with self.subTest(late=late):
                device = self.device(transport=type("Once", (Strict,), {"limit": 2, "late": late}))
                self.connect(device, login="Password")
                self.enter("password: ", "typo", n)
                self.down(n)
                self.assertEqual(
                    self.said().count("did not accept the password login for scott"), n)
                self.assertEqual((device.tried, device.connections), (["typo"], 1))

    def test_a_password_is_sent_once_for_each_time_it_is_typed(self):
        device = self.device()
        self.connect(device)
        self.enter("password: ", "typo")
        self.enter("password: ", "ok", 2)
        self.up()
        self.assertEqual((device.tried, device.connections), (["typo", "ok"], 1))
        self.assertNotIn("typo", self.said())

    def test_three_wrong_passwords_end_it(self):
        device = self.device(quiet=True)
        self.connect(device)
        for i in range(3):
            self.enter("password: ", f"no{i}", i + 1)
        self.down()
        self.assertEqual((device.tried, device.connections), (["no0", "no1", "no2"], 1))
        self.assertIn("did not accept the password login for scott", self.said())
        self.assertTrue(self.app.tab["error"])

    def test_a_key_that_is_refused_falls_back_to_the_password(self):
        device = self.device(keys=[HOST_KEY])
        self.connect(device, key=self.key_file())
        self.enter("password: ", "ok")
        self.up()
        self.assertEqual(device.tried, ["ok"])

    def test_a_key_with_a_passphrase(self):
        device = self.device(keys=[USER_KEY], password=None)
        self.connect(device, key=self.key_file(passphrase="open sesame"))
        self.enter("Passphrase for", "wrong")
        self.enter("Passphrase for", "open sesame", 2)
        self.up()
        self.assertNotIn("sesame", self.said())

    def test_a_locked_default_key_does_not_stand_in_the_way(self):
        (self.tmp / ".ssh").mkdir()
        self.key_file(".ssh/id_rsa", passphrase="open sesame")
        device = self.device(keys=[USER_KEY])
        self.connect(device)
        self.enter("Passphrase for", "")  # Enter: without it
        self.enter("password: ", "ok")
        self.up()
        self.app.event("disconnect", "click")
        self.down()
        # Password only: it isn't even asked about.
        self.connect(device, login="Password")
        self.enter("password: ", "ok", 2)
        self.app.wait(lambda: self.said().count("denver1# ") == 2, 20, "the shell")
        self.assertEqual(self.said().count("Passphrase"), 1)
        self.assertEqual(device.tried, ["ok", "ok"])

    def test_a_key_without_a_passphrase_goes_first(self):
        (self.tmp / ".ssh").mkdir()
        self.key_file(".ssh/id_ecdsa", passphrase="open sesame", key=paramiko.ECDSAKey.generate())
        self.key_file(".ssh/id_rsa")
        self.connect(self.device(keys=[USER_KEY], password=None))
        self.up()
        self.assertNotIn("Passphrase", self.said())

    def test_password_as_the_default_and_from_a_session(self):
        (self.tmp / ".ssh").mkdir()
        self.key_file(".ssh/id_rsa")
        device = self.device(keys=[USER_KEY])  # would take the key
        file = self.tmp / "s.yaml"
        file.write_text(f"- folder: lab\n  sessions:\n"
                        f"  - {{display_name: r1, host: 127.0.0.1, port: {device.port}, username: scott}}\n"
                        f"  - {{display_name: r2, host: 127.0.0.1, port: {device.port}, username: scott, auth: password}}\n"
                        f"  - {{display_name: r3, host: 127.0.0.1, port: {device.port}, username: scott, auth: key}}\n")
        self.app.answers["host/pickFile"] = str(file)
        self.app.event("file", "click")

        def go(how, password, shells, asks):
            how()
            if password:
                self.enter("password: ", "ok", asks)
            self.app.wait(lambda: self.said().count("denver1# ") == shells, 20, "the shell")
            self.assertEqual(self.said().count("password: "), asks)
            self.app.event("disconnect", "click")
            self.down(shells)
        go(lambda: self.app.event("sessions", "activate", node=0), False, 1, 0)
        go(lambda: self.app.event("sessions", "menu", node=0, item="Connect with Password"), True, 2, 1)
        go(lambda: self.app.event("sessions", "activate", node=1), True, 3, 2)
        self.app.event("settings", "submit", values={"user": "scott", "key": "", "jump": "",
                                                     "login": "Password"})
        go(lambda: self.app.event("sessions", "activate", node=0), True, 4, 3)
        go(lambda: self.app.event("sessions", "activate", node=2), False, 5, 3)
        self.assertEqual(self.app.parts["where"]["text"], "Not connected")

    def test_the_default_keys_are_tried(self):
        (self.tmp / ".ssh").mkdir()
        self.key_file(".ssh/id_rsa")
        device = self.device(keys=[USER_KEY], password=None)
        self.connect(device)
        self.up()

    def test_a_device_that_offers_to_ask_and_never_does(self):
        device = self.device(prompts=[])
        self.connect(device)
        self.enter("password: ", "ok")
        self.up()
        self.assertEqual((device.tried, device.connections), (["ok"], 1))
        self.assertNotIn("Not accepted", self.said())

    def test_a_password_and_a_code(self):
        device = self.device(password=None, prompts=[("Password: ", False, "ok"),
                                                     ("Code: ", True, "123456")])
        self.connect(device)
        self.enter("Password: ", "ok")
        self.enter("Code: ", "123457\x7f6")
        self.up()
        self.assertEqual(device.tried, [("ok", "123456")])
        self.assertIn("Token login", self.said())

    def test_ctrl_c_at_a_prompt(self):
        device = self.device()
        self.connect(device)
        self.app.wait_output("term", "password: ")
        self.app.type("term", "secr\x03")
        self.down()
        self.assertEqual(device.tried, [])
        self.assertFalse(self.app.tab["error"])

    # --- host keys ---

    def test_a_new_host_is_asked_about_once(self):
        device = self.device()
        for i in range(2):
            self.connect(device)
            self.enter("password: ", "ok", i + 1)
            self.app.wait(lambda: self.said().count("denver1# ") == i + 1, 20, "the shell")
            self.app.event("disconnect", "click")
            self.down(i + 1)
        asked = [p["text"] for m, p in self.app.asked if m == "host/confirm"]
        self.assertEqual(len(asked), 1)
        self.assertIn(hostkeys.fingerprint(HOST_KEY), asked[0])
        self.assertFalse(self.known.exists())  # the user's own is not written

    def test_a_host_that_is_not_trusted_gets_nothing(self):
        self.app.answers["host/confirm"] = False
        device = self.device()
        self.connect(device)
        self.down()
        self.assertEqual(device.tried, [])
        self.assertNotIn("password:", self.said())

    def test_making_and_managing_sessions(self):
        def names(folder=None):
            return [n["text"] for n in self.app.children("sessions", folder)]

        def visible():
            return [n for n in ("connect", "settings", "session", "folder", "cancel")
                    if self.app.parts[n].get("visible")]

        def item(folder, i, what):
            return self.app.event("sessions", "menu", item=what,
                                  node=self.app.children("sessions", folder)[i]["key"])
        # Typed in and connected to, then kept.
        device = self.device()
        self.connect(device, login="Password")
        self.enter("password: ", "ok")
        self.up()
        self.app.event("add", "click")
        self.assertEqual(visible(), ["session", "cancel"])
        form = dict(self.app.parts["session"]["values"])
        self.assertEqual((form["host"], form["login"]), (device.where, "Password"))
        self.app.event("session", "submit", values={**form, "name": "denver1", "folder": "Denver"})
        path = self.tmp / "data" / "sessions.yaml"
        self.assertTrue(path.is_file())
        self.assertEqual((names(), names("Denver")), (["Denver"], ["denver1 (127.0.0.1)"]))
        self.assertEqual(visible(), [])
        self.assertNotIn("ok", path.read_text())
        # A duplicate, moved to a new folder.
        item("Denver", 0, "Duplicate\u2026")
        form = dict(self.app.parts["session"]["values"])
        self.assertEqual(form["name"], "denver1 copy")
        self.app.event("session", "submit", values={**form, "name": "tampa1", "folder": "Tampa"})
        item("Tampa", 0, "Edit\u2026")
        form = dict(self.app.parts["session"]["values"])
        for wrong in ({"host": "a b"}, {"jump": "x:99999"}, {"key": "/no/such/key"}):
            with self.assertRaises(RpcError):
                self.app.event("session", "submit", values={**form, **wrong})
        self.assertEqual(visible(), ["session", "cancel"])  # with what was typed
        self.app.event("session", "submit", values={**form, "legacy": "Allow"})
        self.assertIn("legacy: true", path.read_text())
        self.app.event("sessions", "menu", node="Tampa", item="Rename Folder\u2026")
        self.app.event("folder", "submit", values={"name": "Florida"})
        self.assertEqual(names(), ["Denver", "Florida"])
        # Written elsewhere: seen by itself.
        path.write_text(path.read_text().replace("tampa1", "tampa9"))
        self.app.wait(lambda: "read again" in self.app.tab["status"], 10, "the new file")
        self.assertEqual(names("Florida"), ["tampa9 (127.0.0.1)"])
        # Comments are not lost without asking.
        self.app.tab["status"] = ""
        path.write_text("# mine\n" + path.read_text())
        self.app.wait(lambda: "read again" in self.app.tab["status"], 10, "the new file")
        self.app.answers["host/confirm"] = lambda p: p["ok"] == "Delete"
        item("Florida", 0, "Delete\u2026")
        self.assertTrue(path.read_text().startswith("# mine"))
        self.app.answers["host/confirm"] = True
        item("Florida", 0, "Delete\u2026")
        self.assertEqual(names("Florida"), [])
        self.assertTrue((self.tmp / "data" / "sessions.yaml.bak").read_text().startswith("# mine"))
        self.app.event("sessions", "menu", node="Florida", item="Delete Folder\u2026")
        self.assertEqual(names(), ["Denver"])
        # Another file, and not over one that is there.
        self.app.answers["host/pickFile"] = str(self.tmp / "other")
        self.app.event("newfile", "click")
        self.assertEqual(names(), [])
        self.assertTrue((self.tmp / "other.yaml").is_file())
        with self.assertRaises(RpcError):
            self.app.event("newfile", "click")
        self.app.answers["host/openFile"] = None
        self.app.event("text", "click")
        self.assertEqual(self.app.asked[-1][1]["path"], str(self.tmp / "other.yaml"))

    def test_a_changed_key_is_refused_and_can_be_forgotten(self):
        device = self.device(host_key=USER_KEY)
        name = hostkeys.name_for("127.0.0.1", device.port)
        (self.tmp / "data" / "known_hosts").write_text(
            f"not a line\nx ssh-rsa !!!\n{name} ssh-rsa {HOST_KEY.get_base64()}\n")
        file = self.tmp / "s.yaml"
        file.write_text(f"- folder_name: lab\n  sessions:\n  - display_name: r1\n"
                        f"    host: 127.0.0.1\n    port: '{device.port}'\n    username: scott\n")
        self.app.answers["host/pickFile"] = str(file)
        self.app.event("file", "click")
        self.app.event("sessions", "activate", node=0)
        self.down()
        self.assertIn("HAS CHANGED", self.said())
        self.assertIn(hostkeys.fingerprint(USER_KEY), self.said())
        self.assertEqual((device.tried, self.app.asked[1:]), ([], []))
        self.app.event("sessions", "menu", node=0, item="Forget Host Key")
        self.app.event("sessions", "activate", node=0)
        self.enter("password: ", "ok")
        self.up()

    def test_the_users_known_hosts_counts(self):
        device = self.device()
        entry = paramiko.HostKeys.hash_host(hostkeys.name_for("127.0.0.1", device.port))
        self.known.write_text(f"{entry} ssh-rsa {HOST_KEY.get_base64()}\n")
        self.connect(device)
        self.enter("password: ", "ok")
        self.up()
        self.assertEqual(self.app.asked, [])

    # --- once connected ---

    def test_typing_resizing_and_the_end(self):
        device = self.device()
        self.connect(device)
        self.enter("password: ", "ok")
        self.up()
        self.app.type("term", "show version\t\x03")
        self.app.wait(lambda: device.received == b"show version\t\x03", 10, "the keys")
        self.app.resize("term", 132, 50)
        self.app.wait(lambda: device.sizes == [(80, 24), (132, 50)], 10, "the size")
        self.app.type("term", "\x04")
        self.down()
        self.assertFalse(self.app.tab["busy"])
        self.app.type("term", "\r")  # Enter connects again
        self.enter("password: ", "ok", 2)
        self.app.wait(lambda: self.said().count("denver1# ") == 2, 20, "the shell")

    def test_the_alternate_screen_is_left_only_if_it_was_entered(self):
        for output, left in ((b"plain", False), (b"\x1b[?1049hvi", True),
                             (b"\x1b[?1049hvi\x1b[?1049l", False)):
            device = self.device(output=output)
            before, shells = self.said(), self.said().count("denver1# ")
            self.connect(device)
            self.enter("password: ", "ok", before.count("password: ") + 1)
            self.app.wait(lambda: self.said().count("denver1# ") > shells, 20, "the shell")
            self.app.type("term", "\x04")
            self.down(before.count("Enter connects") + 1)
            tail = self.said()[len(before):].split("denver1# " + output.decode())[1]
            self.assertEqual("\x1b[?1049l" in tail, left)

    def test_a_flood_stops_the_device_not_the_plugin(self):
        device = self.device(output=b"x" * 30_000_000)
        self.connect(device)
        self.app.wait_output("term", "password: ")
        self.app.show_output = False
        self.app.type("term", "ok\r")
        self.app.wait(lambda: len(self.app.output["term"]) > 200_000, 20, "the flood")
        time.sleep(1)
        self.assertLess(len(self.app.output["term"]), 400_000)
        self.app.event("disconnect", "click")  # and it can still be ended

    def test_through_a_jump_host(self):
        inside = self.device(host_key=USER_KEY)
        bastion = self.device(forward=True, password="hop")
        self.connect(inside, jump=bastion.where)
        self.enter("password: ", "hop")
        self.enter("password: ", "ok", 2)
        self.up()
        self.assertEqual(bastion.forwarded, ("127.0.0.1", inside.port))
        self.assertEqual((bastion.tried, inside.tried), (["hop"], ["ok"]))
        self.assertEqual(len(self.app.asked), 2)  # both host keys

    def test_a_default_jump_host_and_none(self):
        bastion = self.device(forward=False, password="hop")
        self.app.event("settings", "submit", values={"user": "ops", "key": "", "jump": bastion.where})
        inside = self.device()
        self.connect(inside, jump="none", host=f"127.0.0.1:{inside.port}")
        self.app.wait_output("term", "ops@127.0.0.1's password: ")
        self.assertEqual(bastion.connections, 0)
        self.app.type("term", "\x03")
        self.down()
        self.connect(inside)
        self.enter("password: ", "hop", 2)
        self.down(2)
        self.assertIn("the jump host could not reach", self.said())

    def test_dead_and_wrong_addresses(self):
        free = socket.create_server(("127.0.0.1", 0))
        port = free.getsockname()[1]
        free.close()
        self.app.event("connect", "submit", values={"host": f"127.0.0.1:{port}", "key": "", "jump": ""})
        self.down()
        self.assertRegex(self.said(), "refused|no answer")
        silent = socket.create_server(("127.0.0.1", 0))  # accepts, and says nothing
        self.addCleanup(silent.close)
        self.app.event("connect", "submit",
                       values={"host": f"127.0.0.1:{silent.getsockname()[1]}", "key": "", "jump": ""})
        time.sleep(0.5)
        begun = time.monotonic()
        self.app.event("disconnect", "click")
        self.down(2)
        self.assertLess(time.monotonic() - begun, 3)
        for bad in ("", "a b", "host:99999", "[::1", "-oProxyCommand=x"):
            with self.assertRaises(RpcError):
                self.app.event("connect", "submit", values={"host": bad, "key": "", "jump": ""})

    def test_connecting_elsewhere_asks_first(self):
        one, two = self.device(), self.device(password="two")
        self.connect(one)
        self.enter("password: ", "ok")
        self.up()
        self.app.answers["host/confirm"] = lambda p: "Disconnect" not in p["text"]
        self.connect(two)
        self.assertEqual(two.connections, 0)
        self.app.answers["host/confirm"] = True
        self.connect(two)
        self.enter("password: ", "two", 2)
        self.app.wait(lambda: self.said().count("denver1# ") == 2, 20, "the shell")
        self.app.wait(lambda: self.app.tab.get("busy"), 5, "busy")

    def test_closing_the_tab_closes_the_connection(self):
        device = self.device()
        self.connect(device)
        self.enter("password: ", "ok")
        self.up()
        self.assertEqual(self.app.close(), 0)
        end = time.monotonic() + 5
        while device.transports[0].is_active() and time.monotonic() < end:
            time.sleep(0.05)
        self.assertFalse(device.transports[0].is_active())
        saved = "".join(p.read_text() for p in (self.tmp / "data").iterdir() if p.is_file())
        self.assertNotIn("ok", saved.replace(HOST_KEY.get_base64(), ""))


@unittest.skipUnless(READY, "paramiko and PyYAML are not installed")
class Files(unittest.TestCase):
    def test_hops(self):
        for text, want in [("r1", ("r1", 22, "")), ("scott@r1:2222", ("r1", 2222, "scott")),
                           ("2001:db8::1", ("2001:db8::1", 22, "")),
                           ("a@b@[2001:db8::1]:830", ("2001:db8::1", 830, "a@b"))]:
            hop = sessions.parse_hop(text)
            self.assertEqual((hop.host, hop.port, hop.user), want)
            self.assertEqual(sessions.parse_hop(str(hop)), hop)

    def test_session_files(self):
        with tempfile.TemporaryDirectory() as d:
            path = pathlib.Path(d) / "s.yaml"
            path.write_text("""
- folder_name: site1
  sessions:
    - {display_name: r1, host: 10.1.1.1, port: '2222', DeviceType: arista_eos, credsid: 1, password: secret}
    - {host: 10.1.1.2, jump_host: bastion, jump_port: 2200, jump_username: scott}
    - {host: 10.1.1.3, jump_host: direct, legacy_ssh: true}
    - {display_name: no host}
- folder: site2
  sessions:
""")
            got = sessions.load(path)
            self.assertEqual([t.title for t in got], ["r1", "10.1.1.2", "10.1.1.3"])
            self.assertEqual(got[0].hop.port, 2222)
            self.assertEqual(got[1].jump, sessions.Hop("bastion", 2200, "scott"))
            self.assertEqual([t.direct for t in got], [False, False, True])
            self.assertEqual([t.legacy for t in got], [None, None, True])
            self.assertNotIn("secret", repr(got))
            for bad in ("a: [", "just text", "- {folder: x, sessions: [{host: a, port: x}]}"):
                path.write_text(bad)
                with self.assertRaises(ValueError):
                    sessions.load(path)

    SHARED = """\
- folder_name: 0 - linux
  sessions:
  - DeviceType: linux
    Model: ''
    SerialNumber: ''
    credsid: '1'
    display_name: denver1
    host: 192.0.2.8
    port: '22'
- folder_name: lab
  sessions:
  - DeviceType: cisco_ios
    credsid: '1'
    password: hunter2
    display_name: lab-core-1
    host: 192.0.2.1
    port: '22'
  - just: a note
"""

    def book(self, text):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        path = pathlib.Path(d.name) / "s.yaml"
        path.write_text(text)
        return sessions.Book(path)

    def test_an_edit_changes_nothing_else_in_the_file(self):
        book = self.book(self.SHARED)
        if os.name != "nt":
            book.path.chmod(0o640)
        r = dataclasses.replace
        core = book.targets[1]
        book.edit(1, core)  # nothing: not a byte
        self.assertEqual(book.path.read_text(), self.SHARED)
        book.edit(1, r(core, hop=sessions.Hop("192.0.2.1", 2222, "scott"), legacy=True,
                       password_only=True, jump=sessions.Hop("bastion", 22, "ops")))
        self.assertEqual(book.path.read_text(), self.SHARED.replace(
            "192.0.2.1\n    port: '22'\n",
            "192.0.2.1\n    port: '2222'\n    username: scott\n    jump_host: bastion\n"
            "    jump_username: ops\n    auth: password\n    legacy: true\n"))
        self.assertIn(1, book.targets)  # still itself
        book.edit(1, core)  # and all of it back
        self.assertEqual(book.path.read_text(), self.SHARED)
        if os.name != "nt":
            self.assertEqual(book.path.stat().st_mode & 0o777, 0o640)
        self.assertEqual([p.name for p in book.path.parent.iterdir()], ["s.yaml"])

    def test_adding_moving_and_deleting(self):
        import yaml
        book = self.book(self.SHARED)
        r = dataclasses.replace
        book.add(r(book.targets[1], name="lab-core-2"), like=1)
        book.add(sessions.Target(sessions.Hop("2001:db8::1"), "v6", "new site"))
        book.edit(0, r(book.targets[0], folder="lab"))
        data = yaml.safe_load(book.path.read_text())
        self.assertEqual([f["folder_name"] for f in data], ["0 - linux", "lab", "new site"])
        self.assertEqual(data[0]["sessions"], [])
        self.assertEqual(data[1]["sessions"][1], {"just": "a note"})
        self.assertEqual(data[1]["sessions"][2]["credsid"], "1")  # the duplicate has it too
        self.assertEqual(data[1]["sessions"][3]["DeviceType"], "linux")
        self.assertEqual(data[2]["sessions"],
                         [{"display_name": "v6", "host": "2001:db8::1", "port": "22"}])
        book.rename_folder("lab", "bench")
        with self.assertRaises(ValueError):
            book.rename_folder("bench", "new site")
        self.assertEqual(book.folders, ["0 - linux", "bench", "new site"])
        for number in [n for n, t in book.targets.items() if t.name == "lab-core-2"]:
            book.remove(number)
        book.remove_folder("0 - linux")
        self.assertEqual([t.name for t in book.targets.values()], ["lab-core-1", "denver1", "v6"])
        with self.assertRaises(ValueError):
            book.remove(999)

    def test_a_file_that_changed_meanwhile_is_not_written_over(self):
        book = self.book(self.SHARED)
        theirs = self.SHARED.replace("denver1", "denver9")
        book.path.write_text(theirs)
        with self.assertRaises(sessions.Changed):
            book.remove(1)
        self.assertEqual(book.path.read_text(), theirs)
        self.assertIn("denver9", [t.name for t in book.targets.values()])
        self.assertEqual(book.targets[1].name, "lab-core-1")  # has kept its number
        book.remove(1)
        self.assertNotIn("lab-core-1", book.path.read_text())
        # One that can't be read is said once, and the sessions stay.
        book.path.write_text("- folder: [")
        with self.assertRaises(ValueError):
            book.reread()
        self.assertFalse(book.reread())
        self.assertEqual(len(book.targets), 1)

    def test_a_change_of_the_same_length_at_the_same_time_is_seen(self):
        # Windows' clock moves every 16 ms, and file times with it.
        book = self.book(self.SHARED)
        was = book.path.stat()
        self.assertFalse(book.reread())
        book.path.write_text(self.SHARED.replace("denver1", "denver9"))
        os.utime(book.path, ns=(was.st_atime_ns, was.st_mtime_ns))
        self.assertTrue(book.reread())
        self.assertEqual(book.targets[1].name, "lab-core-1")
        self.assertIn("denver9", [t.name for t in book.targets.values()])
        self.assertFalse(book.reread())

    def test_other_shapes_of_file(self):
        book = self.book("base: &b {host: r1, port: 22}\nfolders:\n- folder: a\n  sessions: [*b, *b]\n"
                         "- {folder: b, sessions: }\n")
        first, second = book.targets
        r = dataclasses.replace
        book.edit(first, r(book.targets[first], name="one"))
        self.assertEqual([t.name for t in book.targets.values()], ["one", "r1"])
        book.rename_folder("b", "c")
        self.assertIn("folder: c", book.path.read_text())
        self.assertTrue(book.path.read_text().startswith("base:"))
        empty = self.book("")
        empty.add(sessions.Target(sessions.Hop("r1"), "r1", "x"))
        self.assertEqual(len(sessions.load(empty.path)), 1)
        with self.assertRaises(FileExistsError):
            sessions.Book.create(empty.path)
        self.assertTrue(self.book("# mine\n- folder: a\n").has_comments())

    def test_known_hosts_patterns(self):
        with tempfile.TemporaryDirectory() as d:
            own, user = pathlib.Path(d) / "own", pathlib.Path(d) / "user"
            k = HOST_KEY.get_base64()
            user.write_text(f"*.lab,!bad.lab ssh-rsa {k}\n[r1]:2222 ssh-rsa {k}\n"
                            f"@revoked r9 ssh-rsa {k}\nr8 ssh-rsa broken\n")
            known = hostkeys.KnownHosts(own, user)
            found = {n: len(known.find(n)) for n in ("a.lab", "bad.lab", "[r1]:2222", "r1", "r9", "r8")}
            self.assertEqual(found, {"a.lab": 1, "bad.lab": 0, "[r1]:2222": 1, "r1": 0, "r9": 0, "r8": 0})
            known.add("r1", HOST_KEY)
            known.add("r2", HOST_KEY)
            self.assertEqual((known.forget("r1"), len(known.find("r1")), len(known.find("r2"))), (1, 0, 1))


if __name__ == "__main__":
    unittest.main()
