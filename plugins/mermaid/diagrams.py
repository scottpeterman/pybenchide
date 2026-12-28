"""Where the diagrams of a file are."""
import re
from typing import NamedTuple

MARKDOWN = {".md", ".markdown", ".mdown", ".mkd", ".mdwn"}
# In a list or a quote, a fence has something before it on each line.
FENCE = re.compile(r"^(?P<before>[ \t>]*(?:(?:[-*+]|\d+[.)])[ \t]+)?)(?P<fence>`{3,}|~{3,})[ \t]*(?P<info>.*)$")
HEADING = re.compile(r"^ {0,3}#{1,6}[ \t]+(.+?)[ \t]*#*[ \t]*$")
MERMAID = re.compile(r"\{?\s*\.?mermaid\b", re.I)


class Diagram(NamedTuple):
    source: str
    line: int      # of the file, that its first line is; from 1
    heading: str   # the one it is under


def find(text, suffix):
    if suffix.lower() not in MARKDOWN:
        return [Diagram(text, 1, "")] if text.strip() else []
    found, heading, fence, lines = [], "", None, []
    for number, line in enumerate(text.splitlines(), 1):
        m = FENCE.match(line)
        if fence is None:
            if m and not (m["fence"][0] == "`" and "`" in m["info"]):
                fence, mermaid = m, bool(MERMAID.match(m["info"]))
                start, lines = number + 1, []
            elif h := HEADING.match(line):
                heading = re.sub(r"[*_`]", "", h[1])
        elif (m and m["fence"][0] == fence["fence"][0] and len(m["fence"]) >= len(fence["fence"])
              and not m["info"].strip()):
            if mermaid:
                found.append(Diagram("\n".join(lines) + "\n", start, heading))
            fence = None
        else:
            lines.append(without(line, fence["before"]))
    if fence is not None and mermaid:  # to the end, as Markdown has it
        found.append(Diagram("\n".join(lines) + "\n", start, heading))
    return found


def without(line, before):
    """The line without what its fence had before it."""
    at = 0
    for c in before:
        if at < len(line) and (line[at] == c or line[at] in " \t"):
            at += 1
        else:
            break
    return line[at:]


def kind(source):
    """What sort it is, by its first word: "flowchart", "sequenceDiagram"."""
    body = re.sub(r"\A\s*---[ \t]*\n.*?\n[ \t]*---[ \t]*(\n|\Z)", "", source, flags=re.S)
    for line in body.splitlines():
        line = line.strip()
        if line and not line.startswith("%%"):
            return re.split(r"[\s:;{]", line, maxsplit=1)[0]
    return "empty"
