"""Markdown to the blocks of a `document`. From MOPView, where marked did this
and a page's script the rest: GitHub's Markdown, its anchors and alerts, and
paragraphs that start "Validate:" or "Warning:" as callouts."""
import dataclasses
import html.parser
import re

from markdown_it import MarkdownIt
from markdown_it.tree import SyntaxTreeNode

CALLOUTS = [(re.compile(rf"({words})\s*:", re.I), tone) for words, tone in (
    ("validate|gate|verify", "good"),
    ("warning|caution|important", "warning"),
    ("danger|stop", "danger"),
    ("note|tip|info", "note"))]
ALERT = re.compile(r"\s*\[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\]\s*", re.I)
ALERTS = {"note": "note", "tip": "note", "important": "warning", "warning": "warning",
          "caution": "danger"}
TASK = re.compile(r"\[([ xX])\]\s+")
FRONT = re.compile(r"\A---[ \t]*\n(.*?)\n(?:---|\.\.\.)[ \t]*(?:\n|\Z)", re.S)
STYLES = {"strong": "bold", "em": "italic", "s": "strike", "b": "bold", "i": "italic",
          "code": "code", "tt": "code", "del": "strike", "strike": "strike"}


@dataclasses.dataclass
class Heading:
    level: int
    text: str
    anchor: str
    line: int  # in the file, from 1


@dataclasses.dataclass
class Page:
    blocks: list
    headings: list
    tasks: list  # what each checklist item says, by its number


def parser():
    md = MarkdownIt("commonmark", {"html": True, "linkify": True}).enable(
        ["table", "strikethrough", "linkify"])
    # Only what is written as an address: main.py and dc1.net are not.
    md.linkify.set({"fuzzy_link": False, "fuzzy_email": False})
    # Any address is let through. What is done with one is up to main.py.
    md.validateLink = lambda url: True
    return md


def plain(runs):
    return "".join(r if isinstance(r, str) else r.get("text", " " if r.get("break") else "")
                   for r in runs)


def parse(text, image, ticked=None):
    """A Page. `image` turns an address into the full path of a picture here,
    or None. `ticked` is {item number: bool}, over what the file says."""
    return _Maker(text, image, ticked or {}).page


