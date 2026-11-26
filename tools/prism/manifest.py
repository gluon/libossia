#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
"""The manifest of a folder, one line per entry, sorted.

usage: python3 tools/prism/manifest.py [--files] <folder>

Without --files: the fingerprint of an installed package (the Max package of
every day, before a release is tried in its place and after it is put back),
each entry with its type and mode, then its size and SHA-256 for a file, its
target for a link:

    f 0o644 <size> <sha256> <path>
    d 0o755 - <path>
    l 0o755 <target> <path>

With --files: the manifest of a release archive, unpacked, as release.sh
writes it next to the archive. Regular files only, sorted by path:

    <sha256>  <size>  <path>
"""

import hashlib
import os
import stat
import sys


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def fingerprint(root):
    lines = []
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        for name in sorted(dirnames + filenames):
            path = os.path.join(dirpath, name)
            rel = os.path.relpath(path, root)
            st = os.lstat(path)
            mode = oct(st.st_mode & 0o7777)
            if stat.S_ISLNK(st.st_mode):
                lines.append(f"l {mode} {os.readlink(path)} {rel}")
            elif stat.S_ISDIR(st.st_mode):
                lines.append(f"d {mode} - {rel}")
            else:
                lines.append(f"f {mode} {st.st_size} {sha256(path)} {rel}")
    return sorted(lines)


def files(root):
    entries = []
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        for name in dirnames + filenames:
            path = os.path.join(dirpath, name)
            st = os.lstat(path)
            if stat.S_ISREG(st.st_mode):
                rel = os.path.relpath(path, root)
                entries.append((rel.encode("utf-8", "surrogateescape"), rel, st.st_size, path))
    return [f"{sha256(path)}  {size}  {rel}" for _, rel, size, path in sorted(entries)]


def main(argv):
    if len(argv) == 3 and argv[1] == "--files":
        lines = files(argv[2])
    elif len(argv) == 2 and not argv[1].startswith("-"):
        lines = fingerprint(argv[1])
    else:
        sys.exit(__doc__.split("\n\n")[1])
    sys.stdout.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main(sys.argv)
