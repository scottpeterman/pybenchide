"""One SSH connection, by way of a jump host if there is one.

The connect half began as terminaltelemetry2's. What is different, and why:

RSA KEYS AND OLD DEVICES. Many devices can only check SHA-1 ("ssh-rsa")
signatures, some of them while claiming otherwise; new servers refuse those.
terminaltelemetry2 connects twice, SHA-1 first, whatever the first failure was,
so a mistyped password was sent twice, and an account that locks after three
was one typo from locked. Here the server is first asked how one may log in, as
OpenSSH does. Its answer comes after the list of signatures it takes, if it
has one, and paramiko then picks the right one. Only when there is no list is
SHA-1 tried and then, on a new connection, SHA-2. A password is only sent when
it has been typed for it.

DEVICES THAT HANG UP. Old gear counts every refused key as a failed login, and
may end the connection before the password has had its turn, or at a method it
doesn't like. Then it is connected to again without that method (_Without),
but only if nothing the user typed had been sent: that is never sent twice.

HOST KEYS are checked before anything else is said.

NEVER THE AGENT: paramiko's Transport, used directly here, knows nothing of it.

The SFTP plugin has a copy of this file: see FILES in tests/python/test_sftp_plugin.py.
"""
import dataclasses
import errno
import getpass
import os
import pathlib
import select
import socket
import time

import paramiko
from paramiko.ssh_exception import (AuthenticationException, BadAuthenticationType,
                                    PasswordRequiredException, SSHException)

import algorithms
import hostkeys
import sessions

CONNECT_TIMEOUT = 20
NEGOTIATE_TIMEOUT = 30  # an emulated router takes seconds over the arithmetic
KEEPALIVE = 30
LAST_WORD = 0.5  # how long after a refusal a device may take to hang up
PASSWORD_TRIES = 3
DEFAULT_KEYS = ("~/.ssh/id_ed25519", "~/.ssh/id_ecdsa", "~/.ssh/id_rsa")
PASSWORD = "Password"  # what Defaults calls a login without keys
_IN_PROGRESS = {errno.EINPROGRESS, errno.EWOULDBLOCK, errno.EALREADY,
                getattr(errno, "WSAEWOULDBLOCK", -1)}


class Closed(Exception):
    """close() was called, or the user gave up at a prompt."""


class Refused(Exception):
    """It can't go on, for a reason said in words."""


class _WantsSha2(Exception):
    """SHA-1 signatures were refused by a server that doesn't say what it takes."""


class _Without(Exception):
    """The connection ended at this method. Again, and not with that."""

    def __init__(self, method, why):
        super().__init__(why)
        self.method = method


def settle(target, settings):
    """(target, key files): what the session leaves open filled in from Defaults."""
    user = settings.get("user") or getpass.getuser()
    jump = target.jump
    if jump is None and not target.direct:
        jump = sessions.parse_jump(settings.get("jump", ""))[0]

    def named(hop):
        return hop if hop is None or hop.user else dataclasses.replace(hop, user=user)
    where = dataclasses.replace(
        target, hop=named(target.hop), jump=named(jump),
        legacy=bool(settings.get("legacy")) if target.legacy is None else target.legacy)
    key = target.key_file or settings.get("key")
    password_only = target.password_only
    if password_only is None:
        password_only = settings.get("login") == PASSWORD and not target.key_file
    if password_only:
        return where, []
    return where, [key] if key else [k for k in DEFAULT_KEYS
                                     if pathlib.Path(k).expanduser().is_file()]


