"""The folder/sessions YAML that terminaltelemetry2 and the other terminal apps
share, and the "user@host:port" people type.

    - folder_name: site1                # or 'folder'
      sessions:
        - display_name: router1.site1
          host: 10.1.1.1
          port: '22'
          username: admin               # optional
          key_file: ~/.ssh/old_rsa      # optional
          jump_host: bastion-site1      # optional; '', 'none', 'direct': none
          jump_port: 22                 # optional
          jump_username: scott          # optional
          auth: password                # optional; or key: keys first
          legacy: true                  # optional; allow legacy ciphers

A mapping with a 'folders' list is read too.

THE FILE IS SHARED. Other apps keep more in it (DeviceType, credsid, ...), so
Book changes only what the user changed and writes the rest back as it was,
unknown keys and entries included. Passwords in it are neither shown nor
touched. If another program has written it since it was read, it is read again
rather than written over.
"""
import dataclasses
import os
import pathlib
import shutil
import tempfile
import threading
import time

_NO_JUMP = {"", "none", "direct", "null", "no"}


@dataclasses.dataclass(frozen=True)
class Hop:
    host: str
    port: int = 22
    user: str = ""

    def __str__(self):
        return ((self.user + "@" if self.user else "") +
                (f"[{self.host}]" if ":" in self.host else self.host) +
                (f":{self.port}" if self.port != 22 else ""))


@dataclasses.dataclass(frozen=True)
class Target:
    hop: Hop
    name: str = ""
    folder: str = ""
    key_file: str = ""
    jump: Hop | None = None
    password_only: bool | None = None  # None: whatever the default is
    legacy: bool | None = None  # None: whatever the default is
    direct: bool = False  # said to need no jump host, whatever the default is

    @property
    def title(self):
        return self.name or self.hop.host


def _port(value, what):
    text = "" if value is None else str(value).strip()
    if not text:
        return 22
    if not text.isdecimal() or not 0 < int(text) < 65536:
        raise ValueError(f"{what}: {text!r} is not a port")
    return int(text)


def parse_hop(text):
    """[user@]host[:port]. An IPv6 address with a port needs its brackets."""
    text = text.strip()
    user, _, rest = text.rpartition("@")
    if rest.startswith("["):
        host, closed, port = rest[1:].partition("]")
        if not closed or (port and not port.startswith(":")):
            raise ValueError(f"{text!r}: expected [address]:port")
        port = port[1:]
    elif rest.count(":") == 1:
        host, _, port = rest.partition(":")
    else:
        host, port = rest, ""
    if not host or any(c.isspace() for c in host) or host.startswith("-"):
        raise ValueError(f"{text!r} is not [user@]host[:port]")
    return Hop(host, _port(port, text), user)


def parse_jump(text):
    """(Hop or None, whether it was said that there is none)"""
    text = text.strip()
    if text.lower() in _NO_JUMP:
        return None, text != ""
    return parse_hop(text), False


def _str(value):
    return "" if value is None else str(value).strip()


def _flag(s):
    # legacy_ssh is what netlapse calls it.
    value = s.get("legacy", s.get("legacy_ssh"))
    if isinstance(value, bool):
        return value
    return {"true": True, "yes": True, "false": False, "no": False}.get(_str(value).lower())


def _folder_key(folder):
    return "folder_name" if "folder_name" in folder or "folder" not in folder else "folder"


def _plain(value):
    """A copy that shares nothing. Two sessions made from one YAML anchor
    would otherwise both change with either."""
    if isinstance(value, dict):
        return {k: _plain(v) for k, v in value.items()}
    if isinstance(value, list):
        return [_plain(v) for v in value]
    return value


def _target(s, folder):
    host = _str(s.get("host"))
    jump = _str(s.get("jump_host"))
    return Target(
        Hop(host, _port(s.get("port"), host), _str(s.get("username"))),
        _str(s.get("display_name")) or host, folder, _str(s.get("key_file")),
        None if jump.lower() in _NO_JUMP
        else Hop(jump, _port(s.get("jump_port"), jump), _str(s.get("jump_username"))),
        {"password": True, "key": False}.get(_str(s.get("auth")).lower()),
        _flag(s), jump != "" and jump.lower() in _NO_JUMP)


