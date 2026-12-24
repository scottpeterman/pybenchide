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

A mapping with a 'folders' list is read too. Other keys are left alone:
passwords and credential ids in particular are neither read nor kept.
"""
import dataclasses
import pathlib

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


def load(path):
    """[Target], in the file's order."""
    import yaml
    path = pathlib.Path(path).expanduser()
    try:
        data = yaml.safe_load(path.read_text(encoding="utf-8"))
    except yaml.YAMLError as e:
        raise ValueError(f"{path.name} is not YAML: {e}") from None
    if isinstance(data, dict):
        data = data.get("folders")
    if not isinstance(data, list):
        raise ValueError(f"{path.name}: expected a list of folders")
    out = []
    for i, folder in enumerate(data, 1):
        if not isinstance(folder, dict):
            continue
        name = _str(folder.get("folder_name") or folder.get("folder")) or f"Folder {i}"
        for s in folder.get("sessions") or []:
            if not isinstance(s, dict) or not _str(s.get("host")):
                continue
            jump = _str(s.get("jump_host"))
            out.append(Target(
                Hop(_str(s["host"]), _port(s.get("port"), _str(s["host"])), _str(s.get("username"))),
                _str(s.get("display_name")) or _str(s["host"]), name, _str(s.get("key_file")),
                None if jump.lower() in _NO_JUMP
                else Hop(jump, _port(s.get("jump_port"), jump), _str(s.get("jump_username"))),
                {"password": True, "key": False}.get(_str(s.get("auth")).lower()),
                _flag(s), jump != "" and jump.lower() in _NO_JUMP))
    if not out:
        raise ValueError(f"{path.name} has no sessions with a host")
    return out
