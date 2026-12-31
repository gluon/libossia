<!--
SPDX-FileCopyrightText: 2026 CNRS
SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
SPDX-License-Identifier: MIT
-->

# Conformance

What each implementation gives on each frame of [frames/](frames/README.md), rule by rule ([rules.md](rules.md)).

The columns asio, classic and mirror were replayed on 2026-12-31 with the frames of spec 1.5.0, on macOS arm64, on Linux x86_64 and on Windows x64, with the same results on the three, on the loopback. The columns ossia-juce and prism-oscquery are older, as said below.

- **asio**, **classic**, **mirror**: the two servers and the client of this repository, with the sources of `prism/prism29` at `e43ecba`, which are those of `2.1.0+prism.29` for OSCQuery, replayed by `tests/Network/SpecFramesTest.cpp`. asio is the server of the Max and Unity packages, classic the server of the C API. The mirror has one gesture, `push_value`: its adapter writes a setting and calls a function with it.
- **ossia-juce**: the JUCE module of this repository (`src/ossia-juce`), replayed on 2026-12-20 with the frames of spec 1.3.0, on macOS and on Linux, with the sources of branch `prism/prism24` at `f88a158`. The runner is `tests/Network/SpecFramesTest.cpp` built again with the adapter `tests/Juce/JuceSpecAdapter.hpp` (`ossia_JuceSpecFramesTest`). The tree of each frame becomes the JUCE parameters of a processor; "host set" is a host changing a parameter from its own thread, and the writes of clients are applied later on the message thread, which the adapter can hold (host.deferred_writes). JUCE has no write-only parameter: the adapter makes a write-only number a value node of the module (`add_value` with `access::write`). An impulse a client and the host both send has no equivalent (a trigger of the module goes from clients to the audio thread only): those frames are n/a, as are those that need host.set_many, host.touch, host.rename or host.remove, which the adapter does not offer. A trigger of the module (`add_trigger`) is a function of R19, with no argument or with 1 to 4 floats: the adapter does not make one yet, and the frames of R19 are not replayed.
- **prism-oscquery**: prism-oscquery 0.6.0 (branch `prism/spec` at `b753e27`, on `main` at `915941c`, frames of `d68cadab`, which are those of `prism/prism.21` at `ed87ff7`), its server `OscQueryServer` and its client `OscQueryClient`, Python 3.11, 3.12, 3.13 and 3.14 with the same results, on 2026-12-01, replayed by its `tests/spec/`. The frames of R17, which came with spec 1.2.0, of R18, which came with spec 1.3.0, of R19, which came with spec 1.4.0, and the relayed bundles of R11 and R21, which came with spec 1.5.0, are newer than that replay.

