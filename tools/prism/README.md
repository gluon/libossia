<!--
SPDX-FileCopyrightText: 2026 CNRS
SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
-->

# tools/prism

How libossia PRISM is built: by the products that hold it as a submodule
(an OSCQuery client or server linking it statically), and for its own
releases, the Max package `ossia-prism` and the Unity package
`ossia (PRISM)`. The benches stay in the products.

| File | What it does |
|---|---|
| `Libossia.cmake` | builds libossia as a static library with hidden symbols, OSCQuery only, with Boost pinned by its hash; another libossia tree can be given; sets the version to write in the binary |
| `oscquery-submodules.txt` | the 27 submodules of libossia that an OSCQuery client or server needs, dnssd within Servus included |
| `submodules.sh` | fetches those submodules, each at the commit of the tree, and no other; in an unpacked archive, checks they are there |
| `check_binary.sh` | checks a built binary or bundle: universal, its entry points exported and nothing else, its signature |
| `release.sh` | builds and checks the two packages of a release of this fork |
| `git` | the git of a release build: answers `describe --always` with the tag, before the tag exists, and abbreviates commits to 9 characters, so that a commit builds the same files however large the repository has grown |
| `manifest.py` | the manifest of a folder: a release archive unpacked, or an installed package to put back exactly |
| `test.sh` | checks these tools on small trees, with no network and no build of libossia |

## In a product

The product holds this repository as a submodule, `third_party/libossia`,
at a tag. The tag pins libossia and the way the product builds it.

In `CMakeLists.txt`:

```cmake
include(third_party/libossia/tools/prism/Libossia.cmake)
target_compile_definitions(<target> PRIVATE
  <PREFIX>_LIBOSSIA_VERSION="${PRISM_LIBOSSIA_VERSION} ${PRISM_LIBOSSIA_COMMIT}")
```

`PRISM_LIBOSSIA_VERSION` and `PRISM_LIBOSSIA_COMMIT` come from git when the
tree is a checkout of its own. For the default tree they come from
`third_party/libossia.version` otherwise, one line `<version> <commit>` that
the product's release writes into its source archive. They are `unknown`,
with a warning, when there is neither. `-DPRISM_LIBOSSIA_DIR=<folder>` builds
the product on another libossia tree, as the LGPL-3.0 allows of a static link.
No cache entry is made for it unless it is given.

After fetching `third_party/libossia` itself, the product fetches its
submodules:

```sh
third_party/libossia/tools/prism/submodules.sh
```

The product lists the same 26 in its `THIRD-PARTY.md`, with their licences.

A built binary:

```sh
third_party/libossia/tools/prism/check_binary.sh "<bundle or library>" <entry point> ...
```

`PRISM_ANY_ARCH=1` accepts a binary of one architecture.

## A release of this fork

```sh
tools/prism/release.sh 2.1.0+prism.<N> <commit>
```

It builds from a worktree of its own, at the commit, which must be the tip of
its branch on origin, `prism/prism.<N>` unless `--branch` names another, with
no tag `v2.1.0+prism.<N>` there yet: the tag then goes on the commit built. It checks each package (the comments at the top
of `release.sh` list the checks) and writes the archives, their manifests and
`SHA256SUMS` in `<run>/out`, the logs in `<run>`. It tags, publishes and
installs nothing.

- `--dry-run` builds a release already tagged, at the commit of its tag, and
  checks that its two manifests are those published in
  `<releases>/<version>`; the archives themselves differ by their dates.
- `--previous <version>` names the release whose file lists the new ones must
  match; by default `prism.<N-1>`.
- `--added <path>`, once per file, declares a file an archive has more than
  the previous release, wanted (`package/Scripts/unity3d/impl/Published.cs`,
  as the manifests write it). Each must be a new file of one of the lists.
- `--branch <branch>` names the branch whose tip the commit is, for a release
  branch not named `prism/prism.<N>` (`prism/prism22`).
- `--run <folder>` names the run folder.

The paths of the machine are in a local file, in no repository:
`$LIBOSSIA_PRISM_RELEASE_CONFIG`, by default
`~/.config/libossia-prism/release.toml`. Each line is `key = "value"`, and a
leading `~/` is the home folder:

```toml
clone = "~/src/libossia-prism"         # the clone the worktree is made from, with its submodules checked out
worktrees = "~/src/worktrees"          # where the worktree libossia-prism<N>-release is made
results = "~/builds/tests"             # the run folder, by default <results>/libossia-prism<N>-<date>/release
releases = "~/builds/releases/libossia" # the published releases: <releases>/<version>/manifest-*.txt
unity = "/Applications/Unity/Hub/Editor/<version>/Unity.app"
# git = "/usr/bin/git"                 # by default the git of the PATH
# boost = "~/src/boost_1_90_0"         # by default the archive Libossia.cmake pins, downloaded and checked
```

The submodules of the worktree are read from the gitlinks of the tree, nested
ones included, not from the clone's `.git/config`, which may name none of them.
Each is a local clone of the one the clone has checked out, at the commit of
the tree: no network, and nothing written to the clone's `.git/config`. A
submodule the clone has not checked out stays empty.

`manifest.py <folder>` takes the fingerprint of an installed package, before
a release is tried in its place and after it is put back.

## Checks

```sh
tools/prism/test.sh
```
