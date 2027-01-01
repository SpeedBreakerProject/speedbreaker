#!/usr/bin/env python3
"""The update list of a release, from the very files about to be uploaded.

    python3 -I scripts/release/make_update_list.py mw|carbon <tag> <commit> <folder> [--test-key=<hex>]

Writes <folder>/<prefix>-update.json (never over one that is there): for each
download in the folder its size, its SHA-256 and the size of what is in it.
The game installs an update only if this list names it and its signature
(<prefix>-update.json.sig, made next, with a key that is never on GitHub) is
right: runtime/update/update_list.h. Refuses a folder whose downloads don't
all have a .sha256 that says the same, whose program isn't there with its
source (third-party-source), or whose names (or a SteamOS package's VERSION
file) don't fit the tag.

The programs that install updates must also trust the keys in
runtime/update/keys.inc, or they could never install the version after this
one: a build for tests, which trusts its own key only, is refused here.
--test-key=<public key>: a list for tests, of builds that trust that key.
"""
import hashlib
import json
import pathlib
import plistlib
import re
import subprocess
import sys
import tarfile
import tempfile
import zipfile

GAMES = {'mw': ('SpeedBreaker', 'SpeedBreakerProject/speedbreaker'), 'carbon': ('SpeedBreaker-Carbon', 'SpeedBreakerProject/speedbreaker-carbon')}


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def dmg(path, program):
    """What a Mac's disc image holds (mounted read-only, out of sight) and the oldest macOS it runs on."""
    with tempfile.TemporaryDirectory() as t:
        mount = pathlib.Path(t) / 'mount'
        mount.mkdir()
        subprocess.run(['hdiutil', 'attach', '-readonly', '-nobrowse', '-noautoopen', '-mountpoint', mount, path], check=True, capture_output=True)
        try:
            apps = [p for p in mount.iterdir() if p.suffix == '.app']
            if len(apps) != 1:
                sys.exit(f'{path.name}: {len(apps)} apps in it')
            size = sum(p.stat().st_size for p in apps[0].rglob('*') if p.is_file() and not p.is_symlink())
            info = plistlib.loads((apps[0] / 'Contents/Info.plist').read_bytes())
            program((apps[0] / 'Contents/MacOS' / info['CFBundleExecutable']).read_bytes())
            return size, info['LSMinimumSystemVersion']
        finally:
            subprocess.run(['hdiutil', 'detach', mount], check=True, capture_output=True)


def unpacked(path, program, said):
    """The size of what is in a download, and the oldest macOS. program(bytes) gets the program in it that installs updates, said(text) its VERSION file (SteamOS)."""
    if path.name.endswith('.tar.xz'):
        size = 0
        with tarfile.open(path) as t:
            for m in t:
                size += m.size if m.isfile() else 0
                if m.name.endswith('/lib/SpeedBreaker'):
                    program(t.extractfile(m).read())
                if m.name.endswith('/VERSION') and m.name.count('/') == 1:
                    said(t.extractfile(m).read().decode())
        return size, None
    if path.suffix in ('.zip', '.ipa', '.apk'):
        with zipfile.ZipFile(path) as z:
            if path.suffix == '.zip':
                for name in z.namelist():
                    if name.endswith('.exe'):
                        program(z.read(name))
            return sum(i.file_size for i in z.infolist()), None
    return dmg(path, program)


def main():
    test = [a.removeprefix('--test-key=') for a in sys.argv if a.startswith('--test-key=')]
    sys.argv = [a for a in sys.argv if not a.startswith('--test-key=')]
    if len(sys.argv) != 5 or sys.argv[1] not in GAMES:
        sys.exit(__doc__)
    game, tag, commit, folder = sys.argv[1], sys.argv[2], sys.argv[3], pathlib.Path(sys.argv[4])
    prefix, repo = GAMES[game]
    m = re.fullmatch(r'v(\d+\.\d+\.\d+)(-windows-beta\.[1-9]\d*)?', tag)
    if not m or not re.fullmatch(r'[0-9a-f]{40}', commit):
        sys.exit('a tag like v0.2.13 or v0.2.13-windows-beta.16, and a whole commit')
    version, beta = m[1], bool(m[2])
    downloads = {
        f'{prefix}-{version}-windows-x64-beta.zip': ('windows', 'x86_64'),
    } if beta else {
        f'{prefix}-macos.dmg': ('macos', 'arm64'),
        f'{prefix}-steamos-x86_64.tar.xz': ('steamos', 'x86_64'),
        f'{prefix}-steamos-arm64.tar.xz': ('steamos', 'arm64'),
        f'{prefix}-{version}-ios.ipa': ('ios', 'arm64'),
        f'{prefix}-{version}-windows-x64.zip': ('windows', 'x86_64'),
        f'{prefix}-android-arm64.apk': ('android', 'arm64'),
    }
    out = folder / f'{prefix}-update.json'
    if out.exists():
        sys.exit(f'{out} is there already')
    source = f'{prefix}-{version}-{"windows-" if beta else ""}third-party-source.tar.xz'
    here = {p.name for p in folder.iterdir()}
    if source not in here:
        sys.exit(f'no {source}: no release without its source')
    strangers = {n for n in here if not n.endswith('.sha256')} - set(downloads) - {source}
    if strangers:
        sys.exit(f'not files of {tag}: {", ".join(sorted(strangers))}')
    inc = (pathlib.Path(__file__).parents[2] / 'runtime/update/keys.inc').read_text()
    keys = test or re.findall(r'^SB_UPDATE_KEY\("([0-9a-f]{64})"\)$', inc, re.M)
    if not keys or (not test and len(keys) != 2):
        sys.exit(f'{len(keys)} keys in runtime/update/keys.inc: the one in use and the spare belong there')
    files = []
    for name, (platform, arch) in downloads.items():
        if name not in here:
            print(f'(no {name} in this release)')
            continue
        path = folder / name
        digest = sha256(path)
        if (folder / f'{name}.sha256').read_text() != f'{digest}  {name}\n':
            sys.exit(f"{name}.sha256 doesn't say what {name} is")
        programs, versions = [], []
        size, oldest = unpacked(path, programs.append, versions.append)
        # The launcher reads it (tidy_update in speedbreaker.sh): an update to a folder that says another version is dropped as "put here by hand".
        if platform == 'steamos' and (len(versions) != 1 or not re.match(rf'SpeedBreaker[^(]* v{re.escape(version)} \(', versions[0])):
            sys.exit(f"{name}: its VERSION file says {versions[0].splitlines()[0] if versions and versions[0] else 'nothing'!r}, not v{version}")
        if platform in ('macos', 'steamos', 'windows') and (len(programs) != 1 or b''.join(map(bytes.fromhex, keys)) not in programs[0]):
            sys.exit(f"{name}: {len(programs)} programs in it" if len(programs) != 1 else
                     f"{name}: its program doesn't trust {'the test key' if test else 'the keys of runtime/update/keys.inc'}")
        entry = {'name': name, 'platform': platform, 'arch': arch, 'size': path.stat().st_size, 'sha256': digest, 'unpacked': size}
        if oldest:
            entry['min_os'] = oldest
        files.append(entry)
    if not files:
        sys.exit('no download in the folder')
    text = json.dumps({'format': 1, 'game': game, 'repo': repo, 'tag': tag, 'version': version, 'commit': commit, 'files': files}, indent=2) + '\n'
    with open(out, 'x') as f:
        f.write(text)
    print(text, end='')


main()
