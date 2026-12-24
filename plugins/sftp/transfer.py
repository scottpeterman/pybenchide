"""Files and folders over SFTP: first a plan of everything there is to copy and
what is in its way, then the copying. Knows nothing of the tab.

Began as sftpqt's worker. What is different, and why:

UPLOADS TOO go to NAME.part and are renamed when they are whole. Written
straight to its name, a file that was stopped half way had already destroyed
the one it was to replace.

MODES are copied only between systems that have them: Windows says 0666 of
every file, and an upload from there made each one writable by everybody.

NAMES a server sends are not trusted to be names: "../x" is left out.
"""
import dataclasses
import os
import posixpath
import socket
import stat

from paramiko.ssh_exception import SSHException

PART = ".part"
AHEAD = 256  # blocks of 32 KB asked for at a time; paramiko would ask for the whole file
HAS_MODES = os.name != "nt"


class Stopped(Exception):
    """The user stopped it."""


@dataclasses.dataclass(frozen=True)
class Item:
    src: str
    dst: str
    size: int
    mode: int
    mtime: float


@dataclasses.dataclass
class Plan:
    upload: bool
    dirs: list = dataclasses.field(default_factory=list)     # to make, parents first
    files: list = dataclasses.field(default_factory=list)    # Items
    there: set = dataclasses.field(default_factory=set)      # each dst that exists
    left_out: list = dataclasses.field(default_factory=list)  # said in words

    @property
    def size(self):
        return sum(f.size for f in self.files)

    def without_existing(self):
        return dataclasses.replace(self, files=[f for f in self.files if f.dst not in self.there],
                                   there=set())


@dataclasses.dataclass
class Result:
    copied: int = 0
    size: int = 0
    failed: list = dataclasses.field(default_factory=list)  # said in words
    stopped: bool = False
    lost: str = ""  # why the connection can't be used any more


def human(n):
    n = float(n)
    for unit in ("B", "KB", "MB", "GB", "TB"):
        if n < 1024 or unit == "TB":
            return f"{n:.0f} {unit}" if unit == "B" else f"{n:.1f} {unit}"
        n /= 1024


def is_name(name):
    """Whether it is one, here: not a way to somewhere else."""
    return (name not in ("", ".", "..") and "/" not in name and "\0" not in name
            and (os.name != "nt" or not any(c in name for c in '\\:')))


def why(e):
    return getattr(e, "strerror", None) or str(e) or type(e).__name__


# --- planning. check() raises Stopped; found(n) hears how many files there are ---

def plan_upload(sftp, source, remote_dir, check, found):
    plan = Plan(upload=True)
    source = os.path.abspath(source)
    base = os.path.basename(source)
    if not base:
        raise ValueError(f"{source} is a whole disk. Choose something in it.")

    def add(path, dst):
        try:
            st = os.stat(path)
        except OSError as e:
            plan.left_out.append(f"{path} ({why(e)})")
            return
        if stat.S_ISREG(st.st_mode):
            plan.files.append(Item(path, dst, st.st_size, st.st_mode, st.st_mtime))
        else:
            plan.left_out.append(f"{path} (not a regular file)")

    if os.path.isdir(source):
        def unreadable(e):
            plan.left_out.append(f"{e.filename} ({why(e)})")
        for root, folders, names in os.walk(source, onerror=unreadable):
            check()
            rel = os.path.relpath(root, source)
            there = posixpath.join(remote_dir, base, *([] if rel == "." else rel.split(os.sep)))
            plan.dirs.append(there)
            for f in list(folders):
                if os.path.islink(os.path.join(root, f)):  # may lead back up
                    plan.left_out.append(f"{os.path.join(root, f)} (link to a folder)")
                    folders.remove(f)
            for name in names:
                add(os.path.join(root, name), posixpath.join(there, name))
            found(len(plan.files))
    else:
        add(source, posixpath.join(remote_dir, base))

    # One listing for each folder, not one question for each file.
    by_dir = {}
    for f in plan.files:
        by_dir.setdefault(posixpath.dirname(f.dst), []).append(f.dst)
    for folder, wanted in by_dir.items():
        check()
        try:
            names = set(sftp.listdir(folder))
        except FileNotFoundError:
            continue
        except PermissionError:  # may be written to all the same
            names = {posixpath.basename(d) for d in wanted if _exists(sftp, d)}
        plan.there.update(d for d in wanted if posixpath.basename(d) in names)
    return plan


def _exists(sftp, path):
    try:
        sftp.stat(path)
        return True
    except FileNotFoundError:
        return False


