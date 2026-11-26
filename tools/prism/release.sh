#!/bin/sh
# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#
# Builds the two packages of a release of this fork, ossia-prism for Max and
# ossia (PRISM) for Unity, from a commit pushed on the lab's GitLab, in a
# worktree of their own, and checks them. Nothing is tagged, published or
# installed. It stops at the first check that fails. In <run>/out:
#
#   ossia-prism-<version>-macos.zip
#   io.ossia.ossia-unity-<version>.tgz
#   manifest-max.txt, manifest-unity.txt   SHA-256, size and path of each file
#                                          of each archive, unpacked
#   SHA256SUMS
#
# and in <run>, the log of each step and the toolchain.
#
# The commit must be the tip of prism/prism.<N> on origin, with no tag
# v<version> there yet: a release is built before its tag, which then goes on
# the commit built. tools/prism/git answers `describe --always` with the tag,
# in that worktree only. --dry-run builds a release already tagged, at the
# commit of its tag, and checks at the end that its two manifests are those
# published in <releases>/<version> (the archives themselves differ by their
# dates).
#
# Checked: the worktree clean, at the commit, described by the tag; the
# LISEZMOI.txt of each package at the version; the commit in
# libossia-max.dylib and in the ossia.dylib of Unity; each Mach-O universal;
# the file list of each archive the same as the previous release's; no path of
# the machine in a binary (tests/binary_paths.py); the Unity package
# (tools/check_unity_package.sh) and its scripts compiled
# (tools/check_unity_scripts.sh); SHA256SUMS.
#
# The paths of this machine are in a local file, in no repository:
# $LIBOSSIA_PRISM_RELEASE_CONFIG, by default ~/.config/libossia-prism/release.toml.
# tools/prism/README.md says what it holds.
#
# Usage: tools/prism/release.sh [--dry-run] [--previous <version>] [--run <folder>] <version> <commit>
#   e.g. tools/prism/release.sh 2.1.0+prism.21 <commit of prism/prism.21>

set -eu
here=$(cd "$(dirname "$0")" && pwd -P)
usage="usage: tools/prism/release.sh [--dry-run] [--previous <version>] [--run <folder>] <version> <commit>"
say() { printf '\n== %s\n' "$*"; }
fail() { echo "FAIL: $*"; exit 1; }

dry=0
previous=
run=
while [ $# -gt 2 ]; do
  case "$1" in
    --dry-run) dry=1; shift ;;
    --previous) previous=$2; shift 2 ;;
    --run) run=$2; shift 2 ;;
    *) echo "$usage"; exit 2 ;;
  esac
