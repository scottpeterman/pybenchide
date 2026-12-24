"""JSON-RPC 2.0 over two byte streams, with Content-Length framing.

Used by both ends: the plugin's side (the package itself) and the pretend
app in pybenchide_plugin.testing.
"""
import json
import os
import sys
import threading

CANCELLED = -32800
NOT_FOUND = -32601
FAILED = -32000


class RpcError(Exception):
    """The other side answered a request with an error."""

    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


class Wire:
    def __init__(self, reader, writer):
        self._reader = reader
        self._writer = writer
        self._write_lock = threading.Lock()

    def send(self, message):
        # allow_nan=False: NaN is not JSON, and Qt's parser would refuse the
        # whole message. Better to fail here, in the code that sent it.
        body = json.dumps({"jsonrpc": "2.0", **message}, allow_nan=False,
                          separators=(",", ":")).encode("utf-8")
        with self._write_lock:
            self._writer.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
            self._writer.flush()

    def receive(self):
        """The next message, or None when the stream has ended."""
        length = None
        while True:
            line = self._reader.readline()
            if not line:
                return None
            if line in (b"\r\n", b"\n"):
                if length is None:
                    raise ValueError("a message without Content-Length")
                body = self._reader.read(length)
                return json.loads(body) if len(body) == length else None
            name, _, value = line.partition(b":")
            if name.strip().lower() == b"content-length":
                length = int(value)


_claimed = None


def claim_stdio():
    """Takes stdin and stdout for the protocol, and returns the Wire on them.

    Done on the file descriptors, not only on sys.stdout: a C library, or a
    child process (an ssh ProxyCommand, say), writes to descriptor 1 whatever
    sys.stdout is, and would read the protocol from descriptor 0. Afterwards 1
    is stderr, which pybenchide logs, and 0 is empty.
    """
    global _claimed
    if _claimed is None:
        sys.stdout.flush()
        fd_in, fd_out = os.dup(0), os.dup(1)
        if os.name == "nt":
            import msvcrt
            msvcrt.setmode(fd_in, os.O_BINARY)
            msvcrt.setmode(fd_out, os.O_BINARY)
        null = os.open(os.devnull, os.O_RDONLY)
        os.dup2(null, 0)
        os.close(null)
        os.dup2(2, 1)
        sys.stdout.reconfigure(line_buffering=True)
        _claimed = Wire(os.fdopen(fd_in, "rb"), os.fdopen(fd_out, "wb"))
    return _claimed
