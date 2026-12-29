#!/usr/bin/env python3
"""Build every app under apps/ into a signed package.

usage: build-all-apps.py <sdk_or_build_dir> <out_dir> [--throwaway-key] [--also <dir>]...

Each apps/<id>/ (src/*.c, i18n/ when it has one, libs.txt with the SDK's
libraries it uses, one a line) is checked against release-please-apps-config.json (it must
have an entry, component app-<id>, and manifest.json's version must equal
version.txt) and must have its page, docs/apps/<ID>.md; its src/*.c are built with build-app.py for the manifest's "api", and manifest.json,
app.elf and icon.png are packed into <out_dir>/<id>.aeapp, signed with
AETHER_APP_KEY. --throwaway-key signs with a fresh key instead, for checks
that only need the packages to build. --also adds a directory laid out the
same way that is not released (test/apps/probe in CI).
"""
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/apps'))
import aeapp  # noqa: E402


def build_one(sdk, src, out_dir, secret, released):
    manifest = json.loads((src / 'manifest.json').read_text())
    app = manifest.get('id')
    if app != src.name:
        sys.exit(f'{src}: manifest id {app!r} is not the directory name')
    if released:
        version = (src / 'version.txt').read_text().strip()
        if manifest.get('version') != version:
            sys.exit(f'{src}: manifest version {manifest.get("version")} is not version.txt\'s {version}')
    sources = sorted((src / 'src').glob('*.c')) if (src / 'src').is_dir() else sorted(src.glob('*.c'))
    work = out_dir / 'work' / app
    work.mkdir(parents=True, exist_ok=True)
    i18n = ['--i18n', str(src / 'i18n')] if (src / 'i18n').is_dir() else []
    libs = [a for name in ((src / 'libs.txt').read_text().split() if (src / 'libs.txt').is_file() else [])
            for a in ('--lib', name)]
    if 'api' not in manifest:
        sys.exit(f'{src}: manifest has no "api"')
    subprocess.run([sys.executable, str(ROOT / 'tools/apps/build-app.py'), str(sdk), str(work / 'app.elf'),
                    *map(str, sources), *i18n, *libs, '--api', manifest['api']], check=True)
    aeapp.check_category(manifest, src / 'manifest.json')
    entries = [('manifest.json', (src / 'manifest.json').read_bytes()), ('app.elf', (work / 'app.elf').read_bytes())]
    if (src / 'icon.png').is_file():
        entries.append(('icon.png', (src / 'icon.png').read_bytes()))
    pkg = out_dir / f'{app}.aeapp'
    pkg.write_bytes(aeapp.build(entries, secret))
    print(f'{pkg}: {pkg.stat().st_size} bytes')


def main():
    args = sys.argv[1:]
    throwaway = '--throwaway-key' in args
    args = [a for a in args if a != '--throwaway-key']
    also = [Path(args[i + 1]) for i, a in enumerate(args) if a == '--also']
    args = [a for i, a in enumerate(args) if a != '--also' and (i == 0 or args[i - 1] != '--also')]
    if len(args) != 2:
        sys.exit(__doc__)
    sdk, out_dir = Path(args[0]).resolve(), Path(args[1]).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    secret = os.urandom(32) if throwaway else aeapp.read_secret(None)
    config = json.loads((ROOT / 'release-please-apps-config.json').read_text())['packages']
    apps = sorted(p.parent for p in (ROOT / 'apps').glob('*/manifest.json'))
    for src in apps:
        entry = config.get(f'apps/{src.name}')
        if not entry or entry.get('component') != f'app-{src.name}':
            sys.exit(f'{src}: no "apps/{src.name}" package with component "app-{src.name}" in '
                     'release-please-apps-config.json')
        page = ROOT / 'docs/apps' / f'{src.name.upper()}.md'
        if not page.is_file():
            sys.exit(f'{src}: no {page.relative_to(ROOT)}, the app\'s page (docs/APPS-SDK.md §7)')
        build_one(sdk, src, out_dir, secret, True)
    for src in also:
        build_one(sdk, src.resolve(), out_dir, secret, False)
    print(f'{len(apps) + len(also)} packages, key {aeapp.secret_to_public(secret).hex()}')


if __name__ == '__main__':
    main()
