#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
"""What the Max package holds is found and read from Max. Without Max.

usage: python3 tests/Max/check_docs.py [<src/ossia-max or an unpacked package>]

- each external has a reference page, docs/refpages/<name>.maxref.xml, that
  parses and is the page of that external: Max finds a page by the name in it;
- each external has a help patcher, help/<name>.maxhelp;
- each patcher of examples/ is opened by extras/ossia-prism examples.maxpat,
  by a message `load <patcher>` patched to a pcontrol, and what that patcher
  loads exists.

The externals are the .mxo of a package, or OSSIA_EXT_LIST of CMakeLists.txt.
Prints one line per defect, then RESULT: PASS (code 0) or RESULT: FAIL
(code 1). Code 2: nothing to check there.
"""
import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

LAUNCHER = "extras/ossia-prism examples.maxpat"


def externals(root):
    """The names of the externals, as typed in an object box."""
    package = root / "externals"
    if package.is_dir():
        return sorted({p.stem for p in package.iterdir() if p.suffix in (".mxo", ".mxe64")})
    lists = root / "CMakeLists.txt"
    if not lists.is_file():
        return []
    text = lists.read_text(encoding="utf-8")
    found = re.search(r"set\(OSSIA_EXT_LIST\s(.*?)\)", text, re.S)
    names = []
    for name in found.group(1).split() if found else []:
        variable = re.fullmatch(r"\$\{(\w+)\}", name)
        if variable:
            value = re.search(r"set\(%s\s+\"?([\w.]+)" % variable.group(1), text)
            if not value:
                sys.exit("%s: no value for %s" % (lists, name))
            name = value.group(1)
        # Built as ossia.ossia, installed as ossia
        renamed = re.search(
            r"set_target_properties\(%s PROPERTIES OUTPUT_NAME \"([^\"]+)\"" % re.escape(name), text)
        names.append(renamed.group(1) if renamed else name)
    return sorted(names)


def patcher(path):
    return json.loads(path.read_text(encoding="utf-8"))["patcher"]


def loaded(launcher):
    """The files of the messages `load <file>` whose cord goes to a pcontrol."""
    boxes = {b["box"]["id"]: b["box"] for b in launcher["boxes"]}
    controls = {i for i, b in boxes.items() if b.get("text", "").split(" ")[0] == "pcontrol"}
    files = set()
    for line in launcher.get("lines", []):
        source = boxes.get(line["patchline"]["source"][0], {})
        if source.get("maxclass") != "message" or line["patchline"]["destination"][0] not in controls:
            continue
        found = re.fullmatch(r'load (?:"([^"]+)"|(\S+))', source.get("text", ""))
        if found:
            files.add(found.group(1) or found.group(2))
    return files


def main():
    default = Path(__file__).resolve().parents[2] / "src/ossia-max"
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else default
    names = externals(root)
    examples = sorted(p.name for p in root.glob("examples/**/*.maxpat"))
    if not names or not examples:
        print("%s: no external or no example, not the Max package" % root)
        return 2

    defects = []
    for name in names:
        page = root / "docs/refpages" / (name + ".maxref.xml")
        if not page.is_file():
            defects.append("%s: no reference page" % name)
        else:
            try:
                described = ET.parse(page).getroot().get("name")
                if described != name:
                    defects.append("%s: its reference page says it is that of %s" % (name, described))
            except ET.ParseError as e:
                defects.append("%s: its reference page does not parse: %s" % (name, e))
        help_file = root / "help" / (name + ".maxhelp")
        if not help_file.is_file():
            defects.append("%s: no help" % name)
        else:
            try:
                patcher(help_file)
            except (ValueError, KeyError) as e:
                defects.append("%s: its help does not parse: %s" % (name, e))

    opened = set()
    if not (root / LAUNCHER).is_file():
        defects.append("no launcher, %s" % LAUNCHER)
    else:
        try:
            opened = loaded(patcher(root / LAUNCHER))
        except (ValueError, KeyError) as e:
            defects.append("the launcher does not parse: %s" % e)
    defects += ["%s: the launcher does not open it" % e for e in examples if e not in opened]
    defects += ["%s: the launcher opens it, it is not in examples/" % e
                for e in sorted(opened) if e not in examples]

    for d in defects:
        print(d)
    print("%d externals, %d examples, %d defects" % (len(names), len(examples), len(defects)))
    print("RESULT: %s" % ("FAIL" if defects else "PASS"))
    return 1 if defects else 0


if __name__ == "__main__":
    sys.exit(main())
