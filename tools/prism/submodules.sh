#!/bin/sh
# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#
# Fetches, in the libossia tree that holds this script, the submodules a list
# names, each at the commit the tree records, and no other: libossia has many
# submodules an OSCQuery client or server does not use. A product runs it
# after fetching its own submodule of libossia.
#
# In a tree that is not a git checkout of its own (the source archive of a
# product's release, unpacked), it fetches nothing: it checks that each
# submodule of the list is there, and fails on the first missing.
#
# Usage: tools/prism/submodules.sh [list, default tools/prism/oscquery-submodules.txt]

set -eu
here=$(cd "$(dirname "$0")" && pwd -P)
list=${1:-$here/oscquery-submodules.txt}
[ -f "$list" ] || { echo "submodules: no list $list"; exit 1; }
list="$(cd "$(dirname "$list")" && pwd -P)/$(basename "$list")"
cd "$here/../.."

listed=$(grep -v -E '^[[:space:]]*(#|$)' "$list" || true)
[ -n "$listed" ] || { echo "submodules: $list names no submodule"; exit 1; }
count=$(printf '%s\n' "$listed" | wc -l | tr -d ' ')

if ! git rev-parse --is-inside-work-tree >/dev/null 2>&1 || [ "$(git rev-parse --show-toplevel)" != "$(pwd -P)" ]; then
  for submodule in $listed; do
    [ -n "$(ls -A "$submodule" 2>/dev/null)" ] || { echo "submodules: not a git checkout, and $submodule is missing"; exit 1; }
  done
  echo "submodules: not a git checkout: the $count submodules of $(basename "$list") are there"
  exit 0
fi

for submodule in $listed; do
  # The repository that holds it: the deepest listed submodule above it.
  parent=.
  for other in $listed; do
    case "$submodule" in
      "$other"/*) [ ${#other} -gt ${#parent} ] && parent=$other ;;
    esac
  done
  if [ "$parent" = . ]; then relative=$submodule; else relative=${submodule#"$parent"/}; fi
  git -C "$parent" submodule update --init --depth 1 -- "$relative"
done
echo "submodules: the $count submodules of $(basename "$list"), each at the commit of this tree"
