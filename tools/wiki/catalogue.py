"""Reads the pages beside the code and builds the catalogue of the wiki.

Pure Python, no MkDocs import: `hook.py` is the thin MkDocs side and the tests
call these functions directly.

A page is the README.md of a folder that holds a `duneos.yaml` (an app or, under
apps/system/bin/, a command) or of a folder directly under sdk/ (a library). Its
one-line description is the first sentence of the README, written once on the
page. Its group is "Commands" for a command, else the `category` the app's
manifest already declares for the launcher, else "Other".
"""

import posixpath
import re
from dataclasses import dataclass, field
from pathlib import Path

import yaml

REPO_URL = "https://github.com/NaejEL/DuneOS"
BRANCH = "main"
COMMANDS_DIR = "apps/system/bin"
LETTER_THRESHOLD = 60
IMAGE_SUFFIXES = {".png", ".jpg", ".jpeg", ".gif", ".svg", ".webp"}

LANDING_URI = "apps/index.md"
LIBRARIES_URI = "sdk-libraries/index.md"

SEARCH_OFF = "---\nsearch:\n  exclude: true\n---\n\n"


class WikiError(Exception):
    pass


@dataclass
class Entry:
    name: str
    kind: str
    folder: str
    readme: str
    group: str
    sentence: str
    others: list = field(default_factory=list)
    assets: list = field(default_factory=list)

    @property
    def uri(self):
        base = "sdk-libraries" if self.kind == "library" else "apps"
        return f"{base}/{self.name}/index.md"

    def uri_of(self, repo_path):
        return f"{posixpath.dirname(self.uri)}/{posixpath.relpath(repo_path, self.folder)}"


def category_uri(group):
    return f"categories/{group}.md"


def load_groups(path):
    return yaml.safe_load(Path(path).read_text(encoding="utf-8"))


_LINK = re.compile(r"!?\[([^\]]*)\]\([^)]*\)")
_BLOCK_START = re.compile(r"^(```|~~~|\||[-*+]\s|>|#|\d+\.\s|!|<|\[[^\]]*\]:)")


def first_sentence(text):
    """The first sentence of the first paragraph after the title, or None."""
    lines = text.splitlines()
    i = 0
    while i < len(lines) and not lines[i].strip():
        i += 1
    if i >= len(lines) or not re.match(r"#\s+\S", lines[i]):
        return None
    i += 1
    while i < len(lines) and not lines[i].strip():
        i += 1
    if i >= len(lines) or _BLOCK_START.match(lines[i].lstrip()):
        return None
    paragraph = []
    while i < len(lines) and lines[i].strip():
        paragraph.append(lines[i].strip())
        i += 1
    flat = _LINK.sub(r"\1", " ".join(paragraph))
    match = re.match(r"(.+?[.!?])(?:\s|$)", flat)
    return (match.group(1) if match else flat).strip() or None


def _manifest_category(folder, groups):
    try:
        data = yaml.safe_load((folder / "duneos.yaml").read_text(encoding="utf-8")) or {}
    except (OSError, yaml.YAMLError):
        return "other"
    value = data.get("category") if isinstance(data, dict) else None
    if isinstance(value, str) and value in groups and value not in ("commands", "other"):
        return value
    return "other"


def _siblings(folder, root):
    """The other pages of a folder, and the images that any of its pages shows."""
    others = [p.relative_to(root).as_posix() for p in sorted(folder.rglob("*.md"))
              if p.name != "README.md"]
    shown = set()
    for page in [folder / "README.md"] + [root / o for o in others]:
        for target in re.findall(r"!\[[^\]]*\]\(([^)\s#]+)", page.read_text(encoding="utf-8")):
            image = (page.parent / target)
            if image.suffix.lower() in IMAGE_SUFFIXES and image.is_file() \
                    and folder.resolve() in image.resolve().parents:
                shown.add(image.resolve().relative_to(root.resolve()).as_posix())
    return others, sorted(shown)


