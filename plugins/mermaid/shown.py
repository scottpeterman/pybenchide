"""What drawing a picture for the `image` part takes: files to hand it over
in, and how many dots to draw. plugins/images and plugins/mermaid each have a
copy of this file; the one in plugins/images is the one to edit.
"""
import os
import pathlib
import struct
import tempfile
import threading
import time
import traceback

from pybenchide_plugin import RpcError

SIDE, DOTS = 12000, 32_000_000  # the largest drawn: 128 MB once it is read
KEPT = 6


class Drawn:
    """A folder of this tab's own, for the pictures it has drawn. The last few
    stay, as pybenchide may not have read them yet."""

    def __init__(self):
        self._folder = tempfile.TemporaryDirectory(prefix="pybenchide-", ignore_cleanup_errors=True)
        self._files, self._number = [], 0

    def put(self, png):
        self._number += 1
        path = pathlib.Path(self._folder.name) / f"{self._number}.png"
        path.write_bytes(png)
        self._files.append(path)
        while len(self._files) > KEPT:
            self._files.pop(0).unlink(missing_ok=True)
        return str(path)

    def close(self):
        self._folder.cleanup()


def png_size(png):
    return struct.unpack(">II", png[16:24])


def scale_for(size, dots):
    """`dots` for each unit of `size`, or as many as are not too many."""
    width, height = max(size[0], 1), max(size[1], 1)
    return min(dots, SIDE / width, SIDE / height, (DOTS / (width * height)) ** 0.5)


def worth_drawing_again(size, drawn, dots):
    """Whether a picture drawn with `drawn` dots a unit looks soft at `dots`."""
    return scale_for(size, dots) > drawn * 1.05


def stamp(path):
    s = os.stat(path)
    return s.st_mtime_ns, s.st_size


def watch(ctx, again):
    """Calls again() when the file at ctx.path has changed, with ctx.lock held."""
    def look():
        while True:
            time.sleep(1)
            try:
                with ctx.lock:
                    if ctx.path is None:
                        continue
                    now = stamp(ctx.path)
                    if now != ctx.stamp:
                        ctx.stamp = now
                        again()
            except RpcError:
                return  # the tab is closing
            except FileNotFoundError:
                pass  # being replaced, or gone: what was read stays
            except Exception as e:
                traceback.print_exc()
                ctx.status(str(e), error=True)

    threading.Thread(target=look, daemon=True, name="watch").start()
