<!--
SPDX-FileCopyrightText: 2026 CNRS
SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
SPDX-License-Identifier: MIT
-->

# Conformance

What each implementation gives on each frame of [frames/](frames/README.md), rule by rule ([rules.md](rules.md)).

Replayed on 2026-11-27 on macOS 15.7.7 arm64, frames of spec 1.0.0, both runners on the loopback.

- **asio**, **classic**, **mirror**: the two servers and the client of this repository, with the sources of 2.1.0+prism.20, replayed by `tests/Network/SpecFramesTest.cpp`. asio is the server of the Max and Unity packages, classic the server of the C API.
- **prism-oscquery**: prism-oscquery 0.6 (branch `prism/0.6` at `c699d65`), its server `OscQueryServer` and its client `OscQueryClient`, Python 3.12 and 3.11 (same results), replayed by its `tests/spec/`.

`pass`: every step passed. **fail**: a step failed; the reason is under [What fails](#what-fails). `pass or` **fail**: a race makes the frame fail on some runs only. `n/a`: the adapter of that implementation cannot give what the frame needs, named after the colon. `manual`: a procedure followed by hand, replayed by no runner. `observed: yes` or `no`: an observation, which judges nothing. A frame marked *case* checks one situation in which implementations were found to differ; where its expected result is proposed and not decided, the frame says so in its `note`, and a failure there is a difference to settle, not yet a fault.

This table is the record of one replay; the lists the runners check on every run are `tests/Network/SpecFramesKnown.json` here and `tests/spec/known_gaps.json` in prism-oscquery.

## Servers

| Rule | Frame | | asio | classic | prism-oscquery |
|---|---|---|---|---|---|
| R1 | `r01-json-write-no-echo` | case | **fail** | **fail** | pass |
| R1 | `r01-no-echo-udp` |  | pass | pass | pass |
| R1 | `r01-no-echo-websocket` |  | pass | pass | pass |
| R2 | `r02-crossing-answered` |  | pass | pass | pass |
| R2 | `r02-crossing-burst` | case | **fail** | **fail** | pass |
| R2 | `r02-crossing-deferred-host` | case | n/a: host.deferred_writes | n/a: host.deferred_writes | pass |
| R2 | `r02-no-crossing-no-answer` |  | pass | pass | pass |
| R3 | `r03-in-hand` |  | n/a: host.touch | n/a: host.touch | pass |
| R4 | `r04-attribute-absent-from-node` |  | pass | pass | pass |
| R4 | `r04-attribute-not-served-204` |  | pass | pass | pass |
| R4 | `r04-host-info-with-unknown-attribute` | case | **fail** | **fail** | pass |
| R4 | `r04-lower-case-attribute` | case | pass | pass | pass |
| R4 | `r04-missing-path-404` |  | pass | pass | pass |
| R4 | `r04-one-unknown-attribute-400` |  | pass | pass | pass |
| R4 | `r04-unknown-attribute-400` |  | pass | pass | pass |
| R5 | `r05-read-only-not-written` |  | pass | pass | pass |
| R5 | `r05-write-only-not-in-tree` | case | **fail** | **fail** | pass |
| R5 | `r05-write-only-not-streamed` | case | **fail** | **fail** | pass |
| R5 | `r05-write-only-value-query` |  | pass | pass | pass |
| R6 | `r06-listen-is-per-address` |  | pass | pass | pass |
| R6 | `r06-listen-then-ignore` |  | pass | pass | pass |
| R6 | `r06-nothing-without-listen` |  | pass | pass | pass |
| R6 | `r06-removed-node-loses-listeners` | case | **fail** | **fail** | pass |
| R6 | `r06-rename-keeps-listeners` | case | **fail** | **fail** | pass |
| R6 | `r06-rename-spares-other-nodes` | case | pass | pass | pass |
| R7 | `r07-value-query-on-websocket` | observation | observed: yes | observed: yes | observed: yes |
| R8 | `r08-client-name-in-peers` |  | pass | pass | pass |
| R8 | `r08-declared-in-extensions` |  | pass | pass | pass |
| R8 | `r08-former-names` | case | pass | pass | n/a: no step applies to this server: step 1 not replayed: EXTENSIONS declares PRISM_CONNECTIONS |
| R8 | `r08-unnamed-client-has-no-name` |  | pass | pass | pass |
| R10 | `r10a-announced-then-withdrawn` | manual | manual | manual | manual |
| R10 | `r10b-announced-again` | manual | manual | manual | manual |
| R10 | `r10c-ttl` | manual | manual | manual | manual |
| R10 | `r10d-port-5353-shared` | manual | manual | manual | manual |
| R11 | `r11-bundle-received-is-applied` |  | pass | pass | pass |
| R11 | `r11-impulses-are-not-merged` |  | pass | pass | pass |
| R11 | `r11-large-tick-over-udp` | case | pass | pass | pass |
| R11 | `r11-only-what-changed` |  | n/a: host.tick | n/a: host.tick | pass |
| R11 | `r11-values-of-a-tick-in-one-bundle` |  | pass | **fail** | pass |
| R12 | `r12-local-change-and-received-value` |  | pass or **fail** | pass or **fail** | pass |
| R12 | `r12-local-change-leaves` |  | pass | pass | pass |
| R12 | `r12-received-is-applied` |  | pass | pass | pass |
| R14 | `r14-boolean` |  | pass | pass | pass |
| R14 | `r14-not-finite-keeps-json-valid` | case | pass | pass | pass |
| R15 | `r15-impulse-value` |  | pass | pass | pass |

## Clients

| Rule | Frame | | mirror | prism-oscquery |
|---|---|---|---|---|
| R1 | `r01-value-coming-back-is-followed` | case | pass | pass |
| R2 | `r02-arbitration-value-kept` |  | pass | pass |
| R2 | `r02-late-answer-does-not-undo-a-newer-value` | case | pass | pass |
| R2 | `r02-late-answer-does-not-undo-a-newer-value-bare-value` | case | **fail** | pass |
| R2 | `r02-reread-after-crossing` |  | **fail** | pass |
| R2 | `r02-reread-after-crossing-bare-value` | case | pass | pass |
| R2 | `r02-write-back-to-last-received` |  | pass | pass |
| R2 | `r02-write-back-to-tree-value` | case | pass | pass |
| R7 | `r07-read-after-listen` |  | **fail** | pass |
| R7 | `r07-read-after-listen-bare-value` | case | pass | pass |
| R7 | `r07-read-after-listen-websocket` |  | **fail** | pass |
| R7 | `r07-read-after-listen-websocket-bare-value` | case | pass | pass |
| R8 | `r08-client-name-to-a-server-that-declares-it` |  | pass | pass |
| R8 | `r08-no-client-name-otherwise` |  | pass | pass |
| R9 | `r09-two-http-connections` |  | pass | pass |
| R12 | `r12-mistyped-value-does-not-lose-the-others` | case | pass | pass |
| R13 | `r13-chunked-reply` |  | pass | pass |
| R13 | `r13-host-info-plain` |  | **fail** | pass |
| R13 | `r13-host-info-without-name` | case | **fail** | pass |
| R13 | `r13-host-info-without-transport` | case | **fail** | pass |
| R13 | `r13-osc-port-followed` |  | pass | pass |
| R13 | `r13-path-added` | case | **fail** | pass |
| R13 | `r13-reply-not-closed` |  | pass | pass |
| R15 | `r15-empty-type-is-read` | case | **fail** | pass |

## Totals

| | pass | fail | n/a | manual | observed |
|---|---|---|---|---|---|
| asio | 29 | 8 | 3 | 4 | 1 |
| classic | 29 | 8 | 3 | 4 | 1 |
| mirror | 15 | 9 | 0 | 0 | 0 |
| prism-oscquery | 63 | 0 | 1 | 4 | 1 |

## What fails

### asio

- `server/r01-json-write-no-echo`: A value written as JSON in a text frame is sent back to its writer.
- `server/r02-crossing-burst`: Of two writes that cross a value of the server, only the first is answered: the writer is left on its first value while the server holds the second.
- `server/r04-host-info-with-unknown-attribute`: HOST_INFO is answered whatever else the query holds.
- `server/r05-write-only-not-in-tree`: The tree gives the VALUE of a write-only parameter.
- `server/r05-write-only-not-streamed`: A value written to a write-only parameter is relayed to the clients that listen to it.
- `server/r06-removed-node-loses-listeners`: A client that listened to a removed node receives the values of a node added later at the same address. What is expected here is proposed, not decided.
- `server/r06-rename-keeps-listeners`: After a container is renamed, the clients that listened to the parameters below it receive nothing under the new address.
- `server/r12-local-change-and-received-value`: Intermittent: a value written by a client while the host changes the same parameter is checked against what was sent to that client before it is applied; when the host's change falls between the two, the crossing is not seen, the writer gets no answer and is left on the host's value while the server holds the writer's.

### classic

- `server/r01-json-write-no-echo`: A value written as JSON in a text frame is sent back to its writer.
- `server/r02-crossing-burst`: Of two writes that cross a value of the server, only the first is answered: the writer is left on its first value while the server holds the second.
- `server/r04-host-info-with-unknown-attribute`: HOST_INFO is answered whatever else the query holds.
- `server/r05-write-only-not-in-tree`: The tree gives the VALUE of a write-only parameter.
- `server/r05-write-only-not-streamed`: A value written to a write-only parameter is relayed to the clients that listen to it.
- `server/r06-removed-node-loses-listeners`: A client that listened to a removed node receives the values of a node added later at the same address. What is expected here is proposed, not decided.
- `server/r06-rename-keeps-listeners`: After a container is renamed, the clients that listened to the parameters below it receive nothing under the new address.
- `server/r11-values-of-a-tick-in-one-bundle`: The server of the C API has no bundle of its own for push_bundle(std::span<bundle_element>): the values of a tick leave one by one.
- `server/r12-local-change-and-received-value`: Intermittent: a value written by a client while the host changes the same parameter is checked against what was sent to that client before it is applied; when the host's change falls between the two, the crossing is not seen, the writer gets no answer and is left on the host's value while the server holds the writer's.

### mirror

- `client/r02-late-answer-does-not-undo-a-newer-value-bare-value`: The answer to a value read after a crossing is applied although a newer value arrived while it was on its way: the client goes back to the older value, until a later read, if it makes one, brings the newer one.
- `client/r02-reread-after-crossing`: The answer to a value query is applied only when VALUE is a bare value: the array of the proposal, [0.25], is ignored for a parameter of one value.
- `client/r07-read-after-listen`: The answer to a value query is applied only when VALUE is a bare value: the array of the proposal, [0.75], is ignored for a parameter of one value.
- `client/r07-read-after-listen-websocket`: The answer to a value query is applied only when VALUE is a bare value: the array of the proposal, [0.75], is ignored for a parameter of one value.
- `client/r13-host-info-plain`: The client asks /?HOST_INFO=1.
- `client/r13-host-info-without-name`: A HOST_INFO that has no NAME is not taken as one: the client does not name itself.
- `client/r13-host-info-without-transport`: Without OSC_TRANSPORT the client does not start OSC streaming and writes on the WebSocket.
- `client/r13-path-added`: The node named by PATH_ADDED is created empty and never read.
- `client/r15-empty-type-is-read`: Reading a node whose TYPE is empty and whose VALUE is null ends the process (signal 11).

### prism-oscquery

Nothing.

