#!/usr/bin/env python3
"""Point RELEASES.md at a new release of some clients.

    ZIPS='dist/<published-zip> ...' python3 -I scripts/release/releases_md.py v0.0.3 graal-2.05r2-GNW03081 ...

RELEASES.md has one row per client with its newest release. Update a selected
client only if the release job uploaded at least one ZIP for it. The ZIPS
manifest holds space-separated archive paths from this run. Update the
snapshot date when rows change. An older numbered release does not replace a
newer index row. With --published-assets, verify the current uploads and include
retained assets from the published release for this tag.
Does nothing if there is no RELEASES.md.
"""
import argparse
import datetime
import json
import os
import re
import subprocess
import sys
from urllib.parse import quote

BASE = 'https://github.com/squirelworks/graal-client-repro/releases'


ZIP_LABELS = (
    ('-linux.zip', 'Linux'),
    ('-windows.zip', 'Windows'),
    ('-macos-arm64.zip', 'macOS (Apple silicon)'),
    ('-macos-x86_64.zip', 'macOS (Intel)'),
    ('.zip', 'zip'),
)


def version_parts(level):
    # Current release versions have three components; older tags can have four.
    if re.fullmatch(r'[0-9]+(?:\.[0-9]+){2,3}', level):
        return tuple(map(int, level.split('.')))
    return None


def split_table_row(line):
    """Split at Markdown table separators and preserve escaped cell text."""
    cells = []
    start = 0
    for token in re.finditer(r'\\.|(\|)', line):
        if token[1]:
            cells.append(line[start:token.start()])
            start = token.end()
    cells.append(line[start:])
    return cells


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
    incoming = version_parts(level)
    out = []
    done = set()
    for line in text.split('\n'):
        if line.startswith('|'):
            cells = split_table_row(line)
            # | Client | Folder | Token | Rebuilt from | Level | Release | Download | Notes |
            if len(cells) >= 9:
                match = re.match(r'\s*\[`([^`]+)`\]\(', cells[2])
                if match and match[1] in downloads:
                    existing = version_parts(cells[5].strip())
                    if incoming is not None and existing is not None and incoming < existing:
                        out.append(line)
                        continue
                    folder = match[1]
                    cells[5] = f' {level} '
                    cells[6] = f' [{version}]({BASE}/tag/{version}) '
                    cells[7] = f' {downloads[folder]} '
                    line = '|'.join(cells)
                    done.add(folder)
        out.append(line)
    if not done:
        return text, done
    rows = '\n'.join(out)
    rows_changed = rows != text
    # the Level key names every level the table uses
    out = []
    for line in rows.split('\n'):
        if line.startswith('**Level**') and not re.search(r' ' + re.escape(level) + r'[ :]', line):
            line = line.rstrip() + f' {level}: every client released together; see its release notes.'
        out.append(line)
    text = '\n'.join(out)
    if rows_changed:
        text = re.sub(r'(snapshot taken from the GitHub releases API on )\d{4}-\d{2}-\d{2}',
                      r'\g<1>' + today, text)
    return text, done


def published_assets(repository, version, uploads):
    endpoint = f'repos/{repository}/releases'
    release = json.loads(subprocess.check_output(
        ['gh', 'api', f'{endpoint}/tags/{quote(version, safe="")}'], text=True,
    ))
    if (not isinstance(release, dict) or release.get('tag_name') != version
            or release.get('draft') is not False
            or type(release.get('id')) is not int or release['id'] <= 0):
        raise ValueError(f'Expected a published release for {version}')

    pages = json.loads(subprocess.check_output(
        ['gh', 'api', '--paginate', '--slurp', f"{endpoint}/{release['id']}/assets?per_page=100"],
        text=True,
    ))
    if not isinstance(pages, list) or not pages or any(not isinstance(page, list) for page in pages):
        raise ValueError('Invalid release asset pages')
    names = set()
    for page in pages:
        for asset in page:
            if (not isinstance(asset, dict) or not isinstance(asset.get('name'), str)
                    or not isinstance(asset.get('state'), str)):
                raise ValueError('Invalid release asset entry')
            if asset['state'] == 'uploaded' and asset['name'].endswith('.zip'):
                names.add(asset['name'])
    missing = {os.path.basename(path) for path in uploads} - names
    if missing:
        raise ValueError('Published release is missing current uploads: ' + ', '.join(sorted(missing)))
    return names


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--published-assets', action='store_true')
    parser.add_argument('version')
    parser.add_argument('folders', nargs='*')
    args = parser.parse_args()
    version, folders = args.version, args.folders
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'RELEASES.md')
    if not os.path.exists(path):
        print('no RELEASES.md; nothing to update')
        return 0
    with open(path, encoding='utf-8') as f:
        original = f.read()
    zips = os.environ.get('ZIPS', '').split()
    if not zips:
        print('ZIPS must list the ZIPs uploaded by the release job', file=sys.stderr)
        return 2
    if args.published_assets:
        repository = os.environ.get('GITHUB_REPOSITORY')
        if not repository:
            print('GITHUB_REPOSITORY is required with --published-assets', file=sys.stderr)
            return 2
        try:
            zips = published_assets(repository, version, zips)
        except (OSError, subprocess.CalledProcessError, ValueError) as error:
            print(f'Could not verify published release assets: {error}', file=sys.stderr)
            return 2
    text, done = update(original, version, folders, datetime.date.today().isoformat(), zips)
    if text != original:
        with open(path, 'w', encoding='utf-8') as f:
            f.write(text)
    missing = sorted(set(folders) - done)
    print(f'RELEASES.md: {len(done)} rows now at {version}')
    if missing:
        print('no updated row for: ' + ' '.join(missing))
    return 0


if __name__ == '__main__':
    sys.exit(main())