class Connection:
    """`ui` has say(text), ask(prompt, echo) and confirm(text, ok): see main.py."""

    def __init__(self, target, keys, known, ui):
        self._target, self._keys, self._known, self._ui = target, keys, known, ui
        self._closed = False
        self._open = []        # sockets and transports, the last opened last
        self._loaded = {}      # path -> key, so a passphrase is asked for once
        self.channel = None
        self.weak = []
        self.legacy = target.legacy  # may be allowed on the way: see _transport
        self._old_first = set()      # hops that needed that

    # --- from any thread ---

    def close(self):
        self._closed = True
        for thing in reversed(self._open):
            try:
                if isinstance(thing, socket.socket):
                    thing.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            try:
                thing.close()
            except Exception:
                pass

    @property
    def closed(self):
        return self._closed

    # --- connecting ---

    def connect(self):
        """Connects and logs in. Returns the transport."""
        jump = self._target.jump
        through = None
        if jump is not None:
            self._ui.say(f"Jump host {jump}")
            through = self._log_in(jump, None)
        transport = self._log_in(self._target.hop, through)
        self.weak = algorithms.weak(transport)
        transport.set_keepalive(KEEPALIVE)
        self._check()
        return transport

    def open(self, size, term="xterm-256color"):
        """connect(), and a shell. Returns its channel."""
        transport = self.connect()
        self.channel = transport.open_session(timeout=CONNECT_TIMEOUT)
        self.channel.get_pty(term, *size)
        self.channel.invoke_shell()
        self._check()
        return self.channel

    def _check(self):
        if self._closed:
            raise Closed()

    def _track(self, thing):
        self._open.append(thing)
        if self._closed:  # closed between making it and this line
            self.close()
            raise Closed()
        return thing

    def _log_in(self, hop, through):
        sha2, without = False, set()
        while True:  # each time round with one thing fewer to try
            transport = self._transport(hop, through)
            try:
                self._authenticate(transport, hop, sha2, without)
                return transport
            except _WantsSha2:
                sha2 = True
            except _Without as e:
                without.add(e.method)
                self._ui.say(f"{e}. Connecting again without that.")
            except (SSHException, EOFError) as e:
                self._check()
                raise Refused(f"{hop.host}: {self.ended(transport, str(e))}") from e
            transport.close()
            self._check()

    @staticmethod
    def ended(transport, problem="the connection was closed"):
        problem = problem or "the connection was closed"
        if transport.goodbye:
            problem += f'. It said: "{transport.goodbye}"'
        return problem

    def _transport(self, hop, through):
        """Connected, and the host key accepted."""
        name = hostkeys.name_for(hop.host, hop.port)
        known = self._known.find(name)
        # Some old devices offer something newer and then fail at it, or never
        # answer: rsa-sha2 signatures above all. With legacy ciphers allowed,
        # the old ones are then asked for first. Nothing has been sent yet that
        # could count as a login.
        old_first = hop in self._old_first
        while True:
            sock = self._socket(hop, through)
            transport = self._track(algorithms.Transport(sock))
            transport.auth_timeout = 600  # a person is answering
            transport.banner_timeout = NEGOTIATE_TIMEOUT
            algorithms.offer(transport, [key.get_name() for _, _, key in known],
                             self.legacy, old_first)
            problem = None
            try:
                transport.start_client(timeout=NEGOTIATE_TIMEOUT)
                # On a timeout it just returns.
                if not transport.initial_kex_done:
                    problem = f"no agreement on keys and ciphers in {NEGOTIATE_TIMEOUT} s"
            except (SSHException, EOFError) as e:
                problem = str(e) or "the connection was closed"
            print(f"{hop.host}: {algorithms.describe(transport)}")
            if problem is None:
                break
            transport.close()
            self._check()
            print(f"{hop.host}: {problem}")
            why, helps = algorithms.nothing_shared(transport, self.legacy)
            if helps:
                self._ui.say(f"{hop.host}: {why}")
                if not self._ui.confirm(f"{hop.host}: {why}\n\nThose are old, and no longer "
                                        "considered safe. Allow them for this connection?",
                                        "Allow"):
                    raise Refused(f"{hop.host}: {why}\nCheck Allow legacy ciphers to connect.")
                self._check()
                self.legacy = True
                continue
            if why or old_first or not self.legacy:
                if not why:
                    problem = self.ended(transport, problem)
                    if not self.legacy:
                        problem += ("\nIf it is an old device, check Allow legacy ciphers "
                                    "and try again.")
                raise Refused(f"{hop.host}: {why or problem}")
            self._ui.say(f"{problem}. Trying again with the old algorithms first.")
            old_first = True
            self._old_first.add(hop)
        self._check_host_key(transport.get_remote_server_key(), name, known)
        return transport

    def _socket(self, hop, through):
        self._check()
        if through is not None:
            try:
                return through.open_channel("direct-tcpip", (hop.host, hop.port), ("127.0.0.1", 0),
                                            timeout=CONNECT_TIMEOUT)
            except SSHException as e:
                self._check()
                raise Refused(f"the jump host could not reach {hop.host}:{hop.port}: {e}") from e
        # create_connection(), but close() can stop it.
        end = time.monotonic() + CONNECT_TIMEOUT
        problem = None
        for family, kind, proto, _, address in socket.getaddrinfo(hop.host, hop.port,
                                                                  type=socket.SOCK_STREAM):
            sock = self._track(socket.socket(family, kind, proto))
            try:
                sock.setblocking(False)
                code = sock.connect_ex(address)
                if code and code not in _IN_PROGRESS:
                    raise OSError(code, os.strerror(code))
                while True:
                    self._check()
                    if time.monotonic() > end:
                        raise TimeoutError(f"no answer from {hop.host}:{hop.port} "
                                           f"in {CONNECT_TIMEOUT} s" +
                                           ("" if through or self._target.jump else
                                            ". If it is behind another host, "
                                            "set that as the jump host"))
                    _, can_write, failed = select.select([], [sock], [sock], 0.2)
                    if can_write or failed:
                        break
                code = sock.getsockopt(socket.SOL_SOCKET, socket.SO_ERROR)
                if code == errno.ECONNREFUSED or code == getattr(errno, "WSAECONNREFUSED", -1):
                    raise ConnectionRefusedError(code, f"{hop.host}:{hop.port} refused the connection")
                if code:
                    raise OSError(code, f"{hop.host}:{hop.port}: {os.strerror(code)}")
                sock.setblocking(True)
                return sock
            except OSError as e:
                sock.close()
                self._check()
                problem = e
        raise problem or OSError(f"no address for {hop.host}")

    def _check_host_key(self, key, name, known):
        shown = f"{key.get_name()} {hostkeys.fingerprint(key)}"
        if any(k == key for _, _, k in known):
            return
        same_type = [(f, n, k) for f, n, k in known if k.get_name() == key.get_name()]
        if same_type:
            path, line, old = same_type[0]
            fix = ("Right-click the session and choose Forget Host Key"
                   if path == self._known.own else f"Remove line {line} of {path}")
            raise Refused(
                f"THE HOST KEY OF {name} HAS CHANGED.\n"
                f"  It was  {old.get_name()} {hostkeys.fingerprint(old)}\n"
                f"  and is  {shown}\n"
                "Either the device was replaced or its keys were made again, or something is "
                "answering in its place. Nothing was sent to it.\n"
                f"If you know why it changed: {fix}, and connect again.")
        text = f"{name} has not been connected to before.\n\nIts host key is\n{shown}\n\n"
        if known:
            text = (f"{name} is known, but not with a key of this type.\n\nThis one is\n{shown}\n\n"
                    "It did not offer the key it is known by.\n\n")
        if not self._ui.confirm(text + "Trust it from now on?", "Trust"):
            raise Closed()
        self._check()
        self._known.add(name, key)

    # --- logging in ---

    def _authenticate(self, transport, hop, sha2, without):
        user = hop.user
        if "none" in without:
            allowed = ["publickey", "keyboard-interactive", "password"]
        else:
            try:
                transport.auth_none(user)
                return  # some old devices ask in the shell instead
            except BadAuthenticationType as e:
                allowed = e.allowed_types
                print(f"{hop.host}: {user} may log in by: {', '.join(allowed) or 'nothing'}")
            except AuthenticationException:
                self._check()
                if transport.is_active():
                    raise
                raise _Without("none", self.ended(
                    transport, f"{hop.host} hung up when asked how to log in")) from None
        offered = [a for a in allowed if a != "publickey"]
        if "publickey" in allowed and self._keys and "publickey" not in without:
            allowed = self._with_keys(transport, hop, sha2, allowed)
            if allowed is None:
                return
        allowed = [a for a in allowed if a != "publickey" and a not in without]
        tries = 0
        while True:
            self._check()
            asked = []
            if "keyboard-interactive" in allowed:
                def answer(title, instructions, prompts):
                    for text in (title, instructions):
                        if text.strip():
                            self._ui.say(text.strip())
                    asked.extend(prompts)
                    return [self._ui.ask(prompt, echo) for prompt, echo in prompts]
                login = lambda: transport.auth_interactive(user, answer)
            elif "password" in allowed:
                secret = self._ui.ask(f"{user}@{hop.host}'s password: ", False)
                login = lambda: transport.auth_password(user, secret, fallback=False)
            else:
                if offered:
                    raise Refused(f"{hop.host} hung up at each way to log in that it has: "
                                  f"{', '.join(offered)}")
                raise Refused(f"{hop.host} takes only a key, and " +
                              ("accepted none of them" if self._keys else "none was to be tried"))
            try:
                more = login()
            except BadAuthenticationType as e:
                if set(e.allowed_types) == set(allowed):
                    raise
                allowed = e.allowed_types
                continue
            except AuthenticationException:
                self._still_there(transport)
                interactive = "keyboard-interactive" in allowed
                if interactive and not asked and not transport.is_active():
                    raise _Without("keyboard-interactive", self.ended(
                        transport, f"{hop.host} hung up instead of asking for a password")) from None
                if interactive and not asked:
                    # Offered, and refused without a question: not set up
                    # there. Nothing was typed, so it is no try.
                    allowed = [a for a in allowed if a != "keyboard-interactive"]
                    if "password" not in allowed:
                        raise Refused(f"{hop.host} did not accept the login for {user}, "
                                      "and asked nothing") from None
                    continue
                tries += 1
                how = "keyboard-interactive" if interactive else "password"
                if not transport.auth_handler.refused:
                    # Not known to be wrong, then: say what is known.
                    raise Refused(self.ended(
                        transport, f"{hop.host} hung up during the {how} login for {user}")) from None
                # It ends the connection itself after its own limit.
                if tries >= PASSWORD_TRIES or not transport.is_active():
                    raise Refused(f"{hop.host} did not accept the {how} login for {user}") from None
                self._ui.say("Not accepted. Try again.")
                continue
            if not more:
                return
            allowed = more  # that was right, and it wants something else as well

    def _with_keys(self, transport, hop, sha2, allowed):
        """None when a key was enough, else the methods that are left."""
        says = "server-sig-algs" in transport.server_extensions
        # Those that need no passphrase first: one of them may be enough.
        for path in sorted(self._keys, key=self._is_locked):
            key = self._load(path)
            if key is None:
                continue
            guessing = key.get_name() == "ssh-rsa" and not says
            if sha2 and not guessing:
                continue  # refused on the first connection
            transport.disabled_algorithms = (
                {"pubkeys": ["ssh-rsa"] if sha2 else list(algorithms.RSA_SHA2)} if guessing else {})
            try:
                more = transport.auth_publickey(hop.user, key)
                return more or None
            except (SSHException, EOFError) as e:
                there = self._still_there(transport)
                if there and not isinstance(e, AuthenticationException):
                    raise
                if guessing and not sha2:
                    raise _WantsSha2() from None
                if not there:
                    raise self._keys_done(transport, hop, path, allowed) from None
        return [a for a in allowed if a != "publickey"]

    def _still_there(self, transport):
        """Whether it is, after a refusal. A device that has had enough refuses
        and then hangs up, and on a slow line there is time in between to ask
        for a password that would go nowhere."""
        transport.join(LAST_WORD)  # it is a thread, and ends with the connection
        self._check()
        return transport.is_active()

    def _keys_done(self, transport, hop, path, allowed):
        why = self.ended(transport, f"{hop.host} hung up after the key {path}")
        return _Without("publickey", why) if set(allowed) - {"publickey"} else Refused(why)

    def _is_locked(self, path):
        path = pathlib.Path(path).expanduser()
        if path in self._loaded:
            return False
        try:
            self._loaded[path] = paramiko.PKey.from_path(path)
        except (PasswordRequiredException, TypeError):
            return True
        except Exception:
            pass  # _load() says why
        return False

    def _load(self, path):
        path = pathlib.Path(path).expanduser()
        if path in self._loaded:
            return self._loaded[path]
        key = None
        secret = None
        for attempt in range(PASSWORD_TRIES + 1):
            try:
                key = paramiko.PKey.from_path(path, secret)
                break
            except (PasswordRequiredException, TypeError):
                pass  # it is encrypted; TypeError is cryptography's word for that
            except ValueError as e:
                if secret is None:
                    self._ui.say(f"{path} was not read: {e}")
                    break
                self._ui.say("Not the right passphrase.")
            except Exception as e:
                self._ui.say(f"{path} was not read: {e}")
                break
            if attempt < PASSWORD_TRIES:
                secret = self._ui.ask(f"Passphrase for {path} (Enter to do without this key): ",
                                      False).encode("utf-8")
                if not secret:
                    break
        self._loaded[path] = key
        return key