`pass`: every step passed. **fail**: a step failed; the reason is under [What fails](#what-fails). `pass or` **fail**: a race makes the frame fail on some runs only. `n/a`: the adapter of that implementation cannot give what the frame needs, named after the colon. `manual`: a procedure followed by hand, replayed by no runner. `not replayed`: the frame is newer than the replay of that implementation. For the frames of R20, in every column: no implementation follows the rule yet. `observed: yes` or `no`: an observation, which judges nothing. A frame marked *case* checks one situation in which implementations were found to differ; where its expected result is proposed and not decided, the frame says so in its `note`, and a failure there is a difference to settle, not yet a fault.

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
| R11 | `r11-impulses-are-not-merged` |  | pass | pass | pass | n/a: a trigger of the module is write-only |
| R11 | `r11-large-tick-over-udp` | case | pass | pass | pass | n/a: host.set_many |
| R11 | `r11-only-what-changed` |  | n/a: host.tick | n/a: host.tick | pass | n/a: host.set_many |
| R11 | `r11-relayed-bundle` |  | pass | pass | not replayed | not replayed |
| R11 | `r11-relayed-bundle-over-udp` |  | pass | pass | not replayed | not replayed |
| R11 | `r11-relayed-impulses-are-not-merged` |  | pass | pass | not replayed | not replayed |
| R11 | `r11-relayed-values-of-one-leaf` |  | pass | pass | not replayed | not replayed |
| R11 | `r11-values-of-a-tick-in-one-bundle` |  | pass | pass | pass | n/a: host.set_many |
| R12 | `r12-local-change-and-received-value` |  | pass | pass | pass | pass |
| R12 | `r12-local-change-leaves` |  | pass | pass | pass | pass |
| R12 | `r12-received-is-applied` |  | pass | pass | pass | pass |
| R14 | `r14-boolean` |  | pass | pass | pass | pass |
| R14 | `r14-not-finite-keeps-json-valid` | case | pass | pass | pass | pass |
| R15 | `r15-impulse-value` |  | pass | pass | pass | n/a: a trigger of the module is write-only |
| R17 | `r17-write-drops-the-held-value` |  | n/a: host.interval | n/a: host.interval | not replayed | pass |
| R17 | `r17-write-keeps-the-interval` |  | n/a: host.interval | n/a: host.interval | not replayed | pass |
| R19 | `r19-calls-in-a-bundle` |  | pass | pass | not replayed | not replayed |
| R19 | `r19-calls-of-mixed-types` |  | pass | pass | not replayed | not replayed |
| R19 | `r19-calls-on-the-websocket` |  | pass | pass | not replayed | not replayed |
| R19 | `r19-calls-over-udp` |  | pass | pass | not replayed | not replayed |
| R19 | `r19-calls-without-arguments` |  | pass | pass | not replayed | not replayed |
| R19 | `r19-function-in-the-tree` |  | pass | pass | not replayed | not replayed |
| R20 | `r20-accepted-calls-in-the-order-of-acceptance` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-call-goes-to-the-other-listeners` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-call-of-mixed-types` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-call-of-the-host` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-call-without-arguments` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-calls-to-judge-are-bounded` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-crossing-calls-are-not-arbitrated` | case | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-declared-in-extensions-and-on-the-node` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-every-call-in-order` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-identical-calls-apart` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-identical-calls-judged-apart` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-ignore-stops` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-judged-call-goes-to-who-listens-then` | case | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-judged-call-waits-for-the-host` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-no-echo-over-udp` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-not-listened-to` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-nothing-to-read-back` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-refused-call-goes-to-nobody` |  | not replayed | not replayed | not replayed | not replayed |
| R20 | `r20-relayed-before-the-host-applies` | case | not replayed | not replayed | not replayed | not replayed |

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
| R19 | `r19-calls-of-mixed-types` |  | pass | not replayed |
| R19 | `r19-calls-without-arguments` |  | pass | not replayed |
| R19 | `r19-different-calls-in-a-row` |  | pass | not replayed |
| R19 | `r19-identical-calls` |  | pass | not replayed |
| R19 | `r19-identical-calls-in-a-row` |  | pass | not replayed |
| R19 | `r19-identical-calls-of-a-listener` | case | pass | not replayed |
| R20 | `r20-every-call-reaches-the-host` |  | not replayed | not replayed |
| R20 | `r20-listening-is-not-a-call` |  | not replayed | not replayed |
| R20 | `r20-no-listen-to-a-function-that-is-not-listened-to` |  | not replayed | not replayed |
| R20 | `r20-no-listen-to-a-server-that-does-not-declare-it` |  | not replayed | not replayed |
| R20 | `r20-received-call-is-not-sent-back` |  | not replayed | not replayed |
| R21 | `r21-both-type-tags-are-read` |  | pass | not replayed |

## Totals

| | pass | fail | n/a | manual | observed |
|---|---|---|---|---|---|
| asio | 49 | 0 | 5 | 4 | 1 |
| classic | 49 | 0 | 5 | 4 | 1 |
| mirror | 37 | 0 | 0 | 0 | 0 |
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