def _entry(root, folder, kind, group, sentence_text):
    readme = folder / "README.md"
    rel = readme.relative_to(root).as_posix()
    sentence = first_sentence(sentence_text)
    if not sentence:
        raise WikiError(f"{rel}: no first sentence; the page must open with a title "
                        "and a paragraph that says what it is for")
    others, assets = _siblings(folder, root)
    return Entry(folder.name, kind, folder.relative_to(root).as_posix(), rel, group,
                 sentence, others, assets)


def discover(root, groups):
    """Every page of the catalogue, apps and commands first, then libraries."""
    root = Path(root)
    entries, seen = [], {}
    for manifest in sorted((root / "apps").rglob("duneos.yaml")):
        folder = manifest.parent
        if not (folder / "README.md").is_file():
            continue
        rel = folder.relative_to(root).as_posix()
        if posixpath.dirname(rel) == COMMANDS_DIR:
            kind, group = "command", "commands"
        else:
            kind, group = "app", _manifest_category(folder, groups)
        entry = _entry(root, folder, kind, group, (folder / "README.md").read_text(encoding="utf-8"))
        if entry.name in seen:
            raise WikiError(f"two pages are named {entry.name!r}: "
                            f"{seen[entry.name].readme} and {entry.readme}")
        seen[entry.name] = entry
        entries.append(entry)
    for readme in sorted((root / "sdk").glob("*/README.md")):
        entries.append(_entry(root, readme.parent, "library", None,
                              readme.read_text(encoding="utf-8")))
    return entries


def _letter(name):
    first = name[:1].upper()
    return first if first.isalpha() else "0-9"


def _line(entry, prefix):
    return f"- [{entry.name}]({prefix}{entry.uri}) — {entry.sentence}"


def landing_page(entries, groups):
    count = {}
    for e in entries:
        if e.kind != "library":
            count[e.group] = count.get(e.group, 0) + 1
    out = [SEARCH_OFF + "# Apps and commands\n",
           "Everything that ships with DuneOS or that you can add. "
           "Pick a group.\n"]
    for slug, info in groups.items():
        n = count.get(slug, 0)
        if not n:
            continue
        noun = info["noun"] if n == 1 else info["plural"]
        out.append(f"- [**{info['title']}**](../{category_uri(slug)}) — "
                   f"{info['sentence']} ({n} {noun})")
    return "\n".join(out) + "\n"


def category_page(slug, entries, groups):
    info = groups[slug]
    members = sorted((e for e in entries if e.kind != "library" and e.group == slug),
                     key=lambda e: e.name.lower())
    out = [SEARCH_OFF + f"# {info['title']}\n", f"{info['sentence']}\n"]
    prefix = "../"
    if len(members) <= LETTER_THRESHOLD:
        out += [_line(e, prefix) for e in members]
    else:
        letters = {}
        for e in members:
            letters.setdefault(_letter(e.name), []).append(e)
        out.append(" ".join(f"[{k}](#{k.lower()})" for k in letters) + "\n")
        for key, group in letters.items():
            out.append(f"\n## {key}\n")
            out += [_line(e, prefix) for e in group]
    return "\n".join(out) + "\n"


def libraries_page(entries):
    libs = sorted((e for e in entries if e.kind == "library"), key=lambda e: e.name)
    out = [SEARCH_OFF + "# SDK libraries\n",
           "The libraries an app links with, one page each.\n"]
    out += [f"- [{e.name}]({e.name}/index.md) — {e.sentence}" for e in libs]
    return "\n".join(out) + "\n"


def breadcrumb(entry, groups):
    if entry.kind == "library":
        return "[SDK libraries](../index.md)\n\n"
    info = groups[entry.group]
    return (f"[Apps and commands](../index.md) › "
            f"[{info['title']}](../../{category_uri(entry.group)})\n\n")


def entry_markdown(entry, root):
    return (Path(root) / entry.readme).read_text(encoding="utf-8")