def plan_download(sftp, source, local_dir, check, found):
    plan = Plan(upload=False)
    source = posixpath.normpath(source)
    base = posixpath.basename(source)
    if not is_name(base):
        raise ValueError(f"{source} can't be a file or folder here. Choose something in it.")
    st = sftp.stat(source)
    if not stat.S_ISDIR(st.st_mode or 0):
        plan.files.append(_item(source, os.path.join(local_dir, base), st))
    else:
        todo = [(source, os.path.join(local_dir, base))]
        while todo:
            check()
            folder, here = todo.pop()
            try:
                entries = sftp.listdir_attr(folder)
            except (PermissionError, FileNotFoundError) as e:
                plan.left_out.append(f"{folder} ({why(e)})")
                continue
            plan.dirs.append(here)
            for a in entries:
                path = posixpath.join(folder, a.filename)
                if not is_name(a.filename):
                    plan.left_out.append(f"{path!r} (not a name for a file here)")
                    continue
                mode = a.st_mode or 0
                if stat.S_ISLNK(mode):
                    check()
                    try:
                        a = sftp.stat(path)
                    except (PermissionError, FileNotFoundError):
                        plan.left_out.append(f"{path} (link to nothing)")
                        continue
                    mode = a.st_mode or 0
                    if stat.S_ISDIR(mode):
                        plan.left_out.append(f"{path} (link to a folder)")
                        continue
                to = os.path.join(here, posixpath.basename(path))
                if stat.S_ISDIR(mode):
                    todo.append((path, to))
                elif stat.S_ISREG(mode):
                    plan.files.append(_item(path, to, a))
                else:
                    plan.left_out.append(f"{path} (not a regular file)")
            found(len(plan.files))
    plan.there = {f.dst for f in plan.files if os.path.lexists(f.dst)}
    return plan


def _item(src, dst, st):
    return Item(src, dst, st.st_size or 0, st.st_mode or 0, st.st_mtime or 0)


# --- copying ---

def run(sftp, plan, check, report):
    """report(number, item, bytes done of all)"""
    result = Result()
    for folder in plan.dirs:
        try:
            check()
            if plan.upload:
                _make_remote(sftp, folder)
            else:
                os.makedirs(folder, exist_ok=True)
        except Stopped:
            result.stopped = True
            return result
        except Exception as e:
            result.failed.append(f"{folder}: {why(e)}")
            if _lost(sftp, e):
                result.lost = why(e)
                return result
    before = 0
    for number, item in enumerate(plan.files, 1):
        def moved(done, _):
            check()
            report(number, item, before + done)
        try:
            check()
            report(number, item, before)
            (_put if plan.upload else _get)(sftp, item, moved)
            result.copied += 1
            result.size += item.size
        except Stopped:
            result.stopped = True
            break
        except Exception as e:
            result.failed.append(f"{item.src}: {why(e)}")
            if _lost(sftp, e):
                result.lost = why(e)
                break
        before += item.size
    return result


def _lost(sftp, e):
    # After a timeout an answer may still come, and be taken for the next one's.
    return (isinstance(e, (EOFError, SSHException, socket.timeout, ConnectionError))
            or sftp.get_channel().closed)


def _make_remote(sftp, folder):
    try:
        sftp.mkdir(folder)
    except OSError as e:
        # Most servers say only "Failure" for one that is there.
        try:
            if stat.S_ISDIR(sftp.stat(folder).st_mode or 0):
                return
        except FileNotFoundError:
            raise e from None
        raise FileExistsError(None, "is there, and is not a folder") from None


def _put(sftp, item, moved):
    dst, there = item.dst, True
    try:
        if stat.S_ISLNK(sftp.lstat(dst).st_mode or 0):
            dst = sftp.normalize(dst)  # what it points at is replaced, not the link
    except FileNotFoundError:
        there = False
    part = dst + PART
    try:
        sftp.put(item.src, part, callback=moved, confirm=True)
        try:
            if HAS_MODES:
                sftp.chmod(part, item.mode & 0o777)
            sftp.utime(part, (item.mtime, item.mtime))
        except OSError:
            pass  # it is the file that matters
        if not there:
            sftp.rename(part, dst)
            return
        try:
            sftp.posix_rename(part, dst)
            return
        except OSError:  # an OpenSSH extension; without it there is a gap
            sftp.remove(dst)
    except BaseException:
        try:
            sftp.remove(part)
        except Exception:
            pass
        raise
    try:
        sftp.rename(part, dst)
    except OSError as e:  # the only copy there is now
        raise OSError(None, f"{why(e)}. The old one is gone, and the new one is {part}") from e


def _get(sftp, item, moved):
    part = item.dst + PART
    try:
        sftp.get(item.src, part, callback=moved, max_concurrent_prefetch_requests=AHEAD)
        try:
            if HAS_MODES and item.mode:
                os.chmod(part, item.mode & 0o777)
            if item.mtime:
                os.utime(part, (item.mtime, item.mtime))
        except OSError:
            pass
        os.replace(part, item.dst)
    except BaseException:
        try:
            os.remove(part)
        except OSError:
            pass
        raise
