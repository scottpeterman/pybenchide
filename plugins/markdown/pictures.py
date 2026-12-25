"""Where a page's pictures are on this machine.

A README that is also shown on PyPI has the full addresses of its pictures on
GitHub, and those are files of the checkout it was opened from. They are found
by the repository's own remotes, so nothing is fetched.
"""
import os
import pathlib
import re
import urllib.parse
import urllib.request

KINDS = {".png", ".jpg", ".jpeg", ".gif", ".bmp", ".webp", ".svg", ".ico"}
REMOTE = re.compile(r"^\s*url\s*=\s*\S*?github\.com[:/]+([^/\s]+)/([^/\s]+?)(?:\.git)?/?\s*$",
                    re.I | re.M)


def local(base, address):
    """(path, anchor) of an address that is a file here, or None."""
    if address.startswith(("//", "\\")):  # another machine's
        return None
    parts = urllib.parse.urlsplit(address)
    if parts.scheme == "file":
        if parts.netloc not in ("", "localhost"):
            return None
        path = urllib.request.url2pathname(parts.path)
    elif parts.scheme and len(parts.scheme) > 1:  # one letter is a drive
        return None
    else:
        path, _, _ = address.partition("#")
        path = urllib.parse.unquote(path.partition("?")[0])
    path = os.path.normpath(os.path.join(base.parent, path))
    if path.startswith(("//", "\\\\")) and not str(base).startswith(("//", "\\\\")):
        return None
    return pathlib.Path(path), urllib.parse.unquote(parts.fragment)


def checkout(base):
    """(the top folder of the repository `base` is in, {(owner, name)} of its
    GitHub remotes), or (None, set())"""
    for top in base.parents:
        git = top / ".git"
        try:
            if git.is_file():  # a worktree's, or a submodule's
                git = top / git.read_text(encoding="utf-8").partition("gitdir:")[2].strip()
                if (git / "commondir").is_file():
                    git = git / (git / "commondir").read_text(encoding="utf-8").strip()
            elif not git.is_dir():
                continue
            config = (git / "config").read_text(encoding="utf-8", errors="replace")
        except OSError as e:
            print(f"{top}: its remotes were not read: {e!r}")
            return None, set()
        return top, {(o.lower(), n.lower()) for o, n in REMOTE.findall(config)}
    return None, set()


class Pictures:
    """Called with an address, gives the full path of the picture or None."""

    def __init__(self, base):
        self.base, self.repository = base, None

    def __call__(self, address):
        found = local(self.base, address)
        path = found[0] if found else self.on_github(address)
        if path and path.suffix.lower() in KINDS and path.is_file():
            return str(path)
        return None

    def on_github(self, address):
        parts = urllib.parse.urlsplit(address)
        names = [n for n in urllib.parse.unquote(parts.path).split("/") if n]
        host = (parts.hostname or "").lower()
        if parts.scheme not in ("http", "https") or len(names) < 4 or ".." in names:
            return None
        if host in ("github.com", "www.github.com") and names[2] in ("blob", "raw"):
            del names[2]
        elif host != "raw.githubusercontent.com":
            return None
        if self.repository is None:
            self.repository = checkout(self.base)
        top, remotes = self.repository
        if (names[0].lower(), names[1].lower()) not in remotes:
            return None
        rest = names[2:]
        if rest[:2] in (["refs", "heads"], ["refs", "tags"]):
            rest = rest[2:]
        # A branch can have slashes in it, and which one it is isn't known.
        for i in range(1, len(rest)):
            path = top.joinpath(*rest[i:])
            if path.is_file():
                return path
        return None
