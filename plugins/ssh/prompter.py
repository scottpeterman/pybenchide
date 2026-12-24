"""Questions asked in the terminal, as ssh does, and text that is safe to show there."""
import queue

from connection import Closed


def clean(text):
    """A server's words without anything the terminal would act on."""
    return "".join(c for c in text if c == "\n" or c.isprintable())


class Prompter:
    """Reads a line typed in the terminal."""

    def __init__(self, term):
        self._term = term
        self._keys = queue.SimpleQueue()
        self.active = False

    def feed(self, data):
        self._keys.put(data)

    def ask(self, prompt, echo, given_up):
        self._term.write(prompt)
        self.active = True
        line = bytearray()
        try:
            while True:
                try:
                    data = self._keys.get(timeout=0.2)
                except queue.Empty:
                    if given_up():
                        raise Closed() from None
                    continue
                for i, b in enumerate(data):
                    if b in (10, 13):
                        self._term.write("\r\n")
                        rest = data[i + 1:].lstrip(b"\n")
                        if rest:  # a paste with the next answer in it
                            self._keys.put(rest)
                        return line.decode("utf-8", "replace")
                    if b in (3, 4):  # Ctrl+C, Ctrl+D
                        self._term.write("^C\r\n")
                        raise Closed()
                    if b in (8, 127):
                        if line:
                            while line and line[-1] & 0xC0 == 0x80:
                                line.pop()
                            line.pop()
                            if echo:
                                self._term.write("\b \b")
                    elif b == 21:  # Ctrl+U
                        if echo:
                            self._term.write("\b \b" * len(line.decode("utf-8", "replace")))
                        line.clear()
                    elif b >= 32:
                        line.append(b)
                        if echo:
                            self._term.write(bytes([b]))
        finally:
            self.active = False
