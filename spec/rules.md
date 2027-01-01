<!--
SPDX-FileCopyrightText: 2026 CNRS
SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
SPDX-License-Identifier: MIT
-->

# Rules

What an OSCQuery server and an OSCQuery client do at PRISM, beyond the text of the [OSCQuery proposal](https://github.com/Vidvox/OSCQueryProposal) (Vidvox, commit `e3d8e3b`, "the proposal" below). Each rule was found by a test on a real setup: two tools that both follow the proposal can still disagree on a value, lose one, or loop.

The key words: a rule that says **must** is decided; **convention** marks a behaviour our tools share without a decision; **observation** marks a behaviour that is measured and not decided, written here so that a difference is known and not discovered.

Each rule names its frames: the neutral test cases of [frames/](frames/README.md), which any implementation can replay. `server/` frames test a server, `client/` frames test a client. A frame marked *case* checks one precise situation in which an implementation was found to differ; where its expected result does not follow from a decided rule, the frame says so in its `note`.

Vocabulary. The **server** publishes the tree and holds the values. A **client** reads the tree, listens to values and writes values. The **host** is the application around either of them: the patch, the scene, the plugin. A **writer** is the client a value came from. A **tick** is the host's unit of time, a frame or a scheduler slice, when it has one.

## R1. No echo

A value that a server received and applied must not be sent back to its writer. The server relays it to the other clients that listen to the address.

- The writer is the WebSocket connection the value came from, or, for a value received over UDP, the WebSocket client that declared this UDP source: `START_OSC_STREAMING` carries `LOCAL_SERVER_PORT`, where the client receives, and `LOCAL_SENDER_PORT`, where its values leave from. The server matches the IP address and the sender port.
- A client must declare the port its values really leave from.
- A client must not need an echo: it holds the value it wrote. A client that drops a received value because it equals the one it just wrote (a loop guard) must still follow a server that comes back to that value after another one.

Frames: `server/r01-json-write-no-echo` (case), `server/r01-no-echo-udp`, `server/r01-no-echo-websocket`, `client/r01-value-coming-back-is-followed` (case).

## R2. Crossed writes: the server is the authority

Two writers on one address at the same moment can end disagreeing, each on the other's value.

- When a value a server receives crosses a value it has just sent to that writer on the same address, the server must send its final value back to that writer, and only in that case (R1 otherwise).
- This must hold for every write of a burst: after the last write, the writer and the server hold the same value.
- A client facing a server that does not arbitrate must read the value again (`?VALUE`) shortly after a crossing, that is when a value arrives on an address it has just written. It must still do so when it was stalled right after its write.
- A client must not drop the value an arbitrating server sends back because it equals the value the client wrote.
- A write back to the last value received is still a write: a client must not skip sending a local change because it equals the last value it received, since the server may have moved on. A client may filter only the repeat of its own last write, and never a call (R19).

The time during which a received value is taken as crossing a sent one is not decided: it is 100 ms in the servers of this repository, and ten ticks in prism-oscquery. The frames write within a few milliseconds of the value they cross, or more than a second after it. No frame stalls a client: that takes a hook inside the client, which a frame does not have.

Frames: `server/r02-crossing-answered`, `server/r02-crossing-burst` (case), `server/r02-crossing-deferred-host` (case; needs `host.deferred_writes`), `server/r02-no-crossing-no-answer`, `client/r02-arbitration-value-kept`, `client/r02-late-answer-does-not-undo-a-newer-value-bare-value` (case), `client/r02-late-answer-does-not-undo-a-newer-value` (case), `client/r02-reread-after-crossing-bare-value` (case), `client/r02-reread-after-crossing`, `client/r02-write-back-to-last-received`, `client/r02-write-back-to-tree-value` (case).

## R3. A control in hand ignores what comes back (convention)

While a user moves a control, a value received for it is not applied to the control: Max `@hold <ms>`, 0.5 s after the last change by hand in the TouchDesigner component and in prism-oscquery. Not decided as a rule; the frame documents what a server whose host declares a control "in hand" does on the wire.

Frames: `server/r03-in-hand` (needs `host.touch`).

## R4. 400, 204, 404 and `{}`

For `GET <path>?<ATTRIBUTE>`:

- **404**: no node at `<path>`.
- **400**: the attribute is neither in the proposal nor declared in the server's `EXTENSIONS`. One such attribute makes the whole request a 400, whatever else the query holds, `HOST_INFO`, `PEERS` or `HTML` as well as a node attribute.
- **204**, with no body: the attribute is in the proposal and this server does not serve it.
- **200** and `{}`: the server serves the attribute and this node does not have it.
- **200** and `{"<ATTRIBUTE>": ...}` otherwise.

R4 covers the queries of the proposal, `HTML` among them, plus `HOST_INFO` and `PEERS`. It does not cover `ADD_NODE`, `REMOVE_NODE` and `RENAME_NODE`: they are extensions of ossia, absent from the proposal, and `ADD_NODE` carries in the same query the attributes of the node to create, `NAME` among them, so the other keys of such a query are not attributes asked for. What a server answers to them, with or without a key it does not know, is outside this rule.

Frames: `server/r04-attribute-absent-from-node`, `server/r04-attribute-not-served-204`, `server/r04-host-info-with-unknown-attribute` (case), `server/r04-html-with-unknown-attribute` (case), `server/r04-lower-case-attribute` (case), `server/r04-missing-path-404`, `server/r04-one-unknown-attribute-400`, `server/r04-peers-with-unknown-attribute` (case), `server/r04-unknown-attribute-400`.

## R5. `ACCESS` is enforced by the server

The rule holds when the server applies `ACCESS`: `set_apply_access(true)` on the OSCQuery servers of libossia, on by default in the PRISM fork, off by default in ossia, where clients write and read every parameter.

- A parameter whose `ACCESS` is 1 (read only) must not be written by any OSC sender, over the WebSocket or over UDP: the server keeps its value.
- The value of a parameter whose `ACCESS` is 2 (write only) must not be read: not by `?VALUE`, not in the tree, not by `LISTEN`. The calls of a function whose `LISTEN_CALLS` is `true` are not a value: `LISTEN` gives them (R20), and nothing else does.

Frames: `server/r05-read-only-not-written`, `server/r05-write-only-not-in-tree` (case), `server/r05-write-only-not-streamed` (case), `server/r05-write-only-value-query`.

## R6. `LISTEN` is strict, `IGNORE` stops

A client receives the values of the addresses it listens to, and the calls of the functions it listens to (R20), and no other. `LISTEN` is per address (the proposal: listening to `/foo` does not give `/foo/bar`). `IGNORE` stops the stream of that address. A renamed node keeps its listeners under its new address (the proposal, `PATH_RENAMED`), and a rename must not touch the listeners of another node whose name only starts the same. A removed node loses its listeners with it: a node added later at the same address is another one, and a server must not send its values, nor its calls, to who listened to the first. A client that follows an address must send `LISTEN` again when `PATH_ADDED` names it.

Frames: `server/r06-listen-is-per-address`, `server/r06-listen-then-ignore`, `server/r06-nothing-without-listen`, `server/r06-removed-node-loses-listeners` (needs `host.remove`, `host.add`), `client/r06-listen-again-on-path-added`, `server/r06-rename-keeps-listeners` (case; needs `host.rename`), `server/r06-rename-spares-other-nodes` (case; needs `host.rename`).

## R7. A client reads the value again after `LISTEN`

Between the moment a client reads the tree and the moment the server applies its `LISTEN`, a value can change without the client being told. After a `LISTEN`, a client must read the value of the address again: on the WebSocket when the server answers queries there, over HTTP (`GET <path>?VALUE`) otherwise. This does not hold for a function (R20): it has no value to read, and a call made before the server applied the `LISTEN` is not given afterwards.

Frames: `server/r07-value-query-on-websocket` (observation), `client/r07-read-after-listen-bare-value` (case), `client/r07-read-after-listen-websocket-bare-value` (case), `client/r07-read-after-listen-websocket`, `client/r07-read-after-listen`.

## R8. `PEERS` and `CLIENT_NAME`

The extension of [extensions/peers.md](extensions/peers.md). A server that serves it must declare `PEERS` and `CLIENT_NAME` in `EXTENSIONS`. `?PEERS` is asked at the root. A client must send `CLIENT_NAME` only to a server that declares it. A field the server cannot fill is omitted, never `null`.

Frames: `server/r08-client-name-in-peers`, `server/r08-declared-in-extensions`, `server/r08-former-names` (case), `server/r08-unnamed-client-has-no-name`, `client/r08-client-name-to-a-server-that-declares-it`, `client/r08-no-client-name-otherwise`.

## R9. A client opens two HTTP connections at most

A client must not open more than two HTTP connections to a server at a time: one queue for the tree, one for values, `HOST_INFO` and the commands.

Frames: `client/r09-two-http-connections`.

## R10. mDNS

- **R10a, announce and withdraw.** A server announces itself as `_oscjson._tcp` under its name. When it stops it must withdraw the announcement (goodbye packets), and leave no thread nor listener behind. A tool must never announce what it discovered.
- **R10b, announce again.** After a change of network address, a server announces itself again. Decided for prism-oscquery (within 2 s); the servers of this repository leave it to the system's responder.
- **R10c, TTL (observation).** No value is decided: 60 s in prism-oscquery, the system's value (4500 s measured on macOS) for the servers of this repository.
- **R10d, port 5353 (observation).** An implementation that does not go through the system's responder shares UDP port 5353 with it.

Frames: `server/r10a-announced-then-withdrawn` (manual), `server/r10b-announced-again` (manual), `server/r10c-ttl` (manual), `server/r10d-port-5353-shared` (manual).

## R11. Bundles

The values of one tick leave as one OSC bundle, in both directions, and only those that changed. Merging several values of one leaf within a tick is right for a state and wrong for an event: an impulse must never be merged. The values of a tick that do not fit one datagram must all arrive all the same: they leave in several (prism-oscquery cuts at 1400 bytes); how they are cut is not decided.

A bundle that a client writes stays a bundle for the others. The server must relay its values to each client that listens in one bundle, as it sends those of its host:

- each client receives the addresses it listens to, in the order written, and nothing when it listens to none; one message left may go alone, without a bundle;
- the writer receives nothing back (R1), and an impulse is relayed as many times as it was written;
- the time tag is not relayed: the server applied the values when it received them, and what it sends is due immediately;
- what does not fit one datagram leaves in several, in order. When the host sends a value while the bundle is applied, what was already applied leaves first: a listener must not end on the older value.

Several values of one leaf in the bundle: the server may relay them all, in the order written, or the last one only, in the place of any of them. It must relay the last, and a listener must read it last. This is for a value, which is a state: an impulse or a call that is relayed is relayed as many times as it was written. A client must not count the values it receives for a leaf.

Frames: `server/r11-bundle-received-is-applied`, `server/r11-relayed-bundle`, `server/r11-relayed-bundle-over-udp`, `server/r11-relayed-values-of-one-leaf`, `server/r11-relayed-impulses-are-not-merged`, `server/r11-impulses-are-not-merged`, `server/r11-large-tick-over-udp` (case; needs `host.set_many`), `server/r11-only-what-changed` (needs `host.set_many`, `host.tick`), `server/r11-values-of-a-tick-in-one-bundle` (needs `host.set_many`).

## R12. A received value is applied, a local change leaves

A value received for a parameter is applied to it; a change made by the host leaves to every client that listens. A local change must not be lost to a value received in the same tick: afterwards the server and every listener hold the same value. One value a client cannot use (a wrong type) must not make it lose the others of the same packet.

Frames: `server/r12-local-change-and-received-value`, `server/r12-local-change-leaves`, `server/r12-received-is-applied`, `client/r12-mistyped-value-does-not-lose-the-others` (case).

## R13. A tolerant client

A client must:

- ask `?HOST_INFO`, not `?HOST_INFO=1`;
- read a `HOST_INFO` that has no `NAME`, and take UDP as the transport when it has no `OSC_TRANSPORT` (the proposal);
- read chunked HTTP replies, and not wait for the server to close a reply;
- follow the server's `OSC_PORT` on every connection;
- read a path named by `PATH_ADDED`, which carries an address and no description.

Frames: `client/r13-chunked-reply`, `client/r13-host-info-plain`, `client/r13-host-info-without-name` (case), `client/r13-host-info-without-transport` (case; needs `client.udp`), `client/r13-osc-port-followed` (needs `client.udp`), `client/r13-path-added` (case), `client/r13-reply-not-closed`.

## R14. Values served

A boolean is served as `true` or `false`. A tree is always valid JSON: a value that is not a finite number never reaches it. `EXTENDED_TYPE` is written once for a parameter that has a unit, and a type and a unit that do not go together are refused; no frame covers `EXTENDED_TYPE` yet.

Frames: `server/r14-boolean`, `server/r14-not-finite-keeps-json-valid` (case).

## R15. Two differences kept

Two answers differ between the servers of this repository and prism-oscquery and are kept as they are; a client must read both.

- `?VALUE` of an impulse: `{"VALUE": null}` here, `{}` in prism-oscquery.
- A parameter that has no OSC type (a map): `"TYPE": ""` and `"VALUE": null` here.

Frames: `server/r15-impulse-value`, `client/r15-empty-type-is-read` (case).

## R16. A device gone is seen by its silence

A device can go without closing its connection: its machine off, its cable out, its application stopped while the system still holds the socket. A client must see it, and must not take a device at rest, which sends nothing for a long time, for a device gone.

- A client pings the device on its WebSocket every 5 s.
- A client takes the device for gone only after 15 s without any frame received from it on the WebSocket. Any frame counts, not only the pong: a device at rest answers the ping, a busy device sends its values, a device gone says nothing.
- A device answers the pings (RFC 6455, 5.5.2).

How a client then closes the connection, and whether it connects again, is not decided here.

Frames: `client/r16-any-frame-answers-the-ping`, `client/r16-device-at-rest-is-kept`, `client/r16-silent-device-is-left`.

## R17. A client's write does not restart the interval

A server may cap the rate at which the values of its host leave: one value of a parameter per interval of time at most, the first one at once, a value that comes during the interval held until its end, the last one always sent. When a client writes a parameter, a server that caps its rate:

- must drop the value of the host it holds for that parameter: it is older than the write, and sending it would undo the write;
- must keep the interval running: the next value of the host waits for the end of the interval opened by the last value of the host that left, as if the write had not come.

`ossia::rate_cap` of this repository does both with `drop(key)`. `reset(key)` would end the interval as well, and the next value of the host would leave at once.

The asio and classic servers of this repository and the server of prism-oscquery 0.6.0 do not cap their rate: the rule does not apply to them. ossia-juce caps its rate and follows the rule from 0.2.0; in 0.1.0, after a client's write, the next value of its host left at once.

Frames: `server/r17-write-keeps-the-interval`, `server/r17-write-drops-the-held-value`. They need `host.interval`: the runner sets an interval of 2 s, long enough for a value that waits to be told from one that leaves at once.

## R18. Binding writes nothing

A client sends a value to the server only when the user or the host changes it. Binding a leaf of the server to a control of the host (a channel in TouchDesigner, a slot of a plugin, an `ossia.remote` in Max, a `Remote` in Unity) must send no value, and neither must opening a session again. None of these is a change, and none leaves:

- a value the client reads, in the tree or after its `LISTEN` (R7), or receives from the server: it is applied (R12), the first one like the others;
- the value the control of the host held before the binding;
- the last value the client wrote before its session closed.

Moving a binding to another control, or exchanging the bindings of two controls, by a command of the user (the menu of a plugin, for instance) is a change of the user, not a binding: the value it gives a control leaves like any other change.

Frames: `client/r18-binding-writes-nothing`, for a client that follows the leaf it binds, and `client/r18-binding-a-writer-writes-nothing` (needs `client.bind`), for a client that writes and follows no value, such as a slot of a plugin. After each binding they wait 2 s for a value that must not come, several ticks of any host, and they check that a change of the host still leaves.

## R19. A call is sent, every call

A **function** is a node that a client calls, with arguments or none, and that holds no value. In the tree it is a node of `ACCESS` 2, with no `VALUE`, whose `TYPE` gives the type tags of its arguments, one per argument (`f`, `ff`, `fis`), or `I` when it takes none. A setting that can only be written reads the same: the tree does not tell one from the other, unless the server declares `LISTEN_CALLS` (R20).

A client has two gestures, and its host chooses which one it makes:

- **Writing a setting.** A write is a state, and the last value is the one that counts: the client may send only the last value of a tick, and may filter the repeat of its own last write (R2). This holds for every setting, one of `ACCESS` 2 with no `VALUE` included.
- **Calling a function.** A call is an event, not a state: two identical calls are two calls.

What follows is about calls, not about every write to a node of `ACCESS` 2 with no `VALUE`.

- A client must send every call, one message per call, in the order the calls were made. It must not leave out a call because it equals the one before (the filter R2 allows is for a write), nor keep only the last call of a tick. The calls of one tick may leave in one bundle (R11), each one in it.
- This must hold whatever the types of the arguments, several types in one call included.
- A server must give its host every message it receives on a function, in the order received, two identical ones included, whether the messages come one by one over UDP, several in one bundle, or on the WebSocket.

Frames: `client/r19-identical-calls`, `client/r19-identical-calls-of-a-listener` (case), `client/r19-identical-calls-in-a-row`, `client/r19-different-calls-in-a-row`, `client/r19-calls-of-mixed-types`, `client/r19-calls-without-arguments`, `server/r19-function-in-the-tree`, `server/r19-calls-over-udp`, `server/r19-calls-in-a-bundle`, `server/r19-calls-on-the-websocket`, `server/r19-calls-of-mixed-types`, `server/r19-calls-without-arguments`. The `client/r19-*` frames need `client.call`, and the `server/r19-calls-*` frames `host.calls`.

## R20. A function is listened to

A client that listens to a function receives the calls the others make. This is optional, and declared: a server that does not declare it is unaffected, and follows R5 as it is.

**Declaration.** One name, `LISTEN_CALLS`, in two places:

- in the `EXTENSIONS` of `HOST_INFO`, `"LISTEN_CALLS": true`: the server follows this rule;
- on a node, as an attribute: the node is a function (R19). `true`: its calls can be listened to. `false`: they cannot. The host of the server chooses, function by function.

A server that declares it in `EXTENSIONS` must give the attribute, `true` or `false`, to every function, and must not give it to a setting, one that can only be written included. The node keeps its `ACCESS` 2 and has no `VALUE`.

**The server.**

- It must send every call it accepts on a function whose `LISTEN_CALLS` is `true` to each client that listens to that address, its author excepted (R1 says who the author is), with the arguments its host is given.
- Its host may call the function too. That call is accepted as it is made, and has no author among the clients: it goes to every client that listens.
- **A call is sent on when it is accepted.** A host that does not judge the calls accepts each one as it is received: the server sends it on at once, without waiting for the host to apply it. A host that judges them is given each call, then says of each one whether it is accepted or refused: the server must send nothing before that, and must send the call on once it is accepted.
- A call refused, by the host or by the server itself, must be sent to nobody. The server must count the calls refused and give the count to its host. The author is not told. A host that wants other arguments than those received refuses the call and makes its own.
- The server must hold up to 4096 calls that wait for the answer of the host, all functions and all clients together, and no more. A call that arrives while 4096 wait is refused by the server, and counted; those that wait keep their place.
- Calls leave in one order, the same for every listener: the order in which they were accepted, those of the host in their place. For a host that does not judge, it is the order in which the server received them.
- A call is not a value. It must not be merged with another, nor left out because it equals the one before; an interval between values (R17) does not hold it; and R2 does not apply: a call that crosses another is not sent back to its author. Calls received in one bundle, or in one tick, may leave in one bundle, each one in it (R11). A call leaves when it is accepted, so not always in the bundle of the values written with it.
- A call without arguments may leave with the type tag `I` or with none: a client reads both (R21).
- Nothing is kept for later: a call is given to who listens when it is accepted, and to nobody afterwards, not by `LISTEN`, not in the tree, not by `?VALUE`.

**A client too slow.** The calls that wait to leave for a client are held in a queue of bounded size. When it is full, the server must leave out the calls that do not fit, keep the order of the others, count what it left out for that client, and tell its host. A server that serves `PEERS` also gives the count, as `CALLS_LOST` ([extensions/peers.md](extensions/peers.md)). The size of the queue is not decided here. What the network loses over UDP, the server does not see and cannot count: a client that must not miss a call listens over the WebSocket, that is without `START_OSC_STREAMING`.

**The client.**

- It must send `LISTEN` for a function only to a server that declares `LISTEN_CALLS`, and only where the attribute is `true`.
- It must give its host every call it receives, in order, identical ones included.
- It must not send a received call back to the server, and must not take a `LISTEN`, nor what it reads in the tree, for a call.
- It does not see its own calls come back. It cannot tell from what it receives whether the call of another came before or after its own, nor whether its own was refused. Nothing in the tree says whether the host judges the calls, and nothing changes for a client.

Frames: `server/r20-accepted-calls-in-the-order-of-acceptance`, `server/r20-call-goes-to-the-other-listeners`, `server/r20-call-of-mixed-types`, `server/r20-call-of-the-host`, `server/r20-call-without-arguments`, `server/r20-calls-to-judge-are-bounded`, `server/r20-crossing-calls-are-not-arbitrated` (case), `server/r20-declared-in-extensions-and-on-the-node`, `server/r20-every-call-in-order`, `server/r20-identical-calls-apart`, `server/r20-identical-calls-judged-apart`, `server/r20-ignore-stops`, `server/r20-judged-call-goes-to-who-listens-then` (case), `server/r20-judged-call-waits-for-the-host`, `server/r20-no-echo-over-udp`, `server/r20-not-listened-to`, `server/r20-nothing-to-read-back`, `server/r20-refused-call-goes-to-nobody`, `server/r20-relayed-before-the-host-applies` (case), `client/r20-every-call-reaches-the-host`, `client/r20-listening-is-not-a-call`, `client/r20-no-listen-to-a-function-that-is-not-listened-to`, `client/r20-no-listen-to-a-server-that-does-not-declare-it`, `client/r20-received-call-is-not-sent-back`. The `server/` frames need `host.listen_calls`, some also `host.calls`, `host.deferred_writes` or `host.judged_calls`; the `client/` frames need `client.listen_calls`. No frame covers a client too slow. The two servers of libossia follow this rule (`host.deferred_writes` does not apply to them), and so does its client.

## R21. The two type tags of an impulse

A client must read an impulse with the type tag `I` and one with no type tag (`,`): a server may send either.

Frame: `client/r21-both-type-tags-are-read`.

## Found by the frames, not decided

Differences the frames brought out, on which no rule is decided, or decided for one implementation only. Each frame says in its `note` what is proposed and what is decided.

- **A `VALUE` as an array or bare.** The proposal gives `VALUE` as an array, `{"VALUE": [0.5]}`, and prism-oscquery serves it so. The servers of this repository give the bare value of a parameter of one value, `{"VALUE": 0.5}`. A client meets both, in the tree and in the answer to a value query. Frames: the `client/r02-*` and `client/r07-*` frames, each with a twin `-bare-value`.
- **A node added where another was removed.** Whether a client that listened to the removed node receives the values of the new one. Frame: `server/r06-removed-node-loses-listeners`.
- **An attribute in lower case.** Whether `?value` is `?VALUE`, or an unknown attribute. Frame: `server/r04-lower-case-attribute`.
- **The former names** `?PRISM_CONNECTIONS` and `PRISM_NAME`: removed from the servers of this repository, still answered and declared by prism-oscquery. Frame: `server/r08-former-names`.
