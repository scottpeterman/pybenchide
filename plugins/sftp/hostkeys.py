"""Is this the server it was last time?

Reads ~/.ssh/known_hosts and the plugin's own file, and writes only its own.
"""
import base64
import fnmatch
import hashlib
import pathlib

from paramiko.hostkeys import HostKeyEntry, HostKeys

USER_FILE = pathlib.Path("~/.ssh/known_hosts").expanduser()


def name_for(host, port):
    return host if port == 22 else f"[{host}]:{port}"


def fingerprint(key):
    digest = hashlib.sha256(key.asbytes()).digest()
    return "SHA256:" + base64.b64encode(digest).decode().rstrip("=")


def _matches(pattern, name):
    if pattern.startswith("|1|"):
        return HostKeys.hash_host(name, pattern) == pattern
    if "*" in pattern or "?" in pattern:
        # Not fnmatch's own [..]: "[host]:2222" is how a port is written.
        return fnmatch.fnmatchcase(name.lower(), pattern.lower().replace("[", "[[]"))
    return pattern.lower() == name.lower()


def _entries(path):
    """(line number, patterns, key) of each line that can be read. One bad line
    must not hide the rest, which is what paramiko's own reader does."""
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return
    for number, line in enumerate(lines, 1):
        line = line.strip()
        if not line or line[0] in "#@":  # @cert-authority and @revoked are not known here
            continue
        try:
            entry = HostKeyEntry.from_line(line, number)
        except Exception:
            entry = None
        if entry is not None and entry.key is not None:
            yield number, entry.hostnames, entry.key


class KnownHosts:
    def __init__(self, own, user=None):
        self.own = pathlib.Path(own)
        self.user = USER_FILE if user is None else pathlib.Path(user)

    def find(self, name):
        """[(file, line number, key)]"""
        out = []
        for path in (self.own, self.user):
            for number, patterns, key in _entries(path):
                if any(p.startswith("!") and _matches(p[1:], name) for p in patterns):
                    continue
                if any(_matches(p, name) for p in patterns):
                    out.append((path, number, key))
        return out

    def add(self, name, key):
        with self.own.open("a", encoding="utf-8") as f:
            f.write(f"{name} {key.get_name()} {key.get_base64()}\n")

    def forget(self, name):
        """Takes it out of the plugin's own file. How many lines went."""
        gone = {n for n, patterns, _ in _entries(self.own) if name in patterns}
        if gone:
            lines = self.own.read_text(encoding="utf-8").splitlines(keepends=True)
            self.own.write_text("".join(x for i, x in enumerate(lines, 1) if i not in gone),
                                encoding="utf-8")
        return len(gone)
