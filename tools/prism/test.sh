#!/bin/sh
# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#
# Checks the tools of this folder on small trees made in a temporary folder,
# with no network and no build of libossia:
# - Libossia.cmake: the version it finds (git, the .version file beside the
#   tree, another tree, nothing), its options in the cache, and no cache entry
#   for the tree unless one is given;
# - submodules.sh on a tree that is not a git checkout of its own;
# - the two manifests of manifest.py;
# - the answers of git, the release's: the tag, commits in 9 characters;
# - check_binary.sh on small libraries built for the test: universal or not,
#   their exports, their signature, a bundle.
# Needs cmake, cc, codesign and git.
#
# Usage: tools/prism/test.sh

set -u
here=$(cd "$(dirname "$0")" && pwd -P)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
tmp=$(cd "$tmp" && pwd -P)
passed=0
failures=0
ok() { passed=$((passed + 1)); }
ko() { failures=$((failures + 1)); echo "FAIL: $*"; sed 's/^/    /' "$tmp/out"; }
# expect <exit status> <name> <command ...>: the command's output goes to $tmp/out
expect() {
  want=$1 name=$2
  shift 2
  "$@" > "$tmp/out" 2>&1
  status=$?
  if [ "$status" -eq "$want" ]; then ok; else ko "$name: exit $status, expected $want"; fi
}
# has <name> <text>: the last output holds the text
has() { if grep -q -F -- "$2" "$tmp/out"; then ok; else ko "$1: no \"$2\" in the output"; fi; }
# matches <name> <extended regex>: a line of the last output matches it
matches() { if grep -q -E -- "$2" "$tmp/out"; then ok; else ko "$1: no line matching $2 in the output"; fi; }
lacks() { if grep -q -F -- "$2" "$tmp/out"; then ko "$1: \"$2\" in the output"; else ok; fi; }
git_() { git -c user.name=test -c user.email=test@example.invalid -c init.defaultBranch=main "$@"; }

# -- Libossia.cmake --------------------------------------------------------
product=$tmp/product
own=$product/third_party/libossia
mkdir -p "$own/tools/prism" "$tmp/other"
cp "$here/Libossia.cmake" "$own/tools/prism/"
for tree in "$own" "$tmp/other"; do
  printf 'cmake_minimum_required(VERSION 3.25)\nproject(fake_libossia NONE)\n' > "$tree/CMakeLists.txt"
done
cat > "$product/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.25)
project(product NONE)
include(third_party/libossia/tools/prism/Libossia.cmake)
message(STATUS "found: ${PRISM_LIBOSSIA_VERSION} ${PRISM_LIBOSSIA_COMMIT}")
EOF
boost=$(sed -n 's/^set(PRISM_LIBOSSIA_BOOST_VERSION "\(.*\)")$/\1/p' "$here/Libossia.cmake")
configure() {   # configure <build folder> [cmake arguments]: Boost seeded, nothing downloaded
  build=$1
  shift
  mkdir -p "$build/_deps/$boost/boost" && : > "$build/_deps/$boost/boost/version.hpp"
  cmake -S "$product" -B "$build" "$@"
}

expect 0 "Libossia.cmake, no version" configure "$tmp/b-none"
has "Libossia.cmake, no version" "found: unknown unknown"
has "Libossia.cmake, no version" "No version for libossia in"   # CMake wraps the warning: the tree is on the next line
has "Libossia.cmake, no version" "libossia unknown (unknown) in $own"
for entry in "OSSIA_STATIC:BOOL=ON" "OSSIA_HIDE_ALL_SYMBOLS:BOOL=ON" "OSSIA_OVERRIDE_PROTOCOLS:STRING=OSCQUERY" \
             "OSSIA_DNSSD:BOOL=ON" "OSSIA_SUBMODULE_AUTOUPDATE:BOOL=OFF" "OSSIA_MAX:BOOL=OFF" \
             "BOOST_ROOT:PATH=$tmp/b-none/_deps/$boost"; do
  expect 0 "Libossia.cmake, cache $entry" grep -q -x -F "$entry" "$tmp/b-none/CMakeCache.txt"
done
expect 1 "Libossia.cmake, no cache entry for the tree" grep -q "^PRISM_LIBOSSIA_DIR" "$tmp/b-none/CMakeCache.txt"