def _put(s, key, value):
    if value in ("", None):
        s.pop(key, None)
    else:
        s[key] = value


def _store(s, new):
    """Writes into the mapping `s` what `new` says differently."""
    old = _target(s, new.folder) if _str(s.get("host")) else None

    def changed(get):
        return old is None or get(old) != get(new)
    if changed(lambda t: t.title):
        s["display_name"] = new.title
    if changed(lambda t: t.hop.host):
        s["host"] = new.hop.host
    if changed(lambda t: t.hop.port):
        s["port"] = str(new.hop.port)  # as text, like the apps that share it
    if changed(lambda t: t.hop.user):
        _put(s, "username", new.hop.user)
    if changed(lambda t: t.key_file):
        _put(s, "key_file", new.key_file)
    if changed(lambda t: (t.jump, t.direct)):
        jump = new.jump
        _put(s, "jump_host", jump.host if jump else "none" if new.direct else "")
        _put(s, "jump_port", jump.port if jump and jump.port != 22 else None)
        _put(s, "jump_username", jump.user if jump else "")
    if changed(lambda t: t.password_only):
        _put(s, "auth", {True: "password", False: "key"}.get(new.password_only))
    if changed(lambda t: t.legacy):
        _put(s, "legacy_ssh" if "legacy_ssh" in s and "legacy" not in s else "legacy", new.legacy)


class Changed(ValueError):
    """Somebody else wrote the file. It has been read again."""


