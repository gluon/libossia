<!--
SPDX-FileCopyrightText: 2026 CNRS
SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
SPDX-License-Identifier: MIT
-->

# PRISM OSCQuery specification

What an OSCQuery server and an OSCQuery client do at PRISM, written once, and checked the same way on every implementation.

The [OSCQuery proposal](https://github.com/Vidvox/OSCQueryProposal) says how a tree is described and how values are listened to. It does not say what happens when two clients write the same address at the same moment, whether a value comes back to its writer, or what a client does after a `LISTEN`. Several PRISM tools speak OSCQuery: the servers and the client of this repository (Max, Unity, the C API, the products built on them), and [prism-oscquery](https://gitlab.prism.cnrs.fr/labo/outils/prism-oscquery) in pure Python (TouchDesigner among others). The rules they share were written in each of them, in code. This folder holds them as text and as data.

| | |
|---|---|
| [rules.md](rules.md) | the rules, R1 to R21, R20 reserved: what is decided, what is a convention, what is only observed |
| [extensions/peers.md](extensions/peers.md) | `PEERS` and `CLIENT_NAME`, an optional extension to the proposal |
| [frames/](frames/README.md) | the frames: one test case per rule and per situation where implementations were found to differ, as JSON, with HTTP requests and replies, WebSocket frames and OSC packets in hexadecimal |
| [frames/frame.schema.json](frames/frame.schema.json) | the format of a frame |
| [conformance.md](conformance.md) | what each implementation gives on each frame |
| [VERSION](VERSION) | the version of this folder |
| [LICENSE](LICENSE) | MIT |

## Replaying the frames

A frame belongs to no implementation and to no language: a **runner** reads it, plays the other side of the wire with plain sockets, and reaches the implementation's host side (set a value, read a value) through a small adapter. [frames/README.md](frames/README.md) says all a runner needs.

In this repository, the runner is `tests/Network/SpecFramesTest.cpp`, one test of the suite:

```
cmake -S . -B build -DOSSIA_TESTING=1 -DOSSIA_PROTOCOL_OSCQUERY=1
cmake --build build --target ossia_SpecFramesTest
ctest --test-dir build -R SpecFramesTest --output-on-failure
```

It replays every `server` frame against the two servers of the repository, and every `client` frame against its client, each frame in a process of its own, on the loopback. `OSSIA_SPEC_ONLY=<text>` replays only the frames whose name contains the text; `OSSIA_SPEC_RESULTS=<file>` appends one line per result to a file. `tests/Network/SpecFramesKnown.json` lists the frames each of the three is known to fail, with the reason: the test fails when a result differs from that list, whether a frame starts to fail or a known failure stops.

In prism-oscquery, the runner is `tests/spec/`, on a copy of [frames/](frames/) pinned to a commit of this repository: its `SPEC` file names the commit, its `SHA256SUMS` the files, and a script takes another copy.

For another implementation: copy `frames/`, write the two adapters, and replay. Nothing else of this repository is needed.

## Versions

This folder has its own version, in [VERSION](VERSION), and its own tags, `spec/vX.Y.Z`, apart from the releases of the library: an implementation that pins the frames moves only when the frames change.

- A new frame, or a rule made more precise without changing what passes: a minor version.
- A frame that changes what it expects, or a change of the format that a runner must follow: a major version.
- A frame corrected so that it no longer fails a client the rules allow, and fails nothing that passed: a patch version.

## License

The text, the frames and the format of this folder are under the MIT license, see [LICENSE](LICENSE): any implementation, at PRISM or elsewhere, may copy and replay them. The rest of the repository keeps its own license, and so does the runner in `tests/`.

Copyright 2026 CNRS. Author: Julien Bayle, [PRISM](https://www.prism.cnrs.fr/) (CNRS, UMR 7061).
