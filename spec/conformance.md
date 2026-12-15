<!--
SPDX-FileCopyrightText: 2026 CNRS
SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
SPDX-License-Identifier: MIT
-->

# Conformance

What each implementation gives on each frame of [frames/](frames/README.md), rule by rule ([rules.md](rules.md)).

Replayed on 2026-11-29 on macOS 15.7.7 arm64, frames of spec 1.0.0, both runners on the loopback.

- **asio**, **classic**, **mirror**: the two servers and the client of this repository, with the sources of branch `prism/prism.21-correctifs2` at `92ba67e`, replayed by `tests/Network/SpecFramesTest.cpp`. asio is the server of the Max and Unity packages, classic the server of the C API.
- **ossia-juce**: the JUCE module of this repository (`src/ossia-juce`), replayed on 2026-12-02 on macOS 15.7.7 arm64 with the sources of branch `prism/ossia-juce` at `b19e6a63020`. The runner is `tests/Network/SpecFramesTest.cpp` built again with the adapter `tests/Juce/JuceSpecAdapter.hpp` (`ossia_JuceSpecFramesTest`). The tree of each frame becomes the JUCE parameters of a processor; "host set" is a host changing a parameter from its own thread, and the writes of clients are applied later on the message thread, which the adapter can hold (host.deferred_writes). JUCE has no write-only parameter: the adapter makes a write-only number a value node of the module (`add_value` with `access::write`). An impulse a client and the host both send has no equivalent (a trigger of the module goes from clients to the audio thread only): those frames are n/a, as are those that need host.set_many, host.touch, host.rename or host.remove, which the adapter does not offer.
- **R17**, whose frames came with spec 1.2.0: replayed on 2026-12-12 on macOS 15.7.7 arm64 with the sources of branch `prism/ossia-juce-020` at `fb1cc77dc28`, ossia-juce by `ossia_JuceSpecFramesTest`, asio and classic by `ossia_SpecFramesTest`. The frames of R1, R2 and R12 gave the same results as in the table on ossia-juce at that commit. prism-oscquery has not replayed them.
- **R18**, whose frames came with spec 1.3.0: replayed on 2026-12-15 on Linux x86_64 and on macOS arm64 (Darwin 27.2.1), with the sources of branch `prism/prism23` at the commit that adds it, whose client is that of `v2.1.0+prism.23`, the mirror by `ossia_SpecFramesTest`. prism-oscquery has not replayed them.
- **prism-oscquery**: prism-oscquery 0.6.0 (branch `prism/spec` at `b753e27`, on `main` at `915941c`, frames of `d68cadab`, which are those of `prism/prism.21` at `ed87ff7`), its server `OscQueryServer` and its client `OscQueryClient`, Python 3.11, 3.12, 3.13 and 3.14 with the same results, on 2026-12-01, replayed by its `tests/spec/`.