class Book:
    """A session file: `targets` by a number that stays a session's own for as
    long as its folder, name and host do, and the names of its `folders`."""

    def __init__(self, path):
        self.path = pathlib.Path(path).expanduser()
        self.lock = threading.RLock()
        self._ids = {}   # (folder, name, host, which of those) -> number
        self._next = 0
        self._text = ""  # what the sessions are from
        self._seen = ""  # what was last in the file, which may not be readable
        self.read()

    @classmethod
    def create(cls, path):
        """An empty one. Never over a file that is there."""
        path = pathlib.Path(path).expanduser()
        path.parent.mkdir(parents=True, exist_ok=True)
        with open(path, "x", encoding="utf-8") as f:
            f.write("[]\n")
        return cls(path)

    def read(self):
        with self.lock:
            self._seen = self.path.read_text(encoding="utf-8")
            self._parse(self._seen)

    def reread(self):
        """Whether the file was different, for something that looks now and
        then. Raises once for each change it can't read, and keeps the old.
        By what is in it: two writes close together can leave the same time
        and size, on Windows above all."""
        with self.lock:
            text = self.path.read_text(encoding="utf-8")
            if text == self._seen:
                return False
            self._seen = text
            if text == self._text:
                return False
            self._parse(text)
            return True

    def _parse(self, text):
        import yaml
        name = self.path.name
        try:
            data = _plain(yaml.safe_load(text))
        except (yaml.YAMLError, RecursionError) as e:
            raise ValueError(f"{name} is not YAML: {e}") from None
        if data is None:
            data = []
        folders = data.get("folders") if isinstance(data, dict) else data
        if not isinstance(folders, list):
            raise ValueError(f"{name}: expected a list of folders")
        names, targets, places, ids = [], {}, {}, {}
        for i, folder in enumerate(folders, 1):
            if not isinstance(folder, dict):
                continue
            title = _str(folder.get("folder_name") or folder.get("folder")) or f"Folder {i}"
            names.append((title, folder))
            got = folder.get("sessions")
            for s in got if isinstance(got, list) else []:
                if not isinstance(s, dict) or not _str(s.get("host")):
                    continue
                target = _target(s, title)
                key = (title, target.name, target.hop.host)
                n = 0
                while (*key, n) in ids:
                    n += 1
                number = self._ids.get((*key, n))
                if number is None:
                    number, self._next = self._next, self._next + 1
                ids[(*key, n)] = number
                targets[number] = target
                places[number] = (folder, s)
        # Only now: a file that can't be read changes nothing.
        self._data, self._folders, self._places = data, names, places
        self._ids, self._text, self.targets = ids, text, targets

    @property
    def folders(self):
        return list(dict.fromkeys(name for name, _ in self._folders))

    def has_comments(self):
        """Or what may be one: they are lost when the file is written."""
        return any(line.lstrip().startswith("#") or " #" in line
                   for line in self._text.splitlines())

    # --- changing it; each of these writes the file ---

    def add(self, target, like=None):
        """`like`, a session's number: with the keys that one has besides."""
        def work():
            s = _plain(self._place(like)[1]) if like is not None else {}
            _store(s, target)
            self._sessions(target.folder).append(s)
        self._change(work)

    def edit(self, number, target):
        def work():
            folder, s = self._place(number)
            if self.targets[number].folder != target.folder:
                folder["sessions"][:] = [x for x in folder["sessions"] if x is not s]
                self._sessions(target.folder).append(s)
            _store(s, target)
        self._change(work)

    def remove(self, number):
        def work():
            folder, s = self._place(number)
            folder["sessions"][:] = [x for x in folder["sessions"] if x is not s]
        self._change(work)

    def rename_folder(self, old, new):
        new = new.strip()
        if not new:
            raise ValueError("A folder needs a name")

        def work():
            if new != old and new in self.folders:
                raise ValueError(f"There is a folder {new} already")
            for name, folder in self._folders:
                if name == old:
                    folder[_folder_key(folder)] = new
        self._change(work)

    def remove_folder(self, name):
        def work():
            gone = [f for n, f in self._folders if n == name]
            top = self._data["folders"] if isinstance(self._data, dict) else self._data
            top[:] = [f for f in top if not any(f is g for g in gone)]
        self._change(work)

    def _place(self, number):
        if number not in self._places:
            raise ValueError("That session is no longer in the file")
        return self._places[number]

    def _sessions(self, name):
        for title, folder in self._folders:
            if title == name:
                if not isinstance(folder.get("sessions"), list):
                    folder["sessions"] = []
                return folder["sessions"]
        folder = {"folder_name": name, "sessions": []}
        (self._data["folders"] if isinstance(self._data, dict) else self._data).append(folder)
        self._folders.append((name, folder))
        return folder["sessions"]

    def _change(self, work):
        import yaml
        with self.lock:
            if self.path.read_text(encoding="utf-8") != self._text:
                self.read()
                raise Changed(f"{self.path.name} was changed by another program, and has been read "
                              "again. Nothing was saved: check it, and save again.")
            before = self._text
            try:
                work()
                text = yaml.safe_dump(self._data, sort_keys=False, allow_unicode=True,
                                      default_flow_style=False, width=1000)
                if yaml.safe_load(before) != yaml.safe_load(text):
                    self._write(text)
                    self._parse(text)
                    self._seen = text
            except BaseException:
                self._parse(before)
                raise

    def _write(self, text):
        # Whole or not at all, and through a link to the file it names.
        path = self.path.resolve()
        fd, part = tempfile.mkstemp(dir=path.parent, prefix=f".{path.name}.")
        try:
            with open(fd, "w", encoding="utf-8") as f:
                f.write(text)
            shutil.copymode(path, part)
            for left in reversed(range(10)):
                try:
                    os.replace(part, path)
                    break
                except PermissionError:  # Windows: another tab is just reading it
                    if not left or os.name != "nt":
                        raise
                    time.sleep(0.05)
        except BaseException:
            os.unlink(part)
            raise

    def back_up(self):
        """A copy beside it, over nothing. Its path."""
        for n in range(1, 1000):
            copy = self.path.with_name(self.path.name + (".bak" if n == 1 else f".bak{n}"))
            if not copy.exists():
                shutil.copy2(self.path, copy)
                return copy
        raise OSError(f"{self.path.name} has too many .bak files beside it")


def load(path):
    """[Target], in the file's order."""
    return list(Book(path).targets.values())
