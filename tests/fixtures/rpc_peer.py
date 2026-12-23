"""A JSON-RPC peer that misbehaves on request, for tests/test_jsonrpc.cpp.

    rpc_peer.py [normal | refuse | die-at-start | deaf]

Standard library only. The plugin tests will need the same bad manners.
"""
import json
import sys
import time

mode = sys.argv[1] if len(sys.argv) > 1 else "normal"
stdin, stdout = sys.stdin.buffer, sys.stdout.buffer


def send(message, cut=None):
    body = json.dumps({"jsonrpc": "2.0", **message}).encode()
    stdout.write((b"Content-Length: %d\r\n\r\n" % len(body)) + body[:cut])
    stdout.flush()


def receive():
    length = 0
    while True:
        line = stdin.readline()
        if not line:
            return None
        if line == b"\r\n":
            return json.loads(stdin.read(length))
        name, _, value = line.partition(b":")
        if name.lower() == b"content-length":
            length = int(value)


if mode == "die-at-start":
    print("no driver here", file=sys.stderr)
    sys.exit(3)

held = None  # the request "wait" keeps until it is cancelled
while (msg := receive()) is not None:
    method, ident, params = msg.get("method"), msg.get("id"), msg.get("params") or {}
    if method == "initialize":
        if mode == "refuse":
            send({"id": ident, "error": {"code": 1, "message": "protocol 9 only"}})
        else:
            send({"id": ident, "result": {"echo": params}})
    elif method == "shutdown":
        if mode != "deaf":
            send({"id": ident, "result": None})
    elif method == "exit":
        if mode != "deaf":
            sys.exit(0)
    elif method == "echo":
        send({"id": ident, "result": params})
    elif method == "wait":
        held = ident
    elif method == "$/cancelRequest":
        if params.get("id") == held:
            send({"id": held, "error": {"code": -32800, "message": "cancelled"}})
        else:
            send({"method": "stray-cancel", "params": params})
    elif method == "ask":  # asks the app something, under a string id
        send({"id": "q1", "method": params["method"], "params": {"text": "sure?"}})
    elif method is None and ident == "q1":  # and reports the answer it got
        send({"method": "answered", "params": msg})
    elif method == "die-mid-message":
        send({"id": ident, "result": "x" * 100}, cut=20)
        sys.exit(4)
    elif method == "flood":
        for i in range(params["count"]):
            send({"method": "line", "params": {"i": i, "text": "x" * 200}})
        send({"id": ident, "result": params["count"]})

if mode == "deaf":
    time.sleep(60)  # stdin closing does not move it either
