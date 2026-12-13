#!/usr/bin/env python3
"""Checks a release before it is packed: the launcher program carries the version written in its source.

    rd_release_check.py [repo]

RawDangerPC.exe is built from launcher/*.cs (launcher/build_mono.sh). A launcher built before the version number was raised shows the
old number in its title bar and in the build reports (v0.10.18 went out like that). This reads Version from launcher/Launcher.cs and
looks for it in the program (as UTF-16, the way .NET keeps its strings; file times say nothing after a git checkout), and also checks that every file of launcher/art is there.
Exit status 1 when something is wrong.
"""
import os
import re
import sys


def main():
    repo = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..'))
    src = open(os.path.join(repo, 'launcher', 'Launcher.cs'), encoding='utf-8').read()
    m = re.search(r'public const string Version = "([^"]+)"', src)
    if not m:
        print('[release] no Version in launcher/Launcher.cs')
        return 1
    version = m.group(1)
    exe = os.path.join(repo, 'RawDangerPC.exe')
    if not os.path.isfile(exe):
        print('[release] RawDangerPC.exe is missing: run launcher/build_mono.sh')
        return 1
    data = open(exe, 'rb').read()
    found = sorted(set(re.findall(rb'0\x00\.\x00(?:[0-9]\x00)+\.\x00(?:[0-9]\x00)+', data)))
    versions = [f.decode('utf-16-le') for f in found]
    bad = 0
    if version not in versions:
        print('[release] RawDangerPC.exe says %s, the source says %s: run launcher/build_mono.sh' % (', '.join(versions) or 'nothing', version))
        bad = 1
    art = os.path.join(repo, 'launcher', 'art')
    names = sorted(os.listdir(art)) if os.path.isdir(art) else []
    if not names:
        print('[release] launcher/art is empty or missing')
        bad = 1
    # v0.10.23: each live switch of the game's patches has a word of its own (Skip opening movie had Free camera tilt's 0x7F08 from
    # v0.10.3 to v0.10.22: the film never played with the tilt on)
    import glob
    for pnach in glob.glob(os.path.join(repo, 'patches', 'pnach', '*.pnach')):
        owners, section = {}, ''
        for line in open(pnach, encoding='utf-8', errors='replace'):
            line = line.strip()
            if line.startswith('[') and line.endswith(']'):
                section = line[1:-1]
            m = re.match(r'//\s*recomp:\s*live\s+switch\s+([0-9A-Fa-f]+)', line)
            if m:
                word = int(m.group(1), 16)
                if word in owners:
                    print('[release] %s: [%s] and [%s] share the switch word %08X' % (os.path.basename(pnach), owners[word], section, word))
                    bad = 1
                owners[word] = section
    if not bad:
        print('[release] launcher %s, %d files in launcher/art: fine' % (version, len(names)))
    return bad


if __name__ == '__main__':
    sys.exit(main())