commit=0123456789abcdef0123456789abcdef01234567
echo "v2.1.0+prism.99 $commit" > "$product/third_party/libossia.version"
expect 0 "Libossia.cmake, version file" configure "$tmp/b-file"
has "Libossia.cmake, version file" "found: v2.1.0+prism.99 $commit"
lacks "Libossia.cmake, version file" "No version"

expect 0 "Libossia.cmake, another tree" configure "$tmp/b-other" -DPRISM_LIBOSSIA_DIR="$tmp/other"
has "Libossia.cmake, another tree" "found: unknown unknown"
has "Libossia.cmake, another tree" "in $tmp/other"
expect 0 "Libossia.cmake, another tree in the cache" grep -q "^PRISM_LIBOSSIA_DIR:.*=$tmp/other$" "$tmp/b-other/CMakeCache.txt"

git_ -C "$own" init -q && git_ -C "$own" add -A && git_ -C "$own" commit -q -m fake && git_ -C "$own" tag v9.9.9+prism.9
expect 0 "Libossia.cmake, git" configure "$tmp/b-git"
has "Libossia.cmake, git" "found: v9.9.9+prism.9 $(git -C "$own" rev-parse HEAD)"

# -- submodules.sh, not a git checkout --------------------------------------
tree=$tmp/archive/libossia
mkdir -p "$tree/tools/prism"
cp "$here/submodules.sh" "$here/oscquery-submodules.txt" "$tree/tools/prism/"
listed=$(grep -v -E '^[[:space:]]*(#|$)' "$here/oscquery-submodules.txt")
count=$(printf '%s\n' "$listed" | wc -l | tr -d ' ')
for submodule in $listed; do mkdir -p "$tree/$submodule" && : > "$tree/$submodule/file"; done
expect 0 "submodules.sh, archive" sh "$tree/tools/prism/submodules.sh"
has "submodules.sh, archive" "not a git checkout: the $count submodules of oscquery-submodules.txt are there"
first=$(printf '%s\n' "$listed" | head -1)
rm "$tree/$first/file"
expect 1 "submodules.sh, archive with one missing" sh "$tree/tools/prism/submodules.sh"
has "submodules.sh, archive with one missing" "$first is missing"
: > "$tree/$first/file"
git_ -C "$tmp/archive" init -q     # a repository around the tree answers for it: still not its own
expect 0 "submodules.sh, archive inside a repository" sh "$tree/tools/prism/submodules.sh"
has "submodules.sh, archive inside a repository" "not a git checkout"
printf '# nothing\n' > "$tmp/empty-list.txt"
expect 1 "submodules.sh, a list that names nothing" sh "$tree/tools/prism/submodules.sh" "$tmp/empty-list.txt"

# -- manifest.py -------------------------------------------------------------
m=$tmp/m
mkdir -p "$m/d"
printf 'a' > "$m/d/a.txt"
ln -s d/a.txt "$m/link"
chmod 755 "$m/d"
chmod 644 "$m/d/a.txt"
sum=ca978112ca1bbdcafac231b39a23dc4da786eff8147c4e72b9807785afee48bb
expect 0 "manifest.py --files" python3 "$here/manifest.py" --files "$m"
expect 0 "manifest.py --files, the file only" test "$(cat "$tmp/out")" = "$sum  1  d/a.txt"
expect 0 "manifest.py" python3 "$here/manifest.py" "$m"
has "manifest.py" "d 0o755 - d"
has "manifest.py" "f 0o644 1 $sum d/a.txt"
matches "manifest.py, the link" '^l 0o[0-7]+ d/a.txt link$'
expect 0 "manifest.py, three lines" test "$(grep -c . "$tmp/out")" -eq 3

# -- git, the release's -------------------------------------------------------
for r in release elsewhere; do
  git_ init -q "$tmp/$r" && : > "$tmp/$r/f" && git_ -C "$tmp/$r" add f && git_ -C "$tmp/$r" commit -q -m one
