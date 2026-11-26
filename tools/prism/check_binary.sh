#!/bin/sh
# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#
# Checks a built binary of a product that links libossia statically, a
# library or a plugin bundle. It must:
# - exist;
# - be universal (arm64 and x86_64), unless PRISM_ANY_ARCH=1;
# - export the entry points given and nothing else, for each architecture:
#   macOS merges the weak symbols that two binaries in one process export,
#   and another plugin or extension of the host may carry its own libossia;
# - pass `codesign --verify --deep --strict`: a host such as Live does not
#   load a bundle whose signature does not cover every file in it.
# A bundle (a folder) is checked through the binary its Info.plist names
# (CFBundleExecutable), and its signature over the whole bundle.
#
# Usage: tools/prism/check_binary.sh <binary or bundle> <entry point> ...
#   e.g. tools/prism/check_binary.sh "PRISM Automation 16.clap" _clap_entry
#        tools/prism/check_binary.sh reaper_prism_oscquery.dylib _ReaperPluginEntry

set -u
[ $# -ge 2 ] || { echo "usage: tools/prism/check_binary.sh <binary or bundle> <entry point> ..."; exit 2; }
target=$1
shift
wanted=$(printf '%s\n' "$@" | sort | tr '\n' ' ')
failures=0
fail() { echo "FAIL: $*"; failures=$((failures + 1)); }

if [ -d "$target" ]; then
  name=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$target/Contents/Info.plist" 2>/dev/null || true)
  [ -n "$name" ] || { echo "FAIL: $target: no CFBundleExecutable in Contents/Info.plist"; exit 1; }
  binary="$target/Contents/MacOS/$name"
else
  binary=$target
fi
[ -f "$binary" ] || { echo "FAIL: missing $binary"; exit 1; }

architectures=$(lipo -archs "$binary" 2>/dev/null || true)
[ -n "$architectures" ] || { echo "FAIL: not a Mach-O binary: $binary"; exit 1; }
case "$architectures" in
  *arm64*x86_64*|*x86_64*arm64*) ;;
  *) [ "${PRISM_ANY_ARCH:-0}" = 1 ] || fail "not universal ($architectures): $binary" ;;
esac
for arch in $architectures; do
  exported=$(nm -gU -arch "$arch" "$binary" | awk '{print $3}' | sort | tr '\n' ' ')
  [ "$exported" = "$wanted" ] || fail "$binary ($arch) exports [$exported], expected [$wanted]"
done
if ! problem=$(codesign --verify --deep --strict "$target" 2>&1); then
  fail "signature: $problem"
fi

if [ "$failures" -eq 0 ]; then
  echo "$architectures, exports $*, signature valid  $target"
  exit 0
fi
echo "check_binary: $failures failure(s)"
exit 1