done
[ $# -eq 2 ] || { echo "$usage"; exit 2; }
V=$1
SHA=$2
TAG=v$V
N=${V##*+prism.}
case "$N" in ''|*[!0-9]*) fail "$V is not a version <upstream>+prism.<N>" ;; esac
case "$SHA" in *[!0-9a-f]*) fail "$SHA is not a full commit" ;; esac
[ ${#SHA} -eq 40 ] || fail "$SHA is not a full commit"
[ -n "$previous" ] || previous=${V%+prism.*}+prism.$((N - 1))

# The local config: key = "value" lines, a leading ~/ meaning the home folder.
config=${LIBOSSIA_PRISM_RELEASE_CONFIG:-$HOME/.config/libossia-prism/release.toml}
[ -f "$config" ] || fail "no local config $config (tools/prism/README.md says what it holds)"
setting() {
  value=$(sed -n "s/^[[:space:]]*$1[[:space:]]*=[[:space:]]*\"\([^\"]*\)\".*/\1/p" "$config" | tail -1)
  case "$value" in "~/"*) value=$HOME/${value#"~/"} ;; esac
  [ -n "$value" ] || [ $# -lt 2 ] || value=$2
  [ -n "$value" ] || { echo "FAIL: $config: no $1" >&2; exit 1; }
  printf '%s\n' "$value"
}
REPO=$(setting clone)
WORKTREES=$(setting worktrees)
RESULTS=$(setting results)
RELEASES=$(setting releases)
UNITY_APP=$(setting unity)
REAL_GIT=$(setting git "$(command -v git)")
BOOST=$(setting boost -)
[ "$BOOST" = - ] && BOOST=

suffix=
[ "$dry" -eq 0 ] || suffix=-dry-run
[ -n "$run" ] || run=$RESULTS/libossia-prism$N-$(date +%Y%m%d)/release$suffix
mkdir -p "$run/out"
R=$(cd "$run" && pwd -P)
WT=$WORKTREES/libossia-prism$N-release
P=$RELEASES/$previous
for f in manifest-max.txt manifest-unity.txt; do
  [ -f "$P/$f" ] || fail "no $f of the previous release in $P (--previous)"
  [ "$dry" -eq 0 ] || [ -f "$RELEASES/$V/$f" ] || fail "dry run: no published $f in $RELEASES/$V"
done
cd "$R"

say "toolchain"
{
  echo "release.sh $V $SHA, dry run: $dry, previous: $previous"
  sw_vers
  xcodebuild -version 2>/dev/null || true
  xcrun clang --version | head -1
  cmake --version | head -1
  echo "ninja $(ninja --version)"
  "$REAL_GIT" --version
} > toolchain.txt 2>&1
cat toolchain.txt

say "commit"
"$REAL_GIT" -C "$REPO" cat-file -e "$SHA^{commit}" || fail "$SHA is not in $REPO: git fetch origin there"
branch=$("$REAL_GIT" -C "$REPO" ls-remote origin "refs/heads/prism/prism.$N" | cut -f1)
tagged=$("$REAL_GIT" -C "$REPO" ls-remote origin "refs/tags/$TAG" "refs/tags/$TAG^{}" | sort -k2 | tail -1 | cut -f1)
if [ "$dry" -eq 1 ]; then
  [ "$tagged" = "$SHA" ] || [ "$branch" = "$SHA" ] || fail "neither $TAG nor prism/prism.$N on origin is $SHA"
  echo "dry run: $TAG on origin = ${tagged:-none}, prism/prism.$N = ${branch:-none}, built at $SHA"
else
  [ "$branch" = "$SHA" ] || fail "prism/prism.$N on origin is ${branch:-absent}, not $SHA"
  [ -z "$tagged" ] || fail "$TAG is already on origin: --dry-run to build it again"
  echo "prism/prism.$N on origin = $SHA, $TAG not yet there"
fi

say "worktree"
[ -e "$WT" ] || "$REAL_GIT" -C "$REPO" worktree add -q --detach "$WT" "$SHA"
[ "$("$REAL_GIT" -C "$WT" rev-parse HEAD)" = "$SHA" ] || fail "$WT is not at $SHA"
WTP=$(cd "$WT" && pwd -P)
# The submodules: local clones of those the clone has checked out, nested ones
# included, each at the commit of the tree. No network, and nothing written to
# the .git/config of the clone.
initialized=$("$REAL_GIT" -C "$REPO" submodule status --recursive | awk '$1 !~ /^-/ {print $2}')
: > submodules.log
for path in $initialized; do
  parent=.
  for other in $initialized; do
    case "$path" in "$other"/*) [ ${#other} -gt ${#parent} ] && parent=$other ;; esac
  done
  if [ "$parent" = . ]; then relative=$path; else relative=${path#"$parent"/}; fi
  commit=$("$REAL_GIT" -C "$WT/$parent" ls-tree HEAD "$relative" | awk '{print $3}')
  [ -n "$commit" ] || fail "$path: no commit in the tree at $SHA"
  if [ ! -e "$WT/$path/.git" ]; then
    "$REAL_GIT" clone -q --shared --no-checkout "$REPO/$path" "$WT/$path" >> submodules.log 2>&1 &&
      "$REAL_GIT" -C "$WT/$path" -c advice.detachedHead=false checkout -q --detach "$commit" >> submodules.log 2>&1 ||
      fail "$path at $commit (submodules.log)"
  fi
  [ "$("$REAL_GIT" -C "$WT/$path" rev-parse HEAD)" = "$commit" ] || fail "$WT/$path is not at $commit"
  echo "$path $commit" >> submodules.log
done

# Boost: the one given, or the archive Libossia.cmake pins, checked by its hash.
boost_version=$(sed -n 's/^set(PRISM_LIBOSSIA_BOOST_VERSION "\(.*\)")$/\1/p' "$here/Libossia.cmake")
if [ -z "$BOOST" ]; then
  boost_sha=$(sed -n 's/^set(PRISM_LIBOSSIA_BOOST_SHA256 "\([0-9a-f]*\)")$/\1/p' "$here/Libossia.cmake")
  boost_url=$(sed -n 's/^set(PRISM_LIBOSSIA_BOOST_URL "\(.*\)")$/\1/p' "$here/Libossia.cmake" |
              sed "s/\${PRISM_LIBOSSIA_BOOST_VERSION}/$boost_version/")
  [ ${#boost_sha} -eq 64 ] && [ -n "$boost_url" ] || fail "no Boost pin in $here/Libossia.cmake"
  BOOST=$R/_deps/$boost_version
  if [ ! -f "$BOOST/boost/version.hpp" ]; then
    mkdir -p "$R/_deps"
    curl -fsSL -o "$R/_deps/$boost_version.tar.gz" "$boost_url"
    echo "$boost_sha  $R/_deps/$boost_version.tar.gz" | shasum -a 256 -c - >/dev/null || fail "$boost_url: not the hash Libossia.cmake pins"
    tar xzf "$R/_deps/$boost_version.tar.gz" -C "$R/_deps"
  fi
fi
[ -f "$BOOST/boost/version.hpp" ] || fail "no boost/version.hpp in $BOOST"
[ -d "$WT/3rdparty/$boost_version" ] || ditto "$BOOST" "$WT/3rdparty/$boost_version"

[ -z "$("$REAL_GIT" -C "$WT" status --porcelain --ignore-submodules=none)" ] || fail "$WT is not clean"
export PRISM_RELEASE_GIT=$REAL_GIT PRISM_RELEASE_WORKTREE=$WTP PRISM_RELEASE_TAG=$TAG
GITSHIM=$here/git
[ "$(cd "$WT" && "$GITSHIM" describe --always)" = "$TAG" ] || fail "the git of the build does not describe $TAG"
echo "$(grep -cE '^[^ ]+ [0-9a-f]{40}$' submodules.log) submodules, Boost $boost_version, clean, described as $TAG"

COMMON="-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=15.7 -DGIT_EXECUTABLE=$GITSHIM -DOSSIA_SUBMODULE_AUTOUPDATE=OFF -DBOOST_ROOT=$WTP/3rdparty/$boost_version -DBoost_NO_SYSTEM_PATHS=ON -DBoost_NO_BOOST_CMAKE=ON"
short=$(printf '%s' "$SHA" | cut -c1-9)

# Manifest of an unpacked archive, and its file list against the previous release's.
listed() { sed -E 's/^[0-9a-f]+ +[0-9]+ +//' "$1" | LC_ALL=C sort; }

say "Max"
cmake -S "$WT" -B build-max $COMMON -DOSSIA_MAX_ONLY=1 -DCMAKE_INSTALL_PREFIX="$R/install-max" > max-configure.log 2>&1
nice -n 5 ninja -C build-max > max-build.log 2>&1
cmake --install build-max > max-install.log 2>&1
MP=install-max/ossia-max-package/ossia-prism
cp "$WT"/docs/prism/LISEZMOI.txt "$MP/"
[ "$(head -1 "$MP/LISEZMOI.txt")" = "ossia-prism $V" ] || fail "LISEZMOI is not $V"
strings -a "$MP/support/libossia-max.dylib" | grep -q "$short" || fail "libossia-max.dylib does not hold $short"
rm -f "out/ossia-prism-$V-macos.zip"
(cd install-max/ossia-max-package && zip -qrX "$R/out/ossia-prism-$V-macos.zip" ossia-prism)
rm -rf x-max && mkdir x-max && (cd x-max && unzip -q "../out/ossia-prism-$V-macos.zip")
python3 "$here/manifest.py" --files x-max > out/manifest-max.txt
listed "$P/manifest-max.txt" > list-max-previous.txt
listed out/manifest-max.txt > list-max.txt
diff list-max-previous.txt list-max.txt > list-max.diff || fail "the Max file list differs from $previous's (list-max.diff)"
echo "Max: $(wc -l < list-max.txt | tr -d ' ') files, the list of $previous"
find x-max -type f \( -perm -u+x -o -name '*.dylib' \) | while IFS= read -r f; do
  file "$f" | grep -q Mach-O && printf '%s: %s\n' "$f" "$(lipo -archs "$f")"
done > max-archs.txt
awk '!(/x86_64/ && /arm64/)' max-archs.txt | grep -q . && fail "a Max binary is not universal (max-archs.txt)"
echo "Max: $(wc -l < max-archs.txt | tr -d ' ') binaries, x86_64 and arm64"
python3 "$WT"/tests/binary_paths.py x-max > binary_paths-max.txt 2>&1 || fail "binary_paths on the Max zip (binary_paths-max.txt)"
tail -1 binary_paths-max.txt

say "Unity"
cmake -S "$WT" -B build-unity $COMMON -DOSSIA_UNITY3D_ONLY=1 -DCMAKE_INSTALL_PREFIX="$R/install-unity" > unity-configure.log 2>&1
cmake --build build-unity > unity-build.log 2>&1
cmake --install build-unity > unity-install.log 2>&1
UV=$(sed -n 's/^ *"version": *"\([^"]*\)".*/\1/p' install-unity/ossia/package.json)
[ "$UV" = "$V" ] || fail "the version in the Unity package.json is $UV, not $V"
[ "$(head -1 install-unity/ossia/LISEZMOI.txt)" = "ossia (PRISM) for Unity $V" ] || fail "the Unity LISEZMOI is not $V"
rm -f "out/io.ossia.ossia-unity-$V.tgz"
(cd install-unity/ossia && npm pack --pack-destination "$R/out" > "$R/npm-pack.log" 2>&1)
[ -f "out/io.ossia.ossia-unity-$V.tgz" ] || fail "npm pack did not make io.ossia.ossia-unity-$V.tgz"
rm -rf x-unity && mkdir x-unity && tar xzf "out/io.ossia.ossia-unity-$V.tgz" -C x-unity
python3 "$here/manifest.py" --files x-unity > out/manifest-unity.txt
listed "$P/manifest-unity.txt" > list-unity-previous.txt
listed out/manifest-unity.txt > list-unity.txt
diff list-unity-previous.txt list-unity.txt > list-unity.diff || fail "the Unity file list differs from $previous's (list-unity.diff)"
echo "Unity: $(wc -l < list-unity.txt | tr -d ' ') files, the list of $previous, version $UV"
strings -a x-unity/package/Plugins/macos/ossia.dylib | grep -q "$short" || fail "the ossia.dylib of Unity does not hold $short"
case "$(lipo -archs x-unity/package/Plugins/macos/ossia.dylib)" in
  *x86_64*arm64*|*arm64*x86_64*) ;;
  *) fail "the ossia.dylib of Unity is not universal" ;;
esac
echo "Unity: ossia.dylib universal, holds $short"
python3 "$WT"/tests/binary_paths.py x-unity > binary_paths-unity.txt 2>&1 || fail "binary_paths on the Unity tgz (binary_paths-unity.txt)"
tail -1 binary_paths-unity.txt
sh "$WT"/tools/check_unity_package.sh "out/io.ossia.ossia-unity-$V.tgz" > check_unity_package.txt 2>&1 || fail "check_unity_package.sh (check_unity_package.txt)"
tail -1 check_unity_package.txt
sh "$WT"/tools/check_unity_scripts.sh "$UNITY_APP" "out/io.ossia.ossia-unity-$V.tgz" > check_unity_scripts.txt 2>&1 || fail "check_unity_scripts.sh (check_unity_scripts.txt)"
tail -1 check_unity_scripts.txt

say "SHA256SUMS"
(cd out && shasum -a 256 "ossia-prism-$V-macos.zip" "io.ossia.ossia-unity-$V.tgz" > SHA256SUMS && shasum -a 256 -c SHA256SUMS)
cat out/SHA256SUMS

if [ "$dry" -eq 1 ]; then
  say "dry run: the manifests of $V as published"
  differ=0
  for f in manifest-max.txt manifest-unity.txt; do
    if cmp -s "$RELEASES/$V/$f" "out/$f"; then
      echo "$f: the same as $RELEASES/$V/$f"
    else
      diff "$RELEASES/$V/$f" "out/$f" > "${f%.txt}-published.diff" || true
      echo "$f: differs from $RELEASES/$V/$f (${f%.txt}-published.diff)"
      differ=1
    fi
  done
  [ "$differ" -eq 0 ] || fail "the dry run does not give the published manifests"
fi
echo "RESULT: PASS"