done
shim() { (cd "$1" && shift && PRISM_RELEASE_GIT=$(command -v git) PRISM_RELEASE_WORKTREE=$tmp/release PRISM_RELEASE_TAG=v1.2.3+prism.4 "$here/git" "$@"); }
expect 0 "git, the release worktree" shim "$tmp/release" describe --always
expect 0 "git, the tag in the release worktree" test "$(cat "$tmp/out")" = "v1.2.3+prism.4"
expect 0 "git, elsewhere" shim "$tmp/elsewhere" describe --always
expect 0 "git, elsewhere, git's answer" test "$(cat "$tmp/out")" = "$(git -C "$tmp/elsewhere" describe --always)"
expect 0 "git, other commands" shim "$tmp/release" rev-parse HEAD
expect 0 "git, other commands, git's answer" test "$(cat "$tmp/out")" = "$(git -C "$tmp/release" rev-parse HEAD)"
expect 0 "git, the short commit in the release worktree" shim "$tmp/release" log -1 --format=%h
expect 0 "git, the short commit in the release worktree, 9 characters" test "$(cat "$tmp/out")" = "$(git -C "$tmp/release" rev-parse HEAD | cut -c1-9)"
expect 0 "git, the short commit elsewhere" shim "$tmp/elsewhere" log -1 --format=%h
expect 0 "git, the short commit elsewhere, git's answer" test "$(cat "$tmp/out")" = "$(git -C "$tmp/elsewhere" log -1 --format=%h)"
if (cd "$tmp/release" && env -u PRISM_RELEASE_GIT "$here/git" status) > "$tmp/out" 2>&1; then
  ko "git, no git to run: it ran"
else
  ok
fi
has "git, no git to run" "the git to run"

# -- check_binary.sh ----------------------------------------------------------
printf '__attribute__((visibility("default"))) int prism_entry(void) { return 1; }\nint prism_hidden(void) { return 2; }\n' > "$tmp/lib.c"
cc -arch arm64 -arch x86_64 -dynamiclib -fvisibility=hidden -o "$tmp/lib.dylib" "$tmp/lib.c" &&
  codesign -s - -f "$tmp/lib.dylib" 2>/dev/null &&
  cc -arch arm64 -dynamiclib -fvisibility=hidden -o "$tmp/thin.dylib" "$tmp/lib.c" &&
  codesign -s - -f "$tmp/thin.dylib" 2>/dev/null || { echo "FAIL: cannot build the test libraries"; exit 1; }
expect 0 "check_binary.sh, universal, its entry point, signed" sh "$here/check_binary.sh" "$tmp/lib.dylib" _prism_entry
has "check_binary.sh, universal, its entry point, signed" "exports _prism_entry, signature valid"
expect 1 "check_binary.sh, another entry point" sh "$here/check_binary.sh" "$tmp/lib.dylib" _other_entry
has "check_binary.sh, another entry point" "expected [_other_entry ]"
expect 1 "check_binary.sh, one more entry point" sh "$here/check_binary.sh" "$tmp/lib.dylib" _prism_entry _other_entry
expect 1 "check_binary.sh, not universal" sh "$here/check_binary.sh" "$tmp/thin.dylib" _prism_entry
has "check_binary.sh, not universal" "not universal (arm64)"
expect 0 "check_binary.sh, not universal, allowed" env PRISM_ANY_ARCH=1 sh "$here/check_binary.sh" "$tmp/thin.dylib" _prism_entry
cp "$tmp/lib.dylib" "$tmp/unsigned.dylib" && codesign --remove-signature "$tmp/unsigned.dylib"
expect 1 "check_binary.sh, not signed" sh "$here/check_binary.sh" "$tmp/unsigned.dylib" _prism_entry
has "check_binary.sh, not signed" "signature:"
expect 1 "check_binary.sh, missing" sh "$here/check_binary.sh" "$tmp/none.dylib" _prism_entry
bundle="$tmp/Test Plugin.bundle"
mkdir -p "$bundle/Contents/MacOS"
cp "$tmp/lib.dylib" "$bundle/Contents/MacOS/Test Plugin"
/usr/libexec/PlistBuddy -c 'Add :CFBundleExecutable string Test Plugin' -c 'Add :CFBundleIdentifier string test.plugin' \
  "$bundle/Contents/Info.plist" > /dev/null
codesign -s - -f "$bundle" 2>/dev/null
expect 0 "check_binary.sh, a bundle" sh "$here/check_binary.sh" "$bundle" _prism_entry
printf 'x' > "$bundle/Contents/MacOS/added"
expect 1 "check_binary.sh, a bundle with a file its signature does not cover" sh "$here/check_binary.sh" "$bundle" _prism_entry

echo "test: $passed passed, $failures failed"
[ "$failures" -eq 0 ]