`pass`: every step passed. **fail**: a step failed; the reason is under [What fails](#what-fails). `pass or` **fail**: a race makes the frame fail on some runs only. `n/a`: the adapter of that implementation cannot give what the frame needs, named after the colon. `manual`: a procedure followed by hand, replayed by no runner. `not replayed`: the frame is newer than the replay of that implementation. `observed: yes` or `no`: an observation, which judges nothing. A frame marked *case* checks one situation in which implementations were found to differ; where its expected result is proposed and not decided, the frame says so in its `note`, and a failure there is a difference to settle, not yet a fault.

This table is the record of one replay; the lists the runners check on every run are `tests/Network/SpecFramesKnown.json` here and `tests/spec/known_gaps.json` in prism-oscquery.

## Servers

| Rule | Frame | | asio | classic | prism-oscquery | ossia-juce |
|---|---|---|---|---|---|---|
| R1 | `r01-json-write-no-echo` | case | pass | pass | pass | pass |
| R1 | `r01-no-echo-udp` |  | pass | pass | pass | pass |
| R1 | `r01-no-echo-websocket` |  | pass | pass | pass | pass |
| R2 | `r02-crossing-answered` |  | pass | pass | pass | pass |
| R2 | `r02-crossing-burst` | case | pass | pass | pass | pass |
| R2 | `r02-crossing-deferred-host` | case | n/a: host.deferred_writes | n/a: host.deferred_writes | pass | pass |
| R2 | `r02-no-crossing-no-answer` |  | pass | pass | pass | pass |
| R3 | `r03-in-hand` |  | n/a: host.touch | n/a: host.touch | pass | n/a: host.touch |
| R4 | `r04-attribute-absent-from-node` |  | pass | pass | pass | pass |
| R4 | `r04-attribute-not-served-204` |  | pass | pass | pass | pass |
| R4 | `r04-host-info-with-unknown-attribute` | case | pass | pass | pass | pass |
| R4 | `r04-html-with-unknown-attribute` | case | pass | pass | pass | pass |
| R4 | `r04-lower-case-attribute` | case | pass | pass | pass | pass |
| R4 | `r04-missing-path-404` |  | pass | pass | pass | pass |
| R4 | `r04-one-unknown-attribute-400` |  | pass | pass | pass | pass |
| R4 | `r04-peers-with-unknown-attribute` | case | pass | pass | pass | pass |
| R4 | `r04-unknown-attribute-400` |  | pass | pass | pass | pass |
| R5 | `r05-read-only-not-written` |  | pass | pass | pass | pass |
| R5 | `r05-write-only-not-in-tree` | case | pass | pass | pass | pass |
| R5 | `r05-write-only-not-streamed` | case | pass | pass | pass | pass |
| R5 | `r05-write-only-value-query` |  | pass | pass | pass | pass |
| R6 | `r06-listen-is-per-address` |  | pass | pass | pass | pass |
| R6 | `r06-listen-then-ignore` |  | pass | pass | pass | pass |
| R6 | `r06-nothing-without-listen` |  | pass | pass | pass | pass |
| R6 | `r06-removed-node-loses-listeners` |  | pass | pass | pass | n/a: host.remove |
| R6 | `r06-rename-keeps-listeners` | case | pass | pass | pass | n/a: host.rename |
| R6 | `r06-rename-spares-other-nodes` | case | pass | pass | pass | n/a: host.rename |
| R7 | `r07-value-query-on-websocket` | observation | observed: yes | observed: yes | observed: yes | observed: yes |
| R8 | `r08-client-name-in-peers` |  | pass | pass | pass | pass |
| R8 | `r08-declared-in-extensions` |  | pass | pass | pass | pass |
| R8 | `r08-former-names` | case | pass | pass | n/a: no step applies to this server: step 1 not replayed: EXTENSIONS declares PRISM_CONNECTIONS | pass |
| R8 | `r08-unnamed-client-has-no-name` |  | pass | pass | pass | pass |
| R10 | `r10a-announced-then-withdrawn` | manual | manual | manual | manual | manual |
| R10 | `r10b-announced-again` | manual | manual | manual | manual | manual |
| R10 | `r10c-ttl` | manual | manual | manual | manual | manual |
| R10 | `r10d-port-5353-shared` | manual | manual | manual | manual | manual |
| R11 | `r11-bundle-received-is-applied` |  | pass | pass | pass | pass |
| R11 | `r11-impulses-are-not-merged` |  | pass | pass | pass | n/a: no impulse parameter in JUCE |
| R11 | `r11-large-tick-over-udp` | case | pass | pass | pass | n/a: host.set_many |
| R11 | `r11-only-what-changed` |  | n/a: host.tick | n/a: host.tick | pass | n/a: host.set_many |
| R11 | `r11-values-of-a-tick-in-one-bundle` |  | pass | pass | pass | n/a: host.set_many |
| R12 | `r12-local-change-and-received-value` |  | pass | pass | pass | pass |
| R12 | `r12-local-change-leaves` |  | pass | pass | pass | pass |
| R12 | `r12-received-is-applied` |  | pass | pass | pass | pass |
| R14 | `r14-boolean` |  | pass | pass | pass | pass |
| R14 | `r14-not-finite-keeps-json-valid` | case | pass | pass | pass | pass |
| R15 | `r15-impulse-value` |  | pass | pass | pass | n/a: no impulse parameter in JUCE |
| R17 | `r17-write-drops-the-held-value` |  | n/a: host.interval | n/a: host.interval | not replayed | pass |
| R17 | `r17-write-keeps-the-interval` |  | n/a: host.interval | n/a: host.interval | not replayed | pass |

## Clients

| Rule | Frame | | mirror | prism-oscquery |
|---|---|---|---|---|
| R1 | `r01-value-coming-back-is-followed` | case | pass | pass |
| R2 | `r02-arbitration-value-kept` |  | pass | pass |
| R2 | `r02-late-answer-does-not-undo-a-newer-value` | case | pass | pass |
| R2 | `r02-late-answer-does-not-undo-a-newer-value-bare-value` | case | pass | pass |
| R2 | `r02-reread-after-crossing` |  | pass | pass |
| R2 | `r02-reread-after-crossing-bare-value` | case | pass | pass |
| R2 | `r02-write-back-to-last-received` |  | pass | pass |
| R2 | `r02-write-back-to-tree-value` | case | pass | pass |
| R6 | `r06-listen-again-on-path-added` |  | pass | pass |
| R7 | `r07-read-after-listen` |  | pass | pass |
| R7 | `r07-read-after-listen-bare-value` | case | pass | pass |
| R7 | `r07-read-after-listen-websocket` |  | pass | pass |
| R7 | `r07-read-after-listen-websocket-bare-value` | case | pass | pass |
| R8 | `r08-client-name-to-a-server-that-declares-it` |  | pass | pass |
| R8 | `r08-no-client-name-otherwise` |  | pass | pass |
| R9 | `r09-two-http-connections` |  | pass | pass |
| R12 | `r12-mistyped-value-does-not-lose-the-others` | case | pass | pass |
| R13 | `r13-chunked-reply` |  | pass | pass |
| R13 | `r13-host-info-plain` |  | pass | pass |
| R13 | `r13-host-info-without-name` | case | pass | pass |
| R13 | `r13-host-info-without-transport` | case | pass | pass |
| R13 | `r13-osc-port-followed` |  | pass | pass |
| R13 | `r13-path-added` | case | pass | pass |
| R13 | `r13-reply-not-closed` |  | pass | pass |
| R15 | `r15-empty-type-is-read` | case | pass | pass |
| R16 | `r16-any-frame-answers-the-ping` |  | pass | pass |
| R16 | `r16-device-at-rest-is-kept` |  | pass | pass |
| R16 | `r16-silent-device-is-left` |  | pass | pass |
| R18 | `r18-binding-a-writer-writes-nothing` |  | pass | not replayed |
| R18 | `r18-binding-writes-nothing` |  | pass | not replayed |

## Totals

| | pass | fail | n/a | manual | observed |
|---|---|---|---|---|---|
| asio | 39 | 0 | 5 | 4 | 1 |
| classic | 39 | 0 | 5 | 4 | 1 |
| mirror | 30 | 0 | 0 | 0 | 0 |
| prism-oscquery | 69 | 0 | 1 | 4 | 1 |
| ossia-juce | 35 | 0 | 9 | 4 | 1 |

## What fails

### asio

Nothing.


### classic

Nothing.


### mirror

Nothing.


### prism-oscquery

Nothing.


### ossia-juce

Nothing.