def with_breadcrumb(entry, groups, text):
    """The page of an entry, once its links are rewritten: the breadcrumb is already
    written for the site, so it must not go through `rewrite_links`. It goes under
    the title, because MkDocs names a page after its first line when that is a heading."""
    heading = re.match(r"(\s*#\s+[^\n]*\n)", text)
    if not heading:
        return breadcrumb(entry, groups) + text
    return heading.group(1) + "\n" + breadcrumb(entry, groups) + text[heading.end():].lstrip("\n")


def guide_mapping(files):
    """repo path -> src_uri for the guides of docs/ that the site publishes.

    `files` is (src_uri, excluded) pairs: a link to an excluded file (the ADRs) must
    fall through to its GitHub address, not to a page the site does not have.
    """
    return {f"docs/{uri}": uri for uri, excluded in files if not excluded}


def generated_pages(entries, groups):
    """src_uri -> (markdown, in_nav) for the pages that no file carries."""
    pages = {LANDING_URI: (landing_page(entries, groups), True),
             LIBRARIES_URI: (libraries_page(entries), True)}
    for slug in groups:
        if any(e.kind != "library" and e.group == slug for e in entries):
            pages[category_uri(slug)] = (category_page(slug, entries, groups), False)
    return pages


def site_map(entries):
    """repo path -> src_uri for every file a catalogue page publishes."""
    out = {}
    for e in entries:
        out[e.readme] = e.uri
        for path in e.others + e.assets:
            out[path] = e.uri_of(path)
    return out


_SCHEME = re.compile(r"^[A-Za-z][A-Za-z0-9+.-]*:")
_INLINE = re.compile(r"(!?\[[^\]]*\]\()([^)\s]+)((?:\s+\"[^\"]*\")?\))")
_CODE = re.compile(r"`[^`]*`")
_REFERENCE = re.compile(r"^(\[[^\]]+\]:\s*)(\S+)")


def _target(link, origin, page_uri, mapping, root, strict):
    if not link or link.startswith(("#", "/")) or _SCHEME.match(link):
        return link
    path, hash_, fragment = link.partition("#")
    resolved = posixpath.normpath(posixpath.join(posixpath.dirname(origin), path))
    if resolved.startswith(".."):
        raise WikiError(f"{origin}: link {link!r} leaves the repository")
    if resolved in mapping:
        new = posixpath.relpath(mapping[resolved], posixpath.dirname(page_uri))
        return new + hash_ + fragment
    target = Path(root) / resolved
    if not target.exists():
        if strict:
            raise WikiError(f"{origin}: dead link {link!r} (no {resolved})")
        return link
    kind = "tree" if target.is_dir() else "blob"
    return f"{REPO_URL}/{kind}/{BRANCH}/{resolved}{hash_}{fragment}"


def rewrite_links(text, origin, page_uri, mapping, root, strict=True):
    """Turns the relative links of a page written for GitHub into links of the site.

    A link to a page of the wiki becomes the relative link to it; a link to any
    other file of the repository becomes its GitHub address. With `strict`, a
    link to a file that does not exist is an error naming `origin`.
    """
    def inline(m):
        return m.group(1) + _target(m.group(2), origin, page_uri, mapping, root, strict) + m.group(3)

    out, fenced = [], False
    for line in text.split("\n"):
        if line.lstrip().startswith(("```", "~~~")):
            fenced = not fenced
            out.append(line)
            continue
        if fenced:
            out.append(line)
            continue
        spans = []

        def mask(m):
            spans.append(m.group(0))
            return f"\x00{len(spans) - 1}\x00"

        line = _INLINE.sub(inline, _CODE.sub(mask, line))
        line = re.sub("\x00(\\d+)\x00", lambda m: spans[int(m.group(1))], line)
        ref = _REFERENCE.match(line)
        if ref:
            line = ref.group(1) + _target(ref.group(2), origin, page_uri, mapping, root, strict) \
                + line[ref.end():]
        out.append(line)
    return "\n".join(out)


def missing_from_menu(page_uris, in_nav, generated):
    """The guides that exist in docs/ and have no entry in the menu."""
    return sorted(u for u in page_uris if u not in in_nav and u not in generated)