class _Maker:
    def __init__(self, text, image, ticked):
        self.image, self.ticked = image, ticked
        self.page = Page([], [], [])
        self.used = set()
        self.skipped = 0  # lines before the Markdown
        text = text.replace("\r\n", "\n").replace("\r", "\n")
        front = FRONT.match(text)
        if front and ":" in front[1]:
            self.page.blocks.append({"type": "code", "text": front[1]})
            self.skipped = front[0].count("\n")
            text = text[front.end():]
        root = SyntaxTreeNode(parser().parse(text))
        self.page.blocks += self.blocks(root.children)

    # --- blocks ---

    def blocks(self, nodes):
        out = []
        for n in nodes:
            made = getattr(self, "do_" + n.type, None)
            got = made(n) if made else self.blocks(n.children)
            out += got if isinstance(got, list) else [got]
        return out

    def do_heading(self, n):
        runs = self.inline(n)
        text = " ".join(plain(runs).split())
        anchor = self.anchor(text)
        level = int(n.tag[1])
        self.page.headings.append(Heading(level, text, anchor, n.map[0] + 1 + self.skipped))
        return {"type": "heading", "level": level, "text": runs, "anchor": anchor}

    def anchor(self, text):
        """As GitHub makes them, so that links written for it work."""
        base = re.sub(r"[^\w\- ]", "", text.lower().strip()).replace(" ", "-") or "section"
        name, n = base, 0
        while name in self.used:
            n += 1
            name = f"{base}-{n}"
        self.used.add(name)
        return name

    def do_paragraph(self, n):
        runs = self.inline(n)
        if not runs:
            return []
        block = {"type": "paragraph", "text": runs}
        said = plain(runs).lstrip()
        for words, tone in CALLOUTS:
            if m := words.match(said):
                if isinstance(runs[0], str):  # not when it is bold already
                    first = runs[0].lstrip()
                    if len(first) >= m.end():
                        runs[:1] = [{"text": first[:m.end()], "bold": True}, first[m.end():]]
                return {"type": "quote", "tone": tone, "blocks": [block]}
        return block

    def do_blockquote(self, n):
        inside = self.blocks(n.children)
        quote = {"type": "quote", "blocks": inside}
        if inside and inside[0]["type"] == "paragraph":
            runs = inside[0]["text"]
            if isinstance(runs[0], str) and (m := ALERT.match(runs[0])):
                quote["tone"] = ALERTS[m[1].lower()]
                runs[:1] = [{"text": m[1].capitalize() + ": ", "bold": True}, runs[0][m.end():]]
        return quote

    def do_fence(self, n):
        return {"type": "code", "text": n.content.removesuffix("\n"), "language": n.info.strip()}

    do_code_block = do_fence

    def do_hr(self, n):
        return {"type": "rule"}

    def do_bullet_list(self, n):
        return {"type": "list", "ordered": False, "items": [self.item(i) for i in n.children]}

    def do_ordered_list(self, n):
        return {"type": "list", "ordered": True, "start": int(n.attrs.get("start", 1)),
                "items": [self.item(i) for i in n.children]}

    def item(self, n):
        # Numbered before what is in it, so the numbers go down the page.
        first = n.children[0] if n.children else None
        text = first.children[0].content if first and first.type == "paragraph" else ""
        task = TASK.match(text)
        if not task:
            return {"blocks": self.blocks(n.children)}
        number = len(self.page.tasks)
        self.page.tasks.append(text[task.end():])
        inside = self.blocks(n.children)
        holder = inside[0]["blocks"][0] if inside[0]["type"] == "quote" else inside[0]
        runs = holder["text"]
        if isinstance(runs[0], str):
            runs[0] = TASK.sub("", runs[0], count=1)
        return {"blocks": inside, "item": number,
                "checked": self.ticked.get(number, task[1] != " ")}

    def do_table(self, n):
        head = n.children[0].children[0].children
        body = n.children[1].children if len(n.children) > 1 else []
        align = [(re.search(r"text-align:(\w+)", str(c.attrs.get("style", ""))) or ["", ""])[1]
                 for c in head]
        return {"type": "table", "align": align, "header": [self.inline(c) for c in head],
                "rows": [[self.inline(c) for c in r.children] for r in body]}

    def do_html_block(self, n):
        runs = self.trim(self.html(n.content))
        while runs and runs[-1] == {"break": True}:
            runs.pop()
        return {"type": "paragraph", "text": runs} if runs else []

    # --- inside a line ---

    def inline(self, n):
        """The runs of a block's text."""
        out = []
        for child in n.children:
            if child.type == "inline":
                out += self.runs(child.children, {})
        return self.trim(out)

    @staticmethod
    def trim(runs):
        """Neighbours of plain text joined, and nothing empty."""
        out = []
        for r in runs:
            if isinstance(r, str) and out and isinstance(out[-1], str):
                out[-1] += r
            elif r != "":
                out.append(r)
        if all(isinstance(r, str) and not r.strip() for r in out):
            return []
        return out

    def runs(self, nodes, style):
        out, tags = [], []  # tags: HTML ones that are open, and the style before each
        for n in nodes:
            if n.type == "text":
                out.append(self.styled(n.content, style))
            elif n.type == "softbreak":
                out.append(self.styled(" ", style))
            elif n.type == "hardbreak":
                out.append({"break": True})
            elif n.type == "code_inline":
                out.append(self.styled(n.content, {**style, "code": True}))
            elif n.type == "image":
                out.append(self.picture(n.attrs.get("src", ""), n.content, style))
            elif n.type == "link":
                out += self.runs(n.children, {**style, "link": n.attrs.get("href", "")})
            elif n.type == "html_inline":
                tag = re.fullmatch(r"<(/?)([a-zA-Z]+)[^>]*>", n.content)
                name = tag[2].lower() if tag else ""
                if name in STYLES and not tag[1]:
                    tags.append((name, style))
                    style = {**style, STYLES[name]: True}
                elif name in STYLES:
                    if tags and tags[-1][0] == name:
                        style = tags.pop()[1]
                else:
                    out += self.html(n.content)
            else:
                name = STYLES.get(n.type)
                out += self.runs(n.children, {**style, name: True} if name else style)
        return out

    @staticmethod
    def styled(text, style):
        return {"text": text, **style} if style else text

    def picture(self, src, alt, style):
        path = self.image(src)
        if path:
            return {"image": path, "text": alt or "picture"}
        # One that is somewhere else is a link to it.
        return {"text": f"[{alt or 'picture'}]", "link": src, **style} if src else alt

    def html(self, text):
        reader = _Html(self)
        reader.feed(text)
        reader.close()
        return reader.runs


class _Html(html.parser.HTMLParser):
    """What HTML in Markdown is mostly there for: a line break in a table, a
    picture with a width, a centred title. The rest of the tags are dropped,
    and what is between them is kept."""

    def __init__(self, maker):
        super().__init__(convert_charrefs=True)
        self.maker, self.runs = maker, []
        self.style = []  # (tag, {...})
        self.hidden = None

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if tag in ("script", "style"):
            self.hidden = tag
        elif tag == "br":
            self.runs.append({"break": True})
        elif tag == "img":
            self.runs.append(self.maker.picture(attrs.get("src") or "", attrs.get("alt") or "", self.now()))
        elif tag == "a" and attrs.get("href"):
            self.style.append((tag, {"link": attrs["href"]}))
        elif tag in STYLES or re.fullmatch(r"h[1-6]", tag):
            self.style.append((tag, {STYLES.get(tag, "bold"): True}))

    def handle_endtag(self, tag):
        if tag == self.hidden:
            self.hidden = None
        for i in range(len(self.style) - 1, -1, -1):
            if self.style[i][0] == tag:
                del self.style[i:]
                break
        if re.fullmatch(r"h[1-6]|p|div|li|tr|summary", tag) and self.runs and self.runs[-1] != {"break": True}:
            self.runs.append({"break": True})

    def handle_data(self, data):
        if not self.hidden and data:
            self.runs.append(self.maker.styled(re.sub(r"\s+", " ", data), self.now()))

    def now(self):
        return {k: v for _, s in self.style for k, v in s.items()}
