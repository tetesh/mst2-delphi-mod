#!/usr/bin/env python3
"""Check the tracked source inventory and local Markdown links."""

import hashlib
import html
import json
from pathlib import Path
import re
import subprocess
import unicodedata
from urllib.parse import unquote, urlsplit


ROOT = Path(__file__).resolve().parents[1]
MANIFEST = 'SOURCE_MANIFEST.json'
INLINE_LINK = re.compile(r'\]\((<[^>\n]+>|[^\s()<>]+)')
HEADING = re.compile(r'^#{1,6}\s+(.+)$', re.MULTILINE)
EXPLICIT_ANCHOR = re.compile(r'<a\s+(?:id|name)="([^"]+)"')


def anchors(markdown):
    result = set(EXPLICIT_ANCHOR.findall(markdown))
    counts = {}
    for heading in HEADING.findall(markdown):
        heading = html.unescape(heading.strip()).lower()
        slug = ''.join(char for char in heading
                       if char in ' -_' or unicodedata.category(char)[0] in 'LNM').replace(' ', '-')
        count = counts.get(slug, 0)
        counts[slug] = count + 1
        result.add(f'{slug}-{count}' if count else slug)
    return result


def check_links(markdown_files, tracked):
    errors = []
    known_anchors = {path: anchors(body) for path, body in markdown_files.items()}
    for path, markdown in markdown_files.items():
        for number, line in enumerate(markdown.splitlines(), 1):
            for match in INLINE_LINK.finditer(line):
                href = match[1].removeprefix('<').removesuffix('>')
                target = urlsplit(href)
                if target.scheme or target.netloc:
                    continue
                destination = (ROOT / path).parent / unquote(target.path) if target.path else ROOT / path
                destination = destination.resolve()
                if not destination.is_relative_to(ROOT):
                    errors.append(f'{path}:{number}: local link leaves the source tree: {href}')
                    continue
                relative = destination.relative_to(ROOT).as_posix()
                tracked_directory = destination.is_dir() and any(
                    item.startswith(relative + '/') for item in tracked)
                if relative not in tracked and not tracked_directory:
                    errors.append(f'{path}:{number}: missing local link: {href}')
                elif target.fragment and relative in known_anchors:
                    if unquote(target.fragment) not in known_anchors[relative]:
                        errors.append(f'{path}:{number}: missing heading or anchor: {href}')
    return errors


def check_source_tree():
    tracked = set(subprocess.check_output(['git', 'ls-files', '-z'], cwd=ROOT, text=True).split('\0')) - {''}
    if MANIFEST not in tracked:
        return [f'{MANIFEST} is missing from the Git index']
    inventory = json.loads((ROOT / MANIFEST).read_text(encoding='utf-8'))['files']
    expected = tracked - {MANIFEST}
    errors = [f'{path}: missing from source inventory' for path in sorted(expected - inventory.keys())]
    errors.extend(f'{path}: inventoried but not tracked' for path in sorted(inventory.keys() - expected))
    markdown_files = {}
    for path in sorted(tracked & inventory.keys()):
        source = ROOT / path
        if source.is_symlink() or not source.is_file() or not source.resolve().is_relative_to(ROOT):
            errors.append(f'{path}: expected a regular file in the source tree')
            continue
        data = source.read_bytes()
        if inventory[path] != {'sha256': hashlib.sha256(data).hexdigest(), 'bytes': len(data)}:
            errors.append(f'{path}: SHA-256 or size differs from the source inventory')
        if source.suffix == '.md':
            markdown_files[path] = data.decode('utf-8')
    errors.extend(check_links(markdown_files, tracked))
    return errors


if __name__ == '__main__':
    problems = check_source_tree()
    if problems:
        raise SystemExit('\n'.join(problems))
    print('Source inventory and local Markdown links verified.')
