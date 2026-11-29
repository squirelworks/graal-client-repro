#!/usr/bin/env python3
"""Point RELEASES.md at a new release of some clients.

    ZIPS='dist/<published-zip> ...' python3 -I scripts/release/releases_md.py v0.0.3 graal-2.05r2-GNW03081 ...

RELEASES.md has one row per client with its newest release. Update a selected
client only if the release job uploaded at least one ZIP for it. The ZIPS
manifest holds space-separated archive paths from this run. Update the
snapshot date when rows change. Does nothing if there is no RELEASES.md.
"""
import datetime
import os
import re
import sys

BASE = 'https://github.com/squirelworks/graal-client-repro/releases'


ZIP_LABELS = (
    ('-linux.zip', 'Linux'),
    ('-windows.zip', 'Windows'),
    ('-macos-arm64.zip', 'macOS (Apple silicon)'),
    ('-macos-x86_64.zip', 'macOS (Intel)'),
    ('.zip', 'zip'),
)


def update(text, version, folders, today, zips):
    names = {os.path.basename(zip_path) for zip_path in zips}
    downloads = {}
    for folder in folders:
        prefix = f'{folder}-{version}'
        links = [
            f'[{label}]({BASE}/download/{version}/{prefix}{suffix})'
            for suffix, label in ZIP_LABELS if prefix + suffix in names
        ]
        if links:
            downloads[folder] = ' · '.join(links)
    level = version[1:] if version.startswith('v') else version
    out = []
    done = set()
    for line in text.split('\n'):
        for f, links in downloads.items():
            if line.startswith('|') and f'[`{f}`]' in line:
                cells = line.split('|')
                # | Client | Folder | Token | Rebuilt from | Level | Release | Download | Notes |
                if len(cells) >= 9:
                    cells[5] = f' {level} '
                    cells[6] = f' [{version}]({BASE}/tag/{version}) '
                    cells[7] = f' {links} '
                    line = '|'.join(cells)
                    done.add(f)
                break
        out.append(line)
    if not done:
        return text, done
    text = '\n'.join(out)
    # the Level key names every level the table uses
    out = []
    for line in text.split('\n'):
        if line.startswith('**Level**') and not re.search(r' ' + re.escape(level) + r'[ :]', line):
            line = line.rstrip() + f' {level}: every client released together; see its release notes.'
        out.append(line)
    text = '\n'.join(out)
    text = re.sub(r'(snapshot taken from the GitHub releases API on )\d{4}-\d{2}-\d{2}',
                  r'\g<1>' + today, text)
    return text, done


def main():
    version, folders = sys.argv[1], sys.argv[2:]
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'RELEASES.md')
    if not os.path.exists(path):
        print('no RELEASES.md; nothing to update')
        return 0
    with open(path, encoding='utf-8') as f:
        text = f.read()
    zips = os.environ.get('ZIPS', '').split()
    if not zips:
        print('ZIPS must list the ZIPs uploaded by the release job', file=sys.stderr)
        return 2
    text, done = update(text, version, folders, datetime.date.today().isoformat(), zips)
    if done:
        with open(path, 'w', encoding='utf-8') as f:
            f.write(text)
    missing = sorted(set(folders) - done)
    print(f'RELEASES.md: {len(done)} rows now at {version}')
    if missing:
        print('no updated row for: ' + ' '.join(missing))
    return 0


if __name__ == '__main__':
    sys.exit(main())
