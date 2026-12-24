"""MkDocs hook: publishes the pages that sit beside the code.

Declared under `hooks:` in mkdocs.yml. All the logic is in `catalogue.py`; this
file only feeds it MkDocs' file list and hands back what it generates.
"""

import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

from mkdocs.exceptions import PluginError  # noqa: E402
from mkdocs.structure.files import File, InclusionLevel  # noqa: E402

from wiki import catalogue  # noqa: E402

_state = {}


def _root(config):
    return os.path.dirname(os.path.abspath(config.config_file_path))


def on_files(files, config):
    root = _root(config)
    groups = catalogue.load_groups(os.path.join(root, "tools", "wiki", "categories.yaml"))
    try:
        entries = catalogue.discover(root, groups)
    except catalogue.WikiError as error:
        raise PluginError(str(error)) from error

    origin = {}
    for entry in entries:
        origin[entry.uri] = entry.readme
        for path in entry.others:
            origin[entry.uri_of(path)] = path

    mapping = catalogue.guide_mapping((f.src_uri, f.inclusion.is_excluded()) for f in files)
    mapping.update(catalogue.site_map(entries))

    generated = set()
    for entry in entries:
        files.append(File.generated(config, entry.uri,
                                    content=catalogue.entry_markdown(entry, root),
                                    inclusion=InclusionLevel.NOT_IN_NAV))
        generated.add(entry.uri)
        for path in entry.others:
            with open(os.path.join(root, path), encoding="utf-8") as handle:
                files.append(File.generated(config, entry.uri_of(path), content=handle.read(),
                                            inclusion=InclusionLevel.NOT_IN_NAV))
            generated.add(entry.uri_of(path))
        for path in entry.assets:
            files.append(File.generated(config, entry.uri_of(path),
                                        abs_src_path=os.path.join(root, path),
                                        inclusion=InclusionLevel.NOT_IN_NAV))
            generated.add(entry.uri_of(path))

    for uri, (text, in_nav) in catalogue.generated_pages(entries, groups).items():
        files.append(File.generated(config, uri, content=text,
                                    inclusion=InclusionLevel.UNDEFINED if in_nav
                                    else InclusionLevel.NOT_IN_NAV))
        generated.add(uri)

    _state.update(root=root, mapping=mapping, origin=origin, generated=generated, groups=groups,
                  entries={e.uri: e for e in entries})
    return files


def on_page_markdown(markdown, page, config, files):
    uri = page.file.src_uri
    if uri in _state["generated"] and uri not in _state["origin"]:
        return markdown
    origin = _state["origin"].get(uri)
    try:
        if origin:
            text = catalogue.rewrite_links(markdown, origin, uri, _state["mapping"], _state["root"])
            entry = _state["entries"].get(uri)
            return catalogue.with_breadcrumb(entry, _state["groups"], text) if entry else text
        return catalogue.rewrite_links(markdown, f"docs/{uri}", uri, _state["mapping"],
                                       _state["root"], strict=False)
    except catalogue.WikiError as error:
        raise PluginError(str(error)) from error


def on_nav(nav, config, files):
    in_nav = {page.file.src_uri for page in nav.pages}
    guides = [f.src_uri for f in files.documentation_pages()]
    missing = catalogue.missing_from_menu(guides, in_nav, _state["generated"])
    if missing:
        raise PluginError("page without an entry in the menu (nav in mkdocs.yml): "
                          + ", ".join(f"docs/{m}" for m in missing))
    return nav
