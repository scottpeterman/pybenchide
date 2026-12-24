"""python -m pybenchide_plugin path/to/main.py: how pybenchide starts one."""
import os
import runpy
import sys

from . import _wire


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: python -m pybenchide_plugin main.py")
    path = os.path.abspath(sys.argv[1])
    # Before the plugin's first import, which may print.
    _wire.claim_stdio()
    # -m put the working directory (the plugin's data) first on the path. The
    # plugin's own folder belongs there, as if it had been run by itself.
    sys.path[0] = os.path.dirname(path)
    sys.argv = [path]
    runpy.run_path(path, run_name="__main__")
    sys.exit("the plugin ended: is plugin.run() missing at the end of main.py?")


main()
