# Changelog

All notable changes to **ossia-prism**, the Max package built from this repository (ossia 2.1.0 for Max plus `ossia.v8connector`), and to **ossia (PRISM)**, the Unity package built from it (`io.ossia.ossia-unity`), are documented in this file. The rest of libossia has no changelog here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/). Versions follow [Semantic Versioning](https://semver.org/) as `UPSTREAM+prism.N`: the ossia version the package is built from, then the number of the ossia-prism release on top of it.

## [2.1.0+prism.30] - 2027-01-01

A client listens to a function and receives the calls of the others: both
servers, the client, and the host may judge each call. `ossia-juce` 0.3.0, on
this version, brings it to a host with a hub.

### Added

- `spec/` 1.6.0: rule R20, a client that listens to a function receives the
  calls the others make, once they are accepted. Optional, and declared by
  `LISTEN_CALLS`. With 24 `r20-*` frames.
- The two OSCQuery servers follow R20 and declare `LISTEN_CALLS`. The host says
  which parameters are functions: `ossia::net::set_listen_calls(node, true)` on
  one that can only be written, or `false` for calls that nobody listens to.
  Each call goes to the clients that listen, its author excepted, whether the
  device echoes or not. `push_value` on a function is a call of the host. A
  write-only parameter without this attribute is a setting, as before; a
  write-only impulse without it is served with `LISTEN_CALLS` false.
- A host can judge the calls: `set_call_judge`, then `accept_call` or
  `refuse_call`, from any thread. Nothing is sent nor applied before. 4096 calls
  wait at most, 5 s each; the others are refused. `calls_refused()` counts them.
  The judge gets the arguments as written, out of `RANGE` included, the client
  and the time the call arrived; it can be asked for some functions only.
  `client_endpoint()` gives the address and the port of a client.
- The client of this library (`ossia.client`, the C API, Unity) follows R20: a
  function that is listened to is asked for with `LISTEN` when the server
  declares `LISTEN_CALLS` and the function says true, and the host gets every
  call, identical ones included.
- `message_origin_identifier::written`: the two OSCQuery servers give
  `echo_incoming_message` the value as the client wrote it, before it is
  converted to the type of the parameter and before `RANGE` and `CLIPMODE`, for
  a host that judges writes.
- A client that reads too slowly loses calls, not its connection:
  `calls_lost()` counts them, and `CALLS_LOST` in `?PEERS` for each client.
  `set_calls_queue_limit` sets the bytes of calls that may wait, 16 MiB by
  default.

### Behavior changes

- The client no longer sends `LISTEN` for a parameter that can only be written,
  nor reads it again, unless it is a function to listen to: a server that
  follows `ACCESS` gave nothing for it.

### Fixed

- A value a client writes as JSON on the WebSocket, `{"/address": value}`, is
  clipped to `RANGE` as `CLIPMODE` says, as it is over OSC. The parameter took
  it out of range. Both servers.
- A host that writes the attributes of a node on one thread while a client
  writes to that node in a bundle: since prism.29, the server read them at the
  same time, and could crash. It keeps apart what it needs to read. Both
  servers.

## [2.1.0+prism.29] - 2026-12-31

What a client writes in one bundle reaches the others in one bundle. A program
survives the loss of its connection to the mDNS service, on Linux and on
Windows.

### Behavior changes

- The two OSCQuery servers relay in one bundle what a client writes in one
  bundle. Each other client gets the values it listens to, in the order written,
  in bundles of at most 1400 bytes, over UDP as on the WebSocket; one value left
  for a client goes alone. They relayed one message per value. Two values of one
  parameter both leave, and two impulses too. The writer gets nothing back, the
  time tag is not relayed, and one `critical` value sends the whole bundle over
  the WebSocket. There is no timer: the relay leaves once the bundle is applied,
  or before the next value the host sends. The host sees what it saw, one call
  per value. A bundle that another protocol of the device receives (OSC, Minuit)
  is still relayed value by value.
- What this costs a client that receives with the OSC module of JUCE
  (`juce_osc`, tried in 9.0.6): it refuses whole a bundle that holds a boolean,
  and now loses the values another client wrote beside one, which came one by
  one. It lost them already in the bundles of the host. An impulse alone or
  relayed keeps the form it had, with no type tag, which that module reads.

### Added

- `spec/` 1.5.0: rule R11 says how the bundle of a client is relayed, with four
  `server/r11-relayed-*` frames; rule R21, a client reads an impulse with
  the type tag `I` or with none, with a `client/r21-*` frame. R20 is reserved.

### Fixed

- Linux: a program that browses the network over Avahi was aborted when the
  daemon went away (a restart, an update). Browsing gives an error, and the same
  object can browse again once the daemon is back. Windows: `browse()` never
  returned once the connection to the Bonjour service was lost; it gives an
  error, and can be called again. Tried by cutting the connection of the
  program, three times on each system, not by stopping the services themselves.
  Servus is now taken from `gluon/Servus-ossia`: the branch proposed by ossia's
  maintainer in jcelerier/Servus-ossia#3, not merged yet, and our correction for
  Bonjour, to be proposed there.

### Known issues

- `ThreadSanitizer` reports one data race inside `libdbus` when two threads make
  their first Avahi connection at once. `libdbus` is not built for it, and the
  report is probably false; it is not proved.

## [2.1.0+prism.28] - 2026-12-30

A node can be removed while a client uses it. On Windows, a TCP port has one
server, and libossia starts Winsock itself. Two defects of `ossia.cue` and
`ossia.router` corrected, and the documentation of the Max package, in Max.

### Behavior changes

- Windows: a server given a TCP port another program or server listens on gets
  an error, where both listened and a client reached either. That is the
  WebSocket and HTTP port of the OSCQuery servers and the TCP server of OSC; the
  Socket.IO server, which reports no error, then listens nowhere. macOS and
  Linux did so already. The option is that of ossia (`02449659ace`), here for
  the three servers.
- Windows, built with MSVC: libossia calls `WSAStartup` where it first makes
  what opens a socket (`ossia::net::start_winsock()`), once, and never
  `WSACleanup`. In a DLL, neither its load nor its unload touches Winsock. A
  program that calls `WSAStartup` itself has nothing to change: Windows counts.

### Added

- Reference pages of `ossia.assert`, `ossia.cue`, `ossia.equals`,
  `ossia.monitor`, `ossia.router` and `ossia.search`.
- Help patchers of `ossia.cue` and `ossia.equals`.
- Reference pages, what the objects had and their pages did not: `get` of
  `ossia.parameter`, `ossia.remote`, `ossia.model` and `ossia.view`; `set` of
  `ossia.model` and `ossia.view`; `namespace`, `preset` and `reset` of
  `ossia.view`; `@deferset` of `ossia.remote`; `@feedback` of `ossia.client`;
  `get`, `help`, `osc`, `send_all_values`, `enable_buffering`, `send_buffer`,
  `register`, `@savebi`, `@saveget` and `@saveset` of `ossia.device`; `@type`,
  `@terminal`, `@scope` and `@insensitive` of `ossia.fuzzysearch`; `@type`,
  `@terminal`, `@depth`, `@sort` and `@format` of `ossia.explorer`.
- `spec/` 1.4.0: rule R19, a call is sent, every call. A client has two
  gestures, and its host chooses: it writes a setting (the last value of a tick,
  a repeat may be filtered) or calls a function (each call leaves, in order, two
  identical ones included, none merged within a tick, whatever the types of the
  arguments). The tree does not tell a function from a write-only setting. A
  server gives its host each message a function receives. Six `client/r19-*`
  frames and six `server/r19-*` frames, a client step `call`, a host step
  `expect_calls` and the needs `client.call` and `host.calls` in the format of
  the frames. Nothing changes in the servers nor in the client
  of this repository, which pass them.
- `tests/Max/check_docs.py`: each external has its reference page and its help,
  and the launcher opens each patcher of `examples/`. Without Max.

### Fixed

- A server no longer crashes when its host removes a node, or its parameter,
  while a client writes to it or reads it (OSC, Minuit, OSCQuery over UDP, HTTP
  and WebSocket), nor a mirror when values arrive for a node it removes. The
  thread that handles a message declares that it reads the tree
  (`ossia::net::tree_reading`); what is removed meanwhile leaves the tree, and
  its observers are told, at once, but its memory is freed after the message.
  Neither thread waits for the other. The callback of a removed parameter may
  still end, for a message that came before the removal, when the removal
  returns. The nodes of MIDI and Phidgets devices are freed at once, as before.
- Windows, built with MSVC: in a program that does not call `WSAStartup`, the
  asio OSCQuery server, the WebSocket client, the mirror and the resolution of
  names work, where every socket failed with the error 10093. The server of the
  C API did not fail: oscpack starts Winsock for it. ossia had kept asio from
  starting Winsock while a DLL loads, which could block its host, and started it
  in `ossia::context` (2018, `cb8f3666ded`); that call went with a build fix
  (2021, `a368ac8f737`).
- `ossia.cue`: Max no longer freezes when a node is created in the device after
  the recall of a cue that holds nothing (`Init` before `update Init`, a name
  that does not exist) or after `selection/remove /`.
  `namespace_selection::on_node_created` never left its loop. A node created
  below a selected one joins the selection, at any depth.
- `ossia.router`: an address with wildcards takes its messages (`/track.*`,
  `/track.{1..3}`, `/t?rack`), where it took none. An address without wildcard
  is compared as it is written: `/track.1` no longer takes `/trackx1`, and
  `/a+b` takes `/a+b`. What comes out has not changed: the rest of the address,
  without its first `/`.
- `ossia.router` without an argument: an address sent to its right inlet is that
  of its left outlet. It was written out of the memory of the object.
- Extras menu, `ossia-prism examples`: it opens the seven example patchers of
  the package, where it opened the three of `ossia.v8connector`. Nothing in Max
  led to `ossia.panel.maxpat`.
- `ascii85` decoding (`Protocol.http`, the encodings of the sockets): an encoded
  run of zeroes was decoded into too small a buffer, and written past its end.
  The bound and its tests are those of ossia (`25748d01271`).
- The reference page of `ossia.fuzzysearch` said it was that of
  `ossia.parameter`.

### Known issues

Read in the code of the externals while writing their pages, present in ossia
too, not fixed here. The pages say them.

- `ossia.monitor`: every change comes out as `parameter created`, a node removed
  or renamed too, and its attributes filter nothing.
- `ossia.device`: `enable_buffering` and `send_buffer` act on the first protocol
  whatever the index, and their errors do not reach the Max console.
- `ossia.fuzzysearch`: `@insensitive 1` makes the search tell capital letters
  from small ones; `@scope Absolute` and `@scope Relative` do not restrict it.
- `ossia.search`, `ossia.monitor` and `ossia.fuzzysearch`: the attributes typed
  in the object box are not read.
- `ossia.cue`: `select` and `selection/grab` do nothing, `select_model` does not
  change the selection, and the criterion `@visibility` is ignored.

## [2.1.0+prism.27] - 2026-12-27

The page of another site no longer reaches an OSCQuery server; a test made
stricter, and the texts on the 30 s of the HTTP answers corrected.

### Behavior changes

- OSCQuery servers: a web page of another site is answered 403, over HTTP and
  over the WebSocket, with one line in the log. Pages of this machine and of
  its local network, pages of applications and programs that are not browsers
  are answered as before. A page whose origin is `null`, opened from a file in
  a browser but also a frame any site can make, reads over HTTP and opens no
  WebSocket. `set_allowed_origins()` of the two servers opens others: an
  origin, `"null"`, or `"*"` for every page, as before.
- `ossia.panel.html` and the other pages of a `jweb`, opened from a file, go on
  writing to an `ossia.device`: the origin of such a page is `file://`, that of
  an application, not `null`. Read in Max 9.2.1 on macOS, over HTTP and over the
  WebSocket. The same page in Chrome has the origin `null`: it reads the device
  and no longer writes.
- OSCQuery servers, over HTTP: a `Host` that is a name of the Internet is
  answered 403, as a site can make its name lead to this machine. The short name
  of the machine under any domain, `console.example.org` for `console`, is
  answered to a program and refused to a browser, known by its
  `Accept-Language` or by a `User-Agent` that starts with `Mozilla/`. Addresses,
  names without a dot and names in `.local` are answered to both.
  `[forged-name]` and `[full-name]` of `tests/Network/OSCQueryOriginTest.cpp`.

### Changed

- The comments, the README and this file said that the OSCQuery server gives an
  answer up only when its client is silent. It gives it up when the system has
  taken nothing more of it for 30 s: a client that stops reading, but also one
  that reads too slowly for the system to ask for more. Tried on 2026-12-26 with
  an answer of 64 MiB, client and server on the same machine: a client that
  reads 20 KiB per second is cut on Linux, not on macOS nor on Windows in 100 s;
  one that reads 10 KiB per second is cut on Linux and on macOS, not on Windows;
  none is at 40 KiB per second or more. A client was cut there before
  `2.1.0+prism.25` too, 30 s after the start whatever its pace.
- `[slow-reader]` and `[slow-request]` of `tests/Network/HttpSlowPeerTest.cpp`:
  each operation has a deadline, and the body is counted without the header. An
  answer that missed its last 50 bytes passed, and a server that neither sent
  nor closed hung the test. As ossia did for the same test in
  [ossia#1086](https://github.com/ossia/libossia/pull/1086).

### Fixed

- OSCQuery servers: any page of any site, open in a browser of this machine or
  of its network, could write every parameter: a browser lets it open a
  WebSocket to `127.0.0.1`, and nothing looked at its `Origin`.
  `test_oscquery_web_pages`, `test_oscquery_web_pages_asio` and
  `test_oscquery_web_origin_rule` of `tests/Network/OSCQueryOriginTest.cpp`.

### Known issues

- OSCQuery server: a page served under a name of the Internet, that of this
  machine included (`http://console.example.org`), is a page of another site.
  `set_allowed_origins()` opens it, in C++ only: Max, Pure Data, Python, QML,
  the C API, Unity and ossia-juce have no setting for it. A browser that asks
  for the tree under that name is refused too, and so is a program that sends an
  `Accept-Language`, as `fetch` of Node.js does: use the address, the short name
  or the name in `.local`.
- A page opened from a file in a browser reads and no longer writes:
  `ossia.panel.html` in Chrome, and the example pages of Pure Data and Python.
  Served from this machine, `http://localhost:8000`, they write.
- Max on Windows: the origin of a page of a `jweb` has not been read there. If it
  is `null`, `ossia.panel.html` reads an `ossia.device` and does not write. The
  package is published for macOS only. `jweb~` has not been tried either.
- OSCQuery server: `ADD_NODE`, `REMOVE_NODE` and `RENAME_NODE` asked by an image
  of another site are refused to `127.0.0.1`, not to an address of the local
  network: Chrome says nothing there of where the request comes from. No value
  can be written that way.
- OSCQuery server: the limit above, for a client that reads a few tens of KiB
  per second or less.
- OSCQuery server, for a client that receives over UDP: a bundle that holds a
  critical value goes over the WebSocket with all its values, and a newer value
  sent over UDP just after can arrive first, so that the client ends on the
  older one. Present in ossia too.
- OSCQuery server: a client that asks for UDP while it has not read all that its
  WebSocket holds can get the first values over UDP before those. Not seen in
  300 starts with a client that reads at once.

## [2.1.0+prism.26] - 2026-12-26

The WebSocket client of the library, destroyed, stopped, connected again. The
Max and Unity packages do not meet these defects in their OSCQuery client: it
makes a WebSocket client for each connection, and waits for its thread before
destroying it. A program that uses OSC over WebSocket, the WebSocket client or
the QML protocols does.

### Changed

- WebSocket client: an idle timeout of 0 turns the pings and the watch of the
  silence off; it closed the connection at once. A ping interval of 0, or not
  below the idle timeout, is replaced by half the idle timeout, with a warning.
  The defaults, 5 s and 15 s, do not change.
- WebSocket client: its destructor closes a connection still being made, and
  waits for the callback that runs in another thread, if any. No callback comes
  after it, nor those given to `after_pending_writes()`.

### Fixed

- WebSocket client: destroyed while its `io_context` runs, it crashed, with or
  without `stop()` before; so did the removal of an OSC device over a WebSocket
  client. `[ws-client-destroyed]` of `tests/Network/WsClientLifeTest.cpp`.
- WebSocket client: a connection that dropped in the middle of a message left
  its half in front of the first message of the next connection of the same
  client. `[ws-client-reconnect]`.
- WebSocket client: with a ping interval of 0, it pinged without a pause, some
  150 000 times a second; with one not below the idle timeout, it left a server
  that was there. `[ws-client-ping-interval]`.
- WebSocket client: stopped while it was connecting, it could open all the
  same. `[ws-client-stop-connecting]`.
- WebSocket client: `stop()`, called as its connection ended by itself, could
  close the socket while the thread of the client was still using it. Seen under
  ThreadSanitizer, `[ws-queue-limit]` of `tests/Network/ReproWsClientStopTest.cpp`.
- QML, in neither package: the WebSocket client of `outboundWS` was never freed,
  and a socket opened again kept its first connection. The test compiles the
  real header against stand-ins for the Qt types: not run with Qt.
  `tests/Network/WsClientQmlTest.cpp`.

### Known issues

- Unchanged since `2.1.0+prism.25` (see there).

## [2.1.0+prism.25] - 2026-12-25

OSCQuery server: a client that takes more than 30 s to read a large tree gets it
whole. OSCQuery client: a tree that could not be read says why.

### Changed

- The cross bench drives the TouchDesigner component `oscquery` 0.5 and later:
  a follower reads the leaf, and a Constant CHOP wired into it writes it. The
  bench of `2.1.0+prism.24` still drove the components before 0.5. The file
  names the component it was run with, 0.6.1. `tests/Unity/cross/cross_td.py`.

### Fixed

- OSCQuery server: a client was cut 30 s after the server started to send it an
  answer, even while it was receiving, so a tree served by Max or Unity and read
  more slowly than that never arrived. The 30 s now count from the last part the
  system took for the client. A client that stops reading is still cut, and so
  can be one that reads a few tens of KiB per second or less (corrected on
  2026-12-26: this said that only the silence of the client counted).
  A client reading 84 MB in 40 s got 64 MB before, all of it now.
  `[slow-reader]` of `tests/Network/HttpSlowPeerTest.cpp`.
- `ossia.client`: when the server fell silent while sending its tree, the error
  said `could not be read: status 200`, the status of an answer that had started
  well. It now gives the cause: `could not be read: The socket was closed due to
  a timeout`. A status other than 200 is still given. The Unity `Client` keeps
  its message, which gives no cause. `[slow-tree]` of
  `tests/Network/ReproLargeTreeTest.cpp`.
- The HTTP client of the QML protocols, in neither package: an answer, or the
  body of a request, that took more than 30 s was given up while it was still
  going. The 30 s now count the silence of the server; for the body of a
  request, from the last part the system took. `[slow-request]` of
  `tests/Network/HttpSlowPeerTest.cpp`.

### Known issues

- `ossia.client`: `@max_tree_bytes` 0 by name, `disconnect` by name, and the
  connection parameters given as arguments of the object: unchanged since
  `2.1.0+prism.24` (see there), as is what that version lists as unchanged since
  `2.1.0+prism.23`.

## [2.1.0+prism.24] - 2026-12-23

OSCQuery client: the largest tree read is 1 GiB by default, 256 MiB before,
and the C API and `ossia.client` set it. A tree that keeps coming is read to
its end: only the silence of the server ends a reading. The bounds of a `RANGE`
written with JSON integers are kept, for a vector and for a range of one value
with bounds of two kinds; the C API makes a `float` domain from an `int` and a
`float`. Unity: a `Remote` bound to a value its field cannot take writes
nothing. `spec/` 1.2.1 and 1.3.0, with rule R18 and its frames, and
`spec/conformance.md` replayed on 20 December, before the changes of the
client's reading.

### Added

- C API: `ossia_device_set_max_tree_bytes(device, bytes)`, the largest tree an
  OSCQuery mirror reads, 0 for the default. `[max-tree-bytes]` of
  `tests/C/unit-tests/unit-tests-c-network.cpp`.
- C API: `ossia_device_tree_silence(device)`, how long the server has sent
  nothing of the tree being read, in milliseconds; in C++,
  `oscquery_mirror_protocol::tree_silence()`. For a caller that waits for the
  tree and gives up after a while.
- `ossia.client`: `@max_tree_bytes`, the same limit for a connection by URL or
  by name, 0 (1 GiB) by default. By name, the clients of one device share its
  mirror: the last limit given is the one. `[max-tree-bytes]` of
  `tests/Network/ReproLargeTreeTest.cpp`, for the connection under the object.
- `spec/` 1.3.0: rule R18, binding writes nothing. Binding a leaf to a
  control of the host, or opening a session again, sends no value to the
  server; only a change of the user or of the host leaves, and moving or
  exchanging bindings by a command of the user is such a change. Its frames,
  `client/r18-binding-writes-nothing` for a client that follows the leaf and
  `client/r18-binding-a-writer-writes-nothing` for one that only writes it,
  bind a leaf whose value changed since the tree was read, wait 2 s for a
  write that must not come, check that a change of the host leaves, then do
  the same after the session is opened again. The frames gain a client step,
  `bind`, under the need `client.bind`: a runner without it reports the frame
  not applicable.

### Changed

- OSCQuery client: `set_max_tree_bytes` is 1 GiB by default, 256 MiB before.
  `ossia.client` refused the tree of a Live set of 1,353,546 leaves,
  268,832,046 bytes, and asked for it again 37 times in 8 minutes.
  `[large-body]` of `tests/Network/MirrorTreeLimitTest.cpp`.
- Unity: `Client.treeTimeoutMs` counts the silence of the device, no longer the
  whole reading of its tree.

### Fixed

- OSCQuery client: a tree that took more than 30 s to come was given up while
  it was still coming, then asked for again. The 30 s of the HTTP client, and
  the 35 s of `ossia.client` and of the Unity `Client` above them, counted the
  whole reading; they now count the silence of the server, from the last part
  received. A server that falls silent is still given up after 30 s.
  `[slow-tree]` of `tests/Network/ReproLargeTreeTest.cpp`.
- Unity: a `Remote` bound to an address whose value its field cannot take, a
  `float` for a `bool` or a `bool` for a `float`, sent the value of the field
  to the device when it was bound, and again after a reconnection. Binding
  writes nothing (rule R18 of `spec/`); a change of the field still leaves.
  `ClientTests.BindingToAValueTheFieldCannotTakeWritesNothing`.
- The client keeps the bounds of a `RANGE` that a server writes with JSON
  integers, as JSON writes a number without a fraction. The `MIN` or the
  `MAX` of a component of a vector written so (`{"MIN": 0, "MAX": 1}` for a
  `fff` leaf) was dropped, and a range of one value with one bound of each
  kind (`{"MIN": 0.1, "MAX": 500}`) gave an empty domain, which bounds
  nothing. Both now bound the leaf. A domain made from an `int` and a
  `float`, by `ossia_domain_make_min_max` of the C API for instance, is now
  a `float` domain rather than an empty one.
- `spec/` 1.2.1: `client/r13-osc-port-followed` waits 200 ms after each
  `START_OSC_STREAMING` before the client writes. That message shows the
  client has read `HOST_INFO`, not that it writes over UDP yet: the client of
  this repository switches to UDP once the writes waiting on its WebSocket
  have left, and a write in between went over the WebSocket, which the frame
  took for a client that does not follow `OSC_PORT`.

### Known issues

- OSCQuery server: a client that takes more than 30 s to receive an answer is
  cut, 30 s after the server starts to send it, even while it is receiving. A
  tree served by Max or Unity and read more slowly than that does not arrive.
  Read in the code, not tried.
- `ossia.client`, by name: `@max_tree_bytes` 0 leaves the limit given before
  for the next connection; 1073741824 gives the default back.
- `ossia.client`: `disconnect` does not stop the package from asking for a
  device again by name when its tree could not be read: it tries again, and
  writes the error in the Max console, as long as the device is announced.
  Older than this version.
- `ossia.client`: connection parameters given as arguments of the object, as in
  `[ossia.client name oscquery ws://host:port]`, are misread: it looks for a
  device called `name`. Send it `connect oscquery <url>`. Older than this
  version.
- The QML client, in neither package, still gives a reading up after 30 s in
  all: read in the code, not tried.
- Unchanged since `2.1.0+prism.23` (see there): the reads built apart, N5, the
  C API pointer freed after a new device took its address, LB-5 and LB-8 of
  the Max package, and Windows without an mDNS responder.

## [2.1.0+prism.23] - 2026-12-13

Unity: any object exposed from code at a full address, and the addresses of a
destroyed object go away with it. OSCQuery server: the HTTP reads of a subtree
built on a thread of their own, on option, off by default; a server given port
0 says the ports chosen; the answer to a write that crosses a value of the
host leaves after that value (a cause of N5); a filter of the OSC addresses
clients send, empty by default. OSCQuery client: limits on the bytes and the
leaves of the tree, none set by default beyond the 256 MiB it had, and
`host_info_read()`. `ossia::rate_cap`: `drop()` and `sent()`;
`ossia::last_value_mailbox`: `take_one()`. Fixes of the OSCQuery client, the
order of the values it writes before `HOST_INFO` among them, and of discovery
under Windows. `spec/` 1.2.0, with the frames of R17, and the adapter that
replays them against PRISM Automation. ossia-juce 0.2.0, released apart. For
the Max package, the fixes of the client, of port 0 and of the answer to a
crossing write only.

### Added

- `spec/` 1.2.0: the frames of rule R17, `server/r17-write-keeps-the-interval`
  and `server/r17-write-drops-the-held-value`, with the need `host.interval`
  and the host step `interval`, which sets the interval of a server that caps
  its rate. ossia-juce gives it (`options::send_interval_ms`, ossia-juce
  0.2.0); the other servers of this repository do not cap their rate, and the
  frames are not applicable to them.
- `spec/` 1.1.0: rule R17, a server that caps its rate keeps its interval
  after a client's write. It drops the value of the host it holds, and the
  next value of the host waits for the end of the interval. Its frames came
  with `spec/` 1.2.0, above, and ossia-juce follows it from 0.2.0.
- `ossia::rate_cap::drop(key)`: forgets the value held for a key and keeps
  its interval, so that its next value waits for the end of it. `reset(key)`
  forgets the interval too. `[R15]` of `tests/Detail/RateCapTest.cpp`.
- `ossia::rate_cap::sent(key, now)`: a value of a key sent by another way
  than `offer()`, such as a correction sent to a client, starts the interval
  of the key at `now`, and the value held for the key, older than the one
  sent, is dropped. `[R16]` of `tests/Detail/RateCapTest.cpp`.
- OSCQuery server: `set_build_apart(true)` builds the answers to the HTTP
  requests that read a subtree, the GETs without a query, on a thread of
  their own, one after the other, off by default. The thread of the network
  context goes on accepting, reading and writing meanwhile: a `HOST_INFO`, a
  WebSocket message or an OSC message no longer waits behind a large tree.
  The answer of a client gone before its turn is not built, and `stop()`
  waits for the answer being built. The tree is then read on two threads at
  once: for a host whose tree already changes on another thread than the one
  of the context, as the REAPER server. Measured before it on the REAPER
  server, prism.22, 2 240 tracks: one thread built every `/tracks`, 202 ms
  each, 136 `HOST_INFO` of 144 got no answer during a burst of reads, and 85 %
  of the trees built went to a client already gone. With it, on the same
  burst: no `HOST_INFO` of 358 without an answer, and the trees of the
  clients gone not built (see Known issues).
  `tests/Network/HttpBuildApartTest.cpp`.
- Unity: `Ossia.Controller.main.Expose("/robot/speed", robot,
  nameof(Robot.speed), min: 0, max: 10)` exposes a field or a property of any
  object at a full address, from any script: that object needs no attribute and
  no component. Two functions instead of a member, or one for a value the
  clients cannot change. `Unexpose(address)` takes it away.
  `Tests/Runtime/ExposeFromCodeTests.cs`.
- Unity: a name that starts with `/` in `[Ossia.Expose("/robot/speed")]` is the
  full address of the parameter. Its `/` were replaced by `_`.
- The `src/ossia-juce` module, a JUCE module that publishes the parameters
  of an AudioProcessor over OSCQuery, is in the tree. It is released apart
  (ossia-juce 0.2.0, `src/ossia-juce/CHANGELOG.md`) and is in neither
  package.
- OSCQuery server (asio, the server of ossia-max and of the Unity package):
  `set_osc_address_filter(f)` checks the address of each message of an OSC
  packet a client sends, over UDP or in a binary WebSocket frame, before any
  value of the packet is applied. One address refused drops the whole
  packet, a bundle with all its messages, and `osc_packets_refused()` counts
  it; a packet whose addresses cannot be read is refused too. With
  `!ossia::traversal::is_pattern(address)`, a host refuses the OSC patterns
  (`*`, `?`, `[]`, `{}`, `//`) over UDP as over the WebSocket. Empty by
  default: every packet is applied, as in ossia. Not set by either package.
  `tests/Network/OSCAddressFilterTest.cpp`.
- `ossia::last_value_mailbox::take_one(slot, f)`: the consumer takes one slot
  alone, with its value and its pulses; the other slots stay marked for the
  next `take()`. For a consumer that needs one slot at once, a target
  switched on or off, and kept the marks of the others itself. `[M13]` to
  `[M15]` of `tests/Detail/LastValueMailboxTest.cpp`.
- OSCQuery client: `set_max_tree_bytes(n)`, 256 MiB by default, the limit it
  always had. A tree, or a subtree read after a `PATH_ADDED` or a
  `PATH_CHANGED`, whose JSON is larger is not read past the limit, nor past
  its header when the server gives its length, and nothing is built from
  it: `update_async()`'s future gets an `ossia::oscquery::tree_too_large_error`,
  a `connection_error`, and a subtree stays as it was. `host_info_read()`
  says whether the server answered `HOST_INFO`; asked at the same time as the
  tree, as before, its answer may be read after the tree. For a host that
  bounds the memory a server can make it take, as PRISM Automation does.
  `tests/Network/MirrorTreeLimitTest.cpp`.
- OSCQuery client: `set_max_tree_leaves(n)`, none by default: a tree with
  more leaves (nodes with a `TYPE`), counted on its JSON before any node is
  built, is not built, with the same error, which gives the number counted; a
  subtree with more, counted alone, stays as it was.
- `tests/spec-adapters/prism-automation`: the client frames of `spec/`
  replayed against the engine of PRISM Automation by the runner of this
  repository, built apart from a checkout of the plugin. `replay_client` of
  `tests/Network/SpecFramesTest.cpp` takes any client adapter.

### Changed

- Unity: the addresses of an object destroyed during Play, exposed by
  `ExposeAttributes`, `ExposeComponents` or `Expose`, go away with it, and an
  object created later can have them. They stayed until the end of Play, and
  the new object was at `/Robot.1`. An object with `ExposeAttributes` or
  `ExposeComponents` that asks for its name or one of its full addresses while
  another object still has them, as one destroyed with `Destroy` in the same
  frame does, registers one frame later. The thread of the server and the
  main thread take turns: a value a client sends while a parameter is
  removed is applied before the removal, never on the parameter being
  removed. `ARemovalWaitsForAValueBeingApplied`.
- `ossia::connection_error` is no longer `final`, so that
  `tree_too_large_error` derives from it.
- `tools/prism/oscquery-submodules.txt` lists dnssd, within Servus, which
  Servus builds where the system has no DNS-SD, Windows without Bonjour: 27
  submodules. A product that fetched it apart no longer needs to.
  `tests/submodule_list.cmake` checks that every submodule a listed one
  builds is listed.

### Fixed

- OSCQuery client: the values it writes over its WebSocket before it reads
  the `HOST_INFO` of the server, and that still wait there when it does, are
  no longer overtaken by the next one, sent over UDP at once. The server
  applied the newer value, then the older ones, and kept an old one. The
  client goes on over the WebSocket until what waits there has left, then
  switches to UDP, as the servers do towards their clients since
  `2.1.0+prism.21`. `[mirror-stream-order]` of
  `tests/Network/ReproMirrorUdpTest.cpp`, with a server written by hand that
  holds its answer to `HOST_INFO` and stops reading its WebSocket.
- OSCQuery servers: the answer to a client's write that crossed a value of
  the server reads the value of the parameter under the lock the sends to
  the clients take. It read it before: a value the host set and sent between
  that read and the send left first, the answer, older, after it, and the
  writer ended on its own value while the server held the host's. A cause of
  N5 (Known issues of `2.1.0+prism.22`), shown by
  `[crossing-answer-order]` of `tests/Network/ReproWebSocketTest.cpp`, both
  servers, where a parameter holds the network thread right after that read.
  Whether it is the only one, `[simultaneous]` under load will tell.
- OSCQuery client: a `PATH_CHANGED` that comes between the answer to a
  reading of an ancestor and the end of that reading reads its own address,
  no longer the ancestor once more. Right after a connection, the whole tree
  was read twice. Seen under Windows, one run in five of
  `ReproLargeTreeTest`. `[path-changed-answered]` of
  `tests/Network/ReproLargeTreeTest.cpp`.
- OSCQuery client: a value of the server applied while the client writes the
  same address, between the moment its parameter takes the value and the
  moment the value leaves, is seen as a crossing: the server's value is read
  again. The client kept the server's value and the server the client's, for
  good. A bundle already did so. Seen once, under Linux, in the test of
  `network_c` on the value read again after a crossing.
- Discovery under Windows, in a session that is neither interactive nor a
  service (ssh, a scheduled task): devices are announced and found when
  Bonjour runs. Such a session may not ask about a service, and Servus took
  the refusal for Bonjour not being there: nothing was announced nor found,
  and nothing said so. `tests/Network/ServusWindowsTest.cpp`.
- OSCQuery server: a server given port 0 says the ports the system chose.
  `get_osc_port()` and `get_ws_port()` returned 0, `HOST_INFO` gave
  `OSC_PORT` 0 and `WS_PORT` 0, and the announcement port 0: no client could
  reach it. A port another program holds now throws before anything is
  announced. `tests/Network/OSCQueryPortZeroTest.cpp`.

### Known issues

- OSCQuery server, `set_build_apart(true)`: a client that reads a large
  subtree again at each change it is told of, as OSCQuery Inspector 0.7.0
  does, gets fewer answers. Its reads wait their turn, one at a time, and
  most are reached once their client has left. On the REAPER burst, 53 reads
  of 4 480 were answered, against 383 of 1 464 with the option off; with
  either, the last reads of such a client fail. A client that closes its
  side right after its request is taken for gone and gets no answer.
- N5, OSCQuery servers: one cause is fixed (see Fixed), proven by
  `[crossing-answer-order]`, which fails without the fix. `[simultaneous]`
  under load, busy threads and three network tests looping on the loopback,
  gave no divergence in 1 500 rounds on each server with the fix, on Linux
  and macOS; but it gave none either with the value read outside the lock
  again, on Linux: that load does not reproduce the race, and whether the
  cause fixed was the only one is not known.
- Unchanged since `2.1.0+prism.22` (see there): the C API pointer freed after
  a new device took its address, LB-5 and LB-8 of the Max package, and
  Windows without an mDNS responder.

## [2.1.0+prism.22] - 2026-12-06

Fixes only: the devices of the C API made and freed from several threads at
once (the four places of the Known issues of `2.1.0+prism.21`), a crash of
the OSCQuery servers stopped while a client sends `LISTEN`, and the tests of
the core under Windows and Linux.

### Fixed

- OSCQuery servers, both of them: a `LISTEN`, an `IGNORE` or a
  `?LISTEN=TRUE` that comes while the server stops no longer uses a client
  the stop has freed. The client is looked up and used under the lock of the
  clients, as for `START_OSC_STREAMING`. Seen under Windows: a crash in
  `start_listen`, once in 100 stops of a server under `LISTEN`; 0 in 100
  after. `[stop-listen-held]` and `[stop-listen]` of
  `tests/Network/ReproServerStopTest.cpp`.
- C API, the four places where the lock of the table of the C devices was
  released (`2.1.0+prism.21`, Known issues):
  - a device created from one thread under the name of a device being freed
    on another is a new device, no longer the one being freed, which its
    caller used after its deletion; `[create-while-freed]`;
  - two devices created under the same name at once, from two threads, are
    one: both callers get the device of the table, and the device built
    second is freed. The second caller kept a device out of the table, that
    `ossia_device_free` did not stop before its nodes, that the reset never
    freed, and whose nodes gave the other device; `[create-crossed]`;
  - `ossia_device_free` looks for the device in the table by the value of
    its pointer before it reads anything of it. A device already freed, or
    being freed by `ossia_device_reset_static` or by another thread, is left
    alone: two callers of crossed creations may each free what they got,
    and the reset and a free of the same device at once free it once.
    Before, a second free read the device after its deletion and deleted it
    again; `[free-twice]`, and `[reset-and-free]`, run apart by ctest as
    `[reset-static]` is;
  - `ossia_node_get_device` gives the device of the node, compared by the
    device and no longer by its name: a device renamed on the C++ side
    under the name another device has in the table gave that other device;
    `[node-device]`.
  These cases of `tests/C/unit-tests/unit-tests-c-api.cpp` fail on the
  sources of `2.1.0+prism.21` and pass, under ThreadSanitizer and
  AddressSanitizer too.
- Max package (`ossia-prism`): the sources of `ossia.client`
  (`client_mirror.cpp`) build under Windows. Nothing changes under macOS,
  and the package is not built for Windows yet.
- Tests of the core: they build and run under Windows (MSVC) and Linux.
  Under Windows, `ReproMdnsTest` and `V8ConnectorTest` are left out, the
  tests themselves being POSIX (`tests/CMakeLists.txt` says why); the large
  tree bench builds under macOS only. `ReproLargeTreeTest` counts the
  client's connections without `lsof`, which the Linux image of the build
  machines and Windows do not have. Under Linux, the case of `network_c`
  that pushes a bundle from a mirror no longer shares its UDP sink's port
  with a server, and waits until the mirror sends over UDP.

### Changed

- `tools/prism/release.sh`: `--branch` builds a release from a branch not
  named `prism/prism.<N>` (this one is built from `prism/prism22`);
  `--added` declares a file an archive has more than the previous release,
  wanted; the submodules of its worktree are read from the gitlinks of the
  tree, and no longer from the `.git/config` of the clone, which may name
  none of them. `tools/prism/README.md`.
- The Unity README says how long a Client waits for a large tree, what
  happens when a server stays silent, when a port is taken, what a
  write-only parameter sends, and how the tests of a large tree run.

### Known issues

- C API: `ossia_device_free` of a pointer whose device was freed, and whose
  address a new device took meanwhile, frees that new device. Nothing can
  tell the two apart from the pointer alone: free a device once it is known
  to be gone only through a pointer that has not been freed.
- N5, OSCQuery servers: unchanged since `2.1.0+prism.21` (see there).
- Max package: LB-5 and LB-8, fixed in `2.1.0+prism.21` but never
  reproduced before their fix, unchanged.
- Windows: without an mDNS responder (Bonjour), a device is not announced
  and none is found; two tests of the core, `ReproServerStopTest` and
  `network_c`, fail on such a machine for that reason alone.

## [2.1.0+prism.21] - 2026-12-03

The findings of the OSCQuery audit of 2026-11-27 fixed in the servers, the
client, the C API and the Max and Unity packages; the PRISM OSCQuery
specification (`spec/`, version 1.0.0) and its frames, replayed against the
two servers and the client of this repository; and two building blocks for
the tools that send values faster than a network should carry them.

### Breaking

- OSCQuery servers (the asio one of an `ossia.device` in Max, and the one of
  the C API that a Unity device uses): a node that is removed takes with it
  the `LISTEN` of each client, for itself and for what was under it. Before,
  a client that listened to it received the values of a node added later at
  the same address, which may have another type or range. A client that does
  not handle `PATH_ADDED` now stops receiving the values of a node removed
  and created again, with no error to tell it. To migrate: on `PATH_ADDED`
  for an address it follows, a client reads the node again and sends `LISTEN`
  again. The OSCQuery client of this library (`ossia.client` in Max, a Unity
  client) does it by itself, and reads the value again. `[removed-listen]`
  and `[listen-again]` of `tests/Network/ReproWebSocketTest.cpp`, and the
  frames `server/r06-removed-node-loses-listeners` and
  `client/r06-listen-again-on-path-added` of `spec/`.

### Behavior changes

- OSCQuery servers (the asio one of an `ossia.device` in Max, and the one of
  the C API that a Unity device uses): a WebSocket port that is already taken
  is an error when the device is exposed. Before, the server listened nowhere
  without a word, and the device was announced over mDNS at the port of the
  program that held it, which answered in its place. In Max, `expose
  oscquery` now prints "can't connect, port might be already in use" with
  the error of libossia, and the `expose` message of the dumpout outlet gives
  0; through the C API, `ossia_device_create` logs the error and gives no
  device. The device is announced over mDNS only once it listens.
  `[listen-taken]` of `tests/Network/ReproServerStopTest.cpp`.
- OSCQuery servers: a parameter whose `ACCESS` is write-only (2) gives its
  value to no client. Its `VALUE` is left out of its node and of the tree,
  and the values written to it are no longer sent to the clients that
  `LISTEN` to it; `?VALUE` was already refused. A client that read such a
  parameter, even only once on connecting, gets nothing now: a parameter
  meant to be read is declared read-only (1) or read and write (3).
  `[access-write-only]` of `tests/Network/ReproWebSocketTest.cpp`, and the
  frames `server/r05-write-only-*` of `spec/`.
- OSCQuery client (`ossia.client` in Max, a Unity client, the mirror of the
  C++ API): the client pings the server on its WebSocket every 5 s, and
  closes the connection, as when it is lost, after 15 s without any frame
  from the server. Any frame counts, a value as well as the answer to a
  ping. Before, a server gone without closing (its machine off, its cable
  out) was never seen. A server that answers no ping and sends nothing for
  15 s is now left; a WebSocket server answers the pings by itself (RFC
  6455). `[ws-client-idle]` of `tests/Network/ReproWsClientStopTest.cpp`,
  and the frames `client/r16-*` of `spec/` (rule R16).
- OSCQuery servers, both of them: `HOST_INFO`, `PEERS` and `HTML` asked with
  an attribute the server does not know answer 400, as a node attribute
  already did: `/?HOST_INFO&BOGUS`, `/?PEERS&BOGUS` and `/f?HTML&BOGUS`
  answered the host, the peers or the page. What stops working: a tool that
  adds to these queries a key the server does not know. `ADD_NODE`,
  `REMOVE_NODE` and `RENAME_NODE` are unchanged. The frames
  `server/r04-host-info-with-unknown-attribute`,
  `server/r04-peers-with-unknown-attribute` and
  `server/r04-html-with-unknown-attribute` of `spec/` (rule R4).

### Added

- `ossia::last_value_mailbox<T>` (`ossia/detail/last_value_mailbox.hpp`):
  the last value of each of a fixed number of slots, handed from one
  producer thread, which may be an audio callback, to one consumer thread.
  After the constructor, nothing allocates, locks or waits, on either side.
  The writes merged between two takes are counted by a sequence per slot,
  and pulses are counted and never merged. `T` is trivially copyable and at
  most 32 bits wide. Tests: `tests/Detail/LastValueMailboxTest.cpp`.
- `ossia::rate_cap<Value>` (`ossia/detail/rate_cap.hpp`): at most one value
  per key per interval (10 ms by default), on the thread that sends. After
  a quiet interval a value leaves at once, the values of a burst are held,
  the last one replacing the others, and the last value always leaves.
  Time is given by the caller. Tests: `tests/Detail/RateCapTest.cpp`.
- Nothing uses them yet in this library or its packages.
- `set_apply_access()` and `get_apply_access()` on the two OSCQuery servers,
  the API of ossia: every check they make on `ACCESS` goes behind it. On by
  default here, so the servers behave as before; off, as in ossia, clients
  write and read every parameter. `tests/Network/OSCQueryAccessTest.cpp`.
- C API: `ossia_device_update_namespace_for(device, timeout_ms)` waits for
  the tree of an OSCQuery server at most the time it is given, and a next
  call goes on waiting for the same reading. The Unity `Client` waits 35 s
  by default (`treeTimeoutMs`), as `ossia.client` does, in steps of 50 ms,
  and stops waiting when it is disconnected.
- `spec/`: the PRISM OSCQuery specification 1.0.0, the rules our OSCQuery
  tools share (`rules.md`), the `PEERS` extension, and their frames, one
  test case per file. `tests/Network/SpecFramesTest.cpp` replays them
  against the two servers and the client of this repository;
  `spec/conformance.md` gives what each of them and prism-oscquery 0.6.0 do
  on each frame.
- `tools/prism/`: how the PRISM products and the releases build this
  library (`Libossia.cmake`, `submodules.sh`, `check_binary.sh`,
  `release.sh`), checked by `test.sh`. A release build abbreviates commits
  to 9 characters, so that a release built again gives the same binaries.

### Fixed

- OSCQuery servers, both of them:
  - a value written as JSON in a text frame is no longer sent back to its
    writer, and goes the way of an OSC message of that client;
  - each write of a burst that crosses a value of the server is answered,
    and a write that crosses a change of the host is always answered, also
    when it falls between the host's set and its send;
  - a client's UDP stream starts once the values still queued on its
    WebSocket have left: a newer value no longer overtakes older ones;
  - renaming a container keeps who listens under it, and renaming `/foo` no
    longer touches `/foobar`;
  - a query of attributes no longer writes the whole tree under the node
    first;
  - `START_OSC_STREAMING` with a port above 65535 opens no stream, instead
    of sending to another port;
  - a renamed device is announced again over mDNS under its new name,
    without a `PATH_RENAMED` to an address that never was;
  - JSON that is no message (`42`, `[1]`, `{"COMMAND":1}`, a `PATH_ADDED`
    whose `DATA` is no address, an empty `RANGE`) is ignored instead of
    being read without a look at its type, and a text nested deeper than
    256 levels is not parsed.
- OSCQuery server of the C API (Unity): `push_bundle` and `push_raw_bundle`
  send their bundle (they sent nothing), each client gets the addresses it
  listens to in OSC bundles of at most 1400 bytes, as from the asio server,
  which no longer sends a large bundle as one datagram; the server stopped
  withdraws its mDNS announcement, as the asio one does.
- OSCQuery client (`ossia.client` in Max, a Unity client, the mirror of the
  C++ API):
  - it asks `/?HOST_INFO` as the proposal does, reads an answer without
    `NAME`, and opens UDP streaming when `OSC_TRANSPORT` is left out (its
    default is UDP);
  - it reads a node whose `TYPE` is empty and whose `VALUE` is null (a map)
    instead of crashing;
  - it applies a value read answered with an array (`{"VALUE":[0.25]}`), the
    form of the proposal;
  - the answer to a read made after a crossing no longer undoes a newer
    value;
  - a node that `PATH_ADDED` names and that nothing describes within
    200 ms is read;
  - a mirror connected again after `stop()` reads its server again;
  - a polled mirror applies the values it receives on the polling thread,
    in the order they came: `ossia.client` no longer calls its outlets from
    a thread that is not Max's.
- Network: a datagram being handled no longer outlives its socket; a
  multiplex stops its protocols outside its lock; the sends to a WebSocket
  connection keep the order they were asked in; a WebSocket client whose
  connection is over lets its context end, so that a mirror being destroyed
  after its server died no longer waits for good; a WebSocket peer that
  does not read is left once 1 GiB waits to be written to it, on the server
  as on the client (`set_write_queue_limit`); an error of
  `http_client_request` names the host and the request.
- C API: the table of the C devices is locked, for devices made and freed
  from several threads.
- Max package (`ossia-prism`):
  - the name reported for a device is the one asked for, not that of an
    announcement another device left on its port;
  - a device announced on several interfaces stays until it is withdrawn
    from all of them, checked by a browse of its own when the system
    reports it withdrawn more often than announced;
  - two objects with a queue of bundles for the same device no longer
    register over each other;
  - a link whose server is gone asks whether it is back on a thread of its
    own, no longer on Max's;
  - `@feedback 0` of `ossia.client` is kept when the client connects again;
  - a value received between a push and the bundle that carries it is no
    longer overwritten at the peers;
  - the end of `@hold` puts out what the parameter holds, not a value of the
    network held at the start of the gesture;
  - under Overdrive, the flags of an inlet (`set`, the push) are those of
    the thread that pushes;
  - the mDNS listeners walk the clients on the main thread;
  - with `@deferset`, a set output deferred to an `ossia.remote` freed
    meanwhile is dropped.
- Unity package:
  - values are compared as the library holds them (a double as a float, an
    array by its elements): a value a binding published is no longer applied
    again when it comes back, and an array changed in place is sent;
  - a change of a script not sent yet wins over a value received in the same
    frame, whatever the order Unity runs the scripts in;
  - a value received in the frame whose bundle still carries a value
    published is held back until the bundle has left, then applied if it is
    newer, whatever order the Controller's queue gives it and the echo in;
    without bundles it is never held back.
- Windows: `local.cpp` builds with MSVC (`bundle_element` seen whole).

### Known issues

- N5, OSCQuery servers: a write of a client that crosses a change of the
  host can, rarely and under load, leave the writer and the server on
  different values. `[simultaneous]` of
  `tests/Network/ReproWebSocketTest.cpp`: 1 divergence in 150 rounds on the
  asio server, the machine's load at 5 to 8; 10 runs out of 10 when it runs
  alone.
- Max package: two races found by reading, LB-5 (a client disconnected by
  the mDNS listeners while a patch frees it) and LB-8 (a deferred set output
  to an `ossia.remote` freed meanwhile), are fixed (see Fixed) but were not
  reproduced before the fix, in 50 cycles and 100 closings in Max: nothing
  proves the fix but its reading.
- C API: the table of the C devices is locked, but it is released in four
  places, F1 to F4, to be closed in prism.22. A device created from one
  thread under the name of a device being freed on another, or two devices
  created under the same name at once, can give the caller a freed device or
  the other device, and `ossia_node_get_device` finds a device by its name
  only; `ossia_device_reset_static` and an `ossia_device_free` of the same
  device at once, on two threads, free it twice. The Unity `Client` creates
  each mirror under a name of its own and waits for its thread before
  freeing it: it reaches none of them. The other users of the C API are not
  checked.

## [2.1.0+prism.20] - 2026-11-24

`?PEERS` and `CLIENT_NAME` alone: `?PRISM_CONNECTIONS` and `PRISM_NAME`,
their old names, are gone.

### Removed

- OSCQuery servers (the asio one of an `ossia.device` in Max, and the one of
  the C API): `?PRISM_CONNECTIONS` is no longer served nor declared in the
  `EXTENSIONS` of `HOST_INFO`, and `PRISM_NAME` no longer names a client.
  `?PEERS` and `CLIENT_NAME`, their neutral names since `2.1.0+prism.12`,
  stay unchanged. `?PRISM_CONNECTIONS` is now an attribute the server does
  not know: 400. `[prism-names]` of `tests/Network/ReproHttpJsonTest.cpp`,
  on both servers, with the sources of `2.1.0+prism.19`: 6 of 26 checks
  failed in 1 run (the server of the C API listed a client under the name it
  gave with `PRISM_NAME` and answered `?PRISM_CONNECTIONS` with 204; the
  asio one declared `PRISM_CONNECTIONS`, took `PRISM_NAME` and answered
  `?PRISM_CONNECTIONS` with 200 and the clients); passed in each of 3 runs
  after.
- OSCQuery client (`ossia.client`, a Unity client): it gives its name with
  `CLIENT_NAME` to a server that declares it, and no longer with
  `PRISM_NAME` to a server that declares only `PRISM_CONNECTIONS`.
- `tools/prism-map`: reads `?PEERS` only; a device that declares only
  `?PRISM_CONNECTIONS` is listed, its connections unknown.

### Behavior changes

- A client that gives its name with `PRISM_NAME` only (ossia-prism before
  `2.1.0+prism.12`, the TouchDesigner component before `oscquery` 0.4.0)
  still connects to a server of this version, but shows without a name in
  its `?PEERS`; a client of this version shows without a name on a server
  that declares only `PRISM_CONNECTIONS`. A tool that asks
  `?PRISM_CONNECTIONS` gets 400.

### Tests

- `[prism-names]`: `HOST_INFO` declares `PEERS` and `CLIENT_NAME` and not
  `PRISM_CONNECTIONS`; `?PEERS` lists a client named with `CLIENT_NAME` under
  that name and not one named with `PRISM_NAME`; `?PRISM_CONNECTIONS` is
  400. On both servers.
- The tests that read `?PRISM_CONNECTIONS` or sent `PRISM_NAME` read `?PEERS`
  and send `CLIENT_NAME` (the C API, the mirror, `tests/Max`, the Unity
  client tests, the cross bench, `tools/prism-map`); the two C API tests of
  `?PRISM_CONNECTIONS` became `C API: ?PEERS gives each client and sender in
  full` and `C API: ?PEERS keeps the last 256 senders`.

## [2.1.0+prism.19] - 2026-11-24

An OSCQuery server whose `HOST_INFO` asked over HTTP gives the address it is
reached on again, as in ossia 2.1.0.

### Fixed

- OSCQuery server (the asio one of an `ossia.device` in Max, and the one of
  the C API that a Unity device uses): `HOST_INFO` asked over HTTP
  (`GET /?HOST_INFO`) gives in `WS_IP` the address the server was reached
  on; since `2.1.0+prism.14` it gave `"WS_IP":""`. A client that takes
  `WS_IP` for the address of the server never subscribed: the OSCQuery
  Inspector got no value from a server built on this library (found on
  2026-11-23 on PRISM's REAPER server), and an `[ossia.device]` in Max 9
  with `2.1.0+prism.18` answered `"WS_IP":""` too. The Boost.Beast server of
  ossia#876 registers a connection only once it becomes a WebSocket, and
  looked for the address among those only; it is now read on the
  connection of the request itself, as ossia's websocketpp server does
  (`get_local_ip` of `websocket_server_beast.cpp`). A dual-stack server
  reached over IPv4 gives the IPv4 address, not the mapped one
  (`::ffff:a.b.c.d`). `[hostinfo-ws-ip]` of
  `tests/Network/ReproHttpJsonTest.cpp`, on both servers, on the loopback:
  `"" == "127.0.0.1"` for both in 1 run before, passed in each of 3 runs
  after.

### Behavior changes

- OSCQuery server: `HOST_INFO` leaves out `WS_IP` when the server cannot
  read the address the request came to, instead of serving it empty
  (`query_host_info` of `json_writer_detail.cpp`); a client then keeps the
  address it reached the server on.

## [2.1.0+prism.18] - 2026-11-24

A UDP receiver that receives with more than 1024 descriptors open, and a
receive loop that no longer spins on a core when it keeps failing.

### Fixed

- OSC, Minuit and OSCQuery: a UDP receiver (`osc::receiver`, the
  "ossia osc" thread of an `ossia.device` or `ossia.client` over OSC, of the
  OSCQuery client of an `ossia.client` or a Unity client, and of the
  OSCQuery server of the C API) receives when its socket is numbered 1024
  (`FD_SETSIZE`) or more, which a process with many devices open gets. It
  waited with the `select()` of oscpack's POSIX multiplexer: on macOS
  `FD_SET` ignores such a descriptor and `select()` fails at once, so the
  thread received nothing and spun on a core. It now waits with `poll()`
  (`src/ossia/network/osc/detail/poll_multiplexer.hpp`; oscpack itself is
  unchanged, Windows keeps its multiplexer). Seen in Max with
  `2.1.0+prism.14`: about 1,200 descriptors open, the "ossia osc" thread at
  100 % of a core, and Max hung when a patch was closed. `[fdsetsize]` of
  `tests/Network/OSC_FdSetSizeTest.cpp`, with 1029 descriptors held: a
  receiver, an OSC device and an OSCQuery mirror received nothing and used
  a whole core in each of 3 runs before (0 values of 20, about 1 s of CPU in
  1 s); 20 of 20, `/f` received, and about 1 ms of CPU in 1 s in each of 3
  runs after.
- OSC, Minuit and OSCQuery: a receive loop that keeps failing no longer
  spins on a core, and stopping its receiver no longer waits for it. The
  loop threw again at once without end, and lost a stop asked meanwhile:
  `stop()` took up to seconds, and never returned with the receiver of
  `2.1.0+prism.14`. It is now started again after a wait that doubles from
  10 ms to 1 s, each failure logged with its port, and given up after 8
  failures in a row, which is logged too; `stop()` ends the wait.
  `OSC receiver: a receive loop that keeps failing gives up`, the socket
  closed before the loop starts: 2.5 s of CPU in 2.5 s and no give-up
  before, given up after 1.3 s, 0.02 s of CPU and stopped in under 2 s
  after, in each of 3 runs.

### Behavior changes

- OSC, Minuit and OSCQuery: a receiver whose loop fails 8 times in a row
  (about 1.3 s) stops receiving on that port for good, and says so in the
  log ("given up, nothing is received on this port any more"); up to
  `2.1.0+prism.17` it tried again without end, at once. Closing and opening
  the device or the client again opens a new receiver.

## [2.1.0+prism.17] - 2026-11-23

The fixes found while preparing the pull requests for ossia, brought back:
a string the C API cannot allocate, the paths of a Boost outside the source
tree, and five tests that measured the machine more than the code; and a
WebSocket client that no longer races with itself when it is stopped.

### Fixed

- C API: a string the API returns (`ossia_value_to_string`,
  `ossia_parameter_to_string`, `ossia_node_get_description`,
  `ossia_node_get_extended_type`, each tag of `ossia_node_get_tags`, the
  names and hosts of `ossia_oscquery_list_devices`) is `NULL` when its
  buffer cannot be allocated; the copy wrote through the null pointer
  `malloc` returned and crashed. `C API: a string the API cannot allocate is null` of
  `tests/C/unit-tests/unit-tests-c-api.cpp` (macOS, not under the
  sanitizers): `SIGSEGV` in each of 3 runs before, passed in 3 after.
- WebSocket client (the OSCQuery mirror's, as an `ossia.client` or a Unity
  client has): stopping it, as destroying the mirror does, no longer races
  with the read or the write its own thread is running; the socket is closed
  on its strand. A write in flight could crash on the socket closed under it
  (`SIGSEGV`, seen once in 65 runs of the burst test of `ossia.v8connector`).
  `[ws-client-stop]` of `tests/Network/ReproWsClientStopTest.cpp`: under
  ThreadSanitizer, 4 to 6 data races through `stop()` in each of 3 runs
  before, none in 3 after.
- Build: a Boost given outside the source tree (`BOOST_ROOT`) leaves no
  path in the binaries; its folder, user name included, came through the
  lambda names in `boost::asio`'s signatures. `tests/binary_paths.py` on
  two test binaries: 83 strings before, none after. The Max and Unity
  packages, built with Boost inside the tree, were not affected.

### Tests

- `v8connector_binds_follow_a_burst_of_leaves` compares how the longest
  poll grows from 1000 to 3000 leaves (under 9) instead of asserting its
  time (under 1 s) and no HTTP error, which held on a fast Mac only.
  Measured: 4.2 to 5.0; 16.4 to 16.8 when every waiting binding is resolved
  again at each creation.
- The HTTP client of the C API tests runs until its request ends, 30 s at
  most, instead of 2 s, which a refused connection takes on Windows.
- `C API: a server on 127.0.0.1 serves the loopback`: the checks on the
  loopback of a server bound to `127.0.0.1` run on every machine; only
  those that need another interface are skipped without one, where the
  whole test returned with a warning.
- `ossia-max: the directory stops its mirrors when Max quits` waits for a
  value read in flight, 10 s at most, instead of giving the reads it queued
  100 ms. It failed once in a full run of the suite, and once in 5 runs of
  its binary under a load of 121; 0 failures in 5 runs after, under 120 to
  135.
- `Mirror: a polled mirror removes in slices` checks how many nodes a call
  of `run_commands_for` removes (at most its 10 ms over the 20 us each
  removal waits in the test's listener, and one more) instead of how long
  the call lasts (under 40 ms), which failed in 10 runs of 10 under a load
  of 92 to 100; 0 failures in 10 after. It fails when the budget is ignored
  inside a removal, when it is doubled, and when the listener no longer
  waits.

## [2.1.0+prism.16] - 2026-11-21

The OSCQuery client sends and receives its OSC values on one UDP socket,
can be told which address that socket listens on, survives a local port
of 0, and reads the `NAME` of `HOST_INFO`.

### Behavior changes

- OSCQuery client: one UDP socket per connection. The values the client
  writes leave from the socket that receives the server's, and
  `START_OSC_STREAMING` declares that port as both `LOCAL_SERVER_PORT` and
  `LOCAL_SENDER_PORT`. Up to `2.1.0+prism.15` they left from a second
  socket, on a port the system chose: a server saw two UDP ports for one
  client, and knew the writes were the client's only by `LOCAL_SENDER_PORT`. In
  `?PEERS`, `OSC_PORT` and `SENDER_PORT` of a client are now equal, and no
  sender is left that is no client; the asio server of an `ossia.device`
  (`?PRISM_CONNECTIONS`), the server of the C API and the server of
  prism-oscquery 0.5.3 alike. A firewall or a NAT in front of a client now
  has one port to let through.
- OSC, Minuit and OSCQuery: closing a UDP receiver (`osc::receiver::stop`,
  which every protocol of the three calls) always waits for its thread to
  end before the socket goes. Up to `2.1.0+prism.15` it waited 50 ms in
  every case, and let the thread run when its stop message could not be
  sent, which then crashed on the socket destroyed under it.

### Added

- `oscquery_mirror_protocol(host, local_osc_port, local_osc_address)`: the
  address of the machine the client's UDP socket listens on, given before
  the connection. Empty (the default), every address, as before, so that
  nothing changes for the packages. Bound to `127.0.0.1`, the client takes
  no OSC message from another machine, and still reaches a server of this
  machine both ways. An address the machine does not have throws at once.
- `oscquery_mirror_protocol::get_local_osc_port()`: the UDP port the client
  bound, the one the system gave for a port of 0.
- `osc::receiver(address, port, handler)` and `osc::receiver::send_to`: a
  receiver bound to one address, and a datagram sent from its socket.
- `ossia::safe_isfinite` (`safe_math.hpp`), and `safe_isnan` and
  `safe_isinf` that hold under clang's `-ffast-math`: the bits of the
  number are read where the optimizer cannot see them.

### Fixed

- OSCQuery client: a local UDP port of 0 no longer crashes the client when it
  is destroyed. The receiver kept 0 as its port: its stop message, sent to
  port 0, failed, its receiving thread was let run, and the socket was
  destroyed under it (`SIGSEGV`). The receiver now keeps the port the
  system gave, which the client declares to the server, and its stop waits
  for the thread whatever happens. 100 clients with port 0 created and
  destroyed against a server: a crash in each of 3 runs before, none in 3
  after, and the first ten declare their port to the server.
  `[mirror-port-zero]` of `tests/Network/ReproMirrorUdpTest.cpp`.
- OSCQuery client: the `NAME` of `HOST_INFO` is read into `host_info::name`;
  it stayed empty. `[mirror-hostinfo-name]`.
- JSON: a number that is not finite (NaN, infinity) is written as `null`
  also when `json.hpp` is compiled with `-ffast-math`, under which
  `std::isfinite` is always true and they were written as `NaN` and
  `Infinity`, which JSON does not have. The Max and Unity packages are not
  built with `-ffast-math` and were not affected. `[json-number]` of
  `tests/Network/ReproJsonNumberTest.cpp`, built with and without
  `-ffast-math`.

## [2.1.0+prism.15] - 2026-11-19

The mDNS directory of the Max package connects to a device only when asked,
a client no longer misses a value changed while its `LISTEN` travels, and a
Live-sized device no longer holds Max when it reloads or when `namespace` is
sent.

### Behavior changes

- Max: the mDNS directory of the package listens to the network and opens no
  connection by itself. Up to `2.1.0+prism.14`, as soon as an ossia object
  existed in Max, it mirrored every OSCQuery device announced on the network
  (HTTP and WebSocket): every Max of the lab connected to every server, 577 MB
  each in front of a full Live set. A device is now mirrored once something
  asks for it, and stays mirrored while it is announced: `ossia.client
  connect <name>` (which waits without reporting a failure while the mirror is
  on its way), `ossia.fuzzysearch` (which asks for every device announced: the
  first search after a device appears may miss it), any object that needs one.
  `get devices` on `ossia.client` lists the names announced, mirrored or not,
  and connects to none. Measured against the base set of LiveOSCQuery (29,041
  leaves): a patch with an ossia object and no client, Max 357 to 392 MB and
  one connection to Live with `2.1.0+prism.14`, 355 to 361 MB and none now.
- Max: `namespace` on more than 10,000 lines is sent in slices, 10 ms of the
  main thread at a time, from a qelem, after the message returned: a patch
  that reads the lines right after sending `namespace` gets the first ones
  only. Every `namespace` now ends with `namespace_done <lines>`; route it to
  know the output is over. Up to 10,000 lines, all are sent at once, as before.
- OSCQuery client: after each `LISTEN`, the mirror reads the value again on
  the same WebSocket, behind it (`<path>?VALUE&FULL_PATH`): one request more
  per parameter followed. A server that answers nothing on the WebSocket (the
  server of prism-oscquery, LiveOSCQuery, the TouchDesigner component) is read
  over HTTP after a second, from then on at once, and more than 32 such reads
  at once are one reading of their tree; the server of prism-oscquery writes
  once "ignored WebSocket text" in its log.

### Added

- OSCQuery server of the C API (`ossia_protocol_oscquery_server_create`):
  `?PEERS` and `CLIENT_NAME` (`PRISM_NAME` during the transition), declared in
  the `EXTENSIONS` of `HOST_INFO`, as the asio server serves them: an optional
  extension to the OSCQuery proposal, backward compatible.
- Max: `namespace_done <lines>` at the end of every `namespace`.
- `release_device()` (ossia-max, `client_mirror.hpp`): destroys a device on a
  thread of its own when the caller holds its last reference.

### Fixed

- OSCQuery client: a value the server changes between the moment a client
  sends `LISTEN` and the moment the server applies it is no longer lost (known
  limit of `2.1.0+prism.14`): the read after the `LISTEN` brings it. Its answer
  is matched to its read by `FULL_PATH`, never by rank (ossia's servers answer
  nothing for an address they no longer have); a value of that parameter that
  arrives before the answer, a write of the client since, or a value the
  client set and has not pushed yet (`ossia.v8connector` holds its bundle until
  it flushes) makes the answer older, and it is dropped. A value the client
  already has is not a new one. `[listen-read]`, `[listen-read-pairing]`,
  `[listen-read-overtaken]`, `[listen-read-fallback]` of
  `tests/Network/ReproListenReadTest.cpp`, ThreadSanitizer included.
- Max: closing a patch that exposes an `ossia.device` over OSCQuery no longer
  logs `HTTP Error: <host>.local.:<port>/?HOST_INFO=1: Connection refused`
  (seen with `2.1.0+prism.14`): the directory built again the mirror of a
  server that had just closed and was still announced. A build of the
  directory now tries the server's port first; a refusal ends it, logged at
  debug level only. `[directory-closed-server]` of
  `tests/Network/ReproMirrorReadsTest.cpp`.
- Max: an `ossia.client` connected by name whose server reloads (a Live set of
  64 tracks) no longer holds Max 150 to 200 ms: the device it let go was
  destroyed on Max's scheduler, the main thread waiting meanwhile; it is
  destroyed on a thread of its own. In Max, 342,992 leaves: 148 to 184 ms before,
  under 9 ms on the main thread and 5 ms on the scheduler after.
  `[device-released]`.
- Max: `namespace` on a Live-sized device no longer holds the main thread in
  one block (5.5 s for 342,992 parameters, 12.5 s for 355,240 in front of
  LiveOSCQuery): 0.25 to 0.28 s at most now, the time to take the tree, the
  lines following 10 ms at a time.
- OSCQuery: `HOST_INFO` declares in `EXTENSIONS` every attribute a node is
  served with: `REPETITION_FILTER`, `DEFAULT_VALUE`, `REFRESH_RATE`,
  `PRIORITY`, `STEP_SIZE`, `INSTANCE_BOUNDS`, `HIDDEN`, `DISABLED`,
  `APP_NAME`, `APP_CREATOR`, `APP_VERSION` were served without being declared,
  while a client must take an attribute missing from that list for not
  supported. `[hostinfo-every-attribute]`.
- OSCQuery client: a URL with an IPv6 address between brackets
  (`ws://[::1]:5678`) is read: the HTTP requests went to the host "[::1]",
  which does not resolve. With a server at an IPv6 address the values go over
  the WebSocket both ways, the UDP sockets of OSC being IPv4. The Host header
  of the HTTP and WebSocket clients puts an IPv6 address between brackets.
  `[mirror-ipv6-url]`.
- Max: the load example of `ossia.v8connector` connects by itself when it
  opens: its client sent `connect` before its device listened, and the console
  said `Could not connect to ws://127.0.0.1:7302` at each opening (3 of 3);
  `[deferlow]` sends it after the patcher has loaded.
- C API: `ossia_device_free` stops a server of the C API before its nodes go,
  as it stopped a mirror; ossia-c.h says to free the device of an asio server
  from the thread that polls its context. The echo of a device and `critical`
  are read by the network threads: atomics. `udp_receive_socket::close()`
  looks at the socket on its own thread only. Six origins of the
  ThreadSanitizer reports of `[network_c]` (13 to 15 a run): 2 remain, from
  `websocket_client_beast::stop()` of ossia#876, not changed here.
- Tests: the OSC tests on Unix sockets take a path of their own under /tmp for
  each run, removed at the end: two of them launched together failed on a
  fixed path.

### Removed

- The asio mirrors of OSCQuery (`oscquery_mirror_asio`,
  `oscquery_mirror_asio_dense`, with `http_requests.hpp` and
  `oscquery_fwd.hpp`): no function of the C API built one, ossia-max only
  included them, so no package could reach them, and they had none of the
  corrections of the mirror of the core. The two examples that built one
  (`OSCQuery_exploration_asio`, `OSCQuery_recorder`) and the test of the echo
  that spared them go with them.

## [2.1.0+prism.14] - 2026-11-15

The packages are built on the WebSocket server and client of the pull request
[ossia#876](https://github.com/ossia/libossia/pull/876) (Boost.Beast in place of
WebSocket++, IPv6, socket.io), which is not merged upstream. Every correction of
`2.1.0+prism.1` to `2.1.0+prism.12` is on that base, each with its test; the
reproduction tests of `tests/Network/Repro*.cpp` all pass, none of them expected
to fail.

### Base

- The WebSocket server and client are Boost.Beast: `websocket_server.hpp` and
  `websocket_client.hpp` are gone, and the sockets speak IPv6 (the OSCQuery
  server listens on IPv4 by default, see below). None of this is PRISM's work. What follows is what our corrections became on it, and what had
  to be written again for it.
- OSCQuery server: the HTTP status of an error (404 for an address that does not
  exist, 400 for a bad request, 500 left for the rest) and the 204 of an
  attribute the server does not serve are written on the beast connection. A
  WebSocket or socket.io query answers nothing for that 204, as for any empty
  answer.
- OSCQuery server: `expose oscquery <osc port> <ws port> [<address>]` and
  `ossia_protocol_oscquery_server_asio_create_bound` listen on one address
  through `websocket_server_interface::listen(address, port)`, which the beast
  server serves on that address alone, without the dual stack, and which refuses
  an address it cannot bind instead of taking every interface.
- OSCQuery server: `listen(port)`, which `expose oscquery` and the Controller of
  Unity use, listens on IPv4 only, as in ossia 2.1.0, and no longer on IPv6 with
  the dual stack, as in ossia#876. A client that reached a dual-stack server by a
  name, which resolves `::1` or a link-local address before an IPv4 one, came
  over IPv6, while the OSC side of OSCQuery is IPv4: it read the tree, wrote to
  the server, and never got a value. Over IPv4 such a client falls back to IPv4
  and is served (`[mirror-ipv6]` of `tests/Network/ReproWebSocketTest.cpp`).
  `websocket_server_beast::set_dual_stack(true)`, before `listen`, gives the dual
  stack back; nothing of ossia-max or Unity sets it. `listen` on one address is
  unchanged: that address decides the family.
- OSCQuery server: the TCP port of a client, which `?PEERS` and
  `?PRISM_CONNECTIONS` give, comes from the remote endpoint of its connection,
  the raw socket of WebSocket++ being gone.
- OSCQuery client: the HTTP client names the host, the port and the request of an
  error, and answers a 204 without logging an error.
- OSCQuery client: the mirror of the core and the asio mirror read again the
  address of a `PATH_CHANGED`, the asio one with a request of its own.
- `network_context::poll()` restarts the context and keeps in what a handler
  throws, instead of letting it out on the thread that polls: the change
  `efb1afc1f` of ossia's `master`, by Jean-Michaël Celerier. `ossia.device`,
  `ossia.client` and `[ossia]` poll through it.
- A correction to ossia#876 itself, to send upstream: the beast acceptor no
  longer logs an error for a client gone before it was accepted. 200 clients
  that connect and reset gave 92 red lines in Max's console. Measured on macOS,
  `accept(2)` succeeds for such a client and asio reports `EINVAL` while it sets
  up a socket whose peer has already left; the same error comes without end from
  an acceptor that can accept nothing, which is told apart by its count. Beyond
  32 failures in a row with no connection accepted, the error is logged and the
  next connection taken 50 ms later.

### Behavior changes

- Max: `ossia.client` and `ossia.device` no longer send a message for each node
  and parameter created or removed when many change at once. After a batch of
  changes (what came since the last flush, on the main thread) they send one
  `namespace_changed <nodes created> <nodes removed> <parameters created>
  <parameters removed> <paths...>`, the paths covering every change, 16 at most
  (a common parent when more places changed). The messages of each change
  (`node created|removed|renamed`, `parameter created|removed`) still come, as
  before, before it, when the batch holds at most 32 changes (`@notify 1`, the
  default); `@notify 2` sends each change at once, as before, and
  `namespace_changed` as well; `@notify 0` sends `namespace_changed` alone. They
  come after the change, no longer from inside it, and a subtree removed gives
  its leaves first, as before. What stops working by default: a patch that
  counts `parameter created` to know a large tree arrived (it gets
  `namespace_changed`), or that waits for each address of a large change.
- Max: the message `namespace` of `ossia.client`, `ossia.device` and the other
  objects gives the values it knows, without a request for each; more than 32
  parameters nothing follows, it asks the server for their tree once (the
  deepest node that holds them all), which brings their values for the next
  `namespace`.
- OSCQuery client: a parameter nothing follows, read less than a second after a
  reading of its tree (`tree_fresh_window`), is not read again from the server:
  its value came with that reading. `namespace` follows this rule; an explicit
  read (`ossia_parameter_get_value` of the C API, `Parameter.GetValue` of Unity)
  still asks the server (see Fixed).

- OSCQuery server, both of them (the one of the C API, and the one of
  `ossia.device` and Unity): a query for an attribute outside the OSCQuery
  proposal and outside what the server serves or declares in the `EXTENSIONS` of
  `HOST_INFO` answers 400 (bad request, line 71 of the proposal); it answered
  204, without a body. A node attribute of the proposal the server does not
  serve (`OVERLOADS`) still answers 204 (line 64), and an attribute it serves
  that the node does not have still answers `{}`. One unknown attribute makes
  the whole query a 400: `/f?VALUE&BOGUS` answered the value. What stops
  working: a client that adds to its queries a key the server does not know,
  and reads what comes back. `[http-status]` of `tests/Network/ReproHttpJsonTest.cpp`
  checks both servers.

### Added

- Max: `@notify` of `ossia.client` and `ossia.device`, the message
  `namespace_changed` out of their dumpout, and the message `stats` of
  `ossia.client`: `stats <queued> <sent> <failed> <cancelled>`, the value reads
  of its mirror (waiting, and since it was made sent, failed, and cancelled
  because their node was removed). See Behavior changes.
- OSCQuery client: `refresh_tree(path)`, `refresh_followed_values(params)` and
  `get_value_read_stats()`; `tree_fresh_window` (1 s), `bulk_refresh_threshold`
  (32).
- Tests: `tests/Network/ReproMirrorReadsTest.cpp`: each value answer on the
  parameter it was asked for (`[value-pairing]`), the reads of a removed node not
  sent (`[value-reads-cancelled]`), read errors written at most once a second
  (`[value-read-errors]`), many parameters read as one tree (`[bulk-refresh]`),
  removals in slices (`[sliced-removal]`), the tree changes applied in the order
  they came, whichever thread brought them (`[command-order]`), and what
  ossia-max makes of a batch of changes (`[change-batch]`).

- Tests: `tests/Network/Repro*Test.cpp` check what the OSCQuery servers, the mirror and the multiplex do, against the OSCQuery proposal: the HTTP answers and the JSON of the tree, `LISTEN` and `IGNORE`, `ACCESS`, a client's own values and crossing writes, bundles, a server stopped with a client connected, and the mDNS announcements (`ReproMdnsTest`, built with `OSSIA_DNSSD`). An attribute the server does not know answers 400, as line 71 of the proposal says, and a node attribute of the proposal it does not serve 204, as line 64 says (see Behavior changes). None is expected to fail: on this base the server of `ossia_protocol_oscquery_server_create` no longer sends a client's values back to it and arbitrates crossing writes, as the server of `ossia.device` and of the `Controller` of Unity does (`[echo-sender]` and `[crossing]`, both servers).
- Tests: `tests/Network/ZeroconfMinuitListenerTest.cpp` compiles the Minuit listener of ossia-max as it is, against a stand-in for the Max API (`tests/Network/max_listener_stub`) and with the function that builds its devices (`client_mirror.cpp`), and checks that a device leaving the network does not make the listener wait for itself. Holding the listener's lock while it handles the events makes both cases fail.
- Tools: `tools/check_unity_package.sh` checks a Unity package before a Release: a `.meta` for every file and folder Unity imports, and a version Unity accepts (semver, no leading `v`).
- Tools: `tools/check_unity_scripts.sh` compiles the scripts of the Unity package (its `.tgz`, or the sources the install takes) with the C# compiler and the UnityEngine assemblies of a Unity editor, without opening it.
- Tests: a bundle of values a server sends reaches the clients that listen to its addresses, in one datagram and in order (`[server-values-bundle]` of `tests/Network/ReproBundlesTest.cpp`); a mirror and an asio mirror follow the `PATH_CHANGED` of a server written for the case (`[path-changed]`); a string the C API returns is freed as it was allocated, which AddressSanitizer checks (`[strings]` of `tests/C/unit-tests/unit-tests-c-api.cpp`).

- Tests: `tests/Network/LargeTreeBench.cpp`, a bench run by hand (`ossia_LargeTreeBench`, not in ctest), puts the mirror of `ossia.client` in front of a synthetic tree the size of a Live set of 64 tracks of 8 devices (342,992 leaves, 46.6 MB), served on the loopback by a server that takes a host's time per answer. Its reference numbers are in `tests/Network/LargeTreeBench.md`. `[path-changed-burst]` and `[large-tree]` of `tests/Network/ReproLargeTreeTest.cpp` check the two corrections below on the same server, `[namespace-reread]` and `[sliced-apply]` the tree applied by the polling thread only, in slices. Its scenario `apply` measures what applying a reading costs, without the network.

### Fixed

- OSCQuery client: an explicit read of a parameter nothing follows
  (`ossia_parameter_get_value` of the C API, `Parameter.GetValue` of Unity)
  less than a second after a reading of the tree gave the value of that reading
  without asking the server: `tree_fresh_window` applied to it as to
  `namespace`. A change the server made before it applied the `LISTEN` of a
  client that had just started to follow the parameter never reached that
  client: `Ossia.Remote` binds, reads the value, then listens; a value the
  server pushed right then was lost (`ClientTests.TreeReadAndValuesBothWays` of
  the Unity package, PlayMode: 0.3 kept instead of 0.8). The window now applies
  only to the bulk refresh of ossia-max (`refresh_followed_values`,
  `namespace`); an explicit read asks the server, at most once every 100 ms as
  before (`[unity-client]` of `tests/C/unit-tests/unit-tests-c-network.cpp`,
  red before the correction; `[bulk-refresh]`). Found by the PlayMode tests of
  the Unity package before this Release; `2.1.0+prism.12` does not have it.
- C API: `ossia_device_free` of a mirror removed its nodes while its HTTP thread
  could still apply the answer of a value read to one of them (ThreadSanitizer,
  5 runs of 5 in `C API: an answer older than a write of this client does not
  undo it`, once the read is sent again). The mirror is now stopped, its
  threads joined, before its nodes go.
- Max: Max could crash when it quit while an `ossia.client` was reading from an
  OSCQuery server (`EXC_BAD_ACCESS` on the thread `ossia oscq http`). The
  mirrors of the devices found over mDNS are statics of the library: they
  stopped only in `exit()`, after spdlog's registry, a static too, had been
  destroyed, and a reading that failed in the meantime (a node already removed
  from the server, a mirror still being built) logged its error through a
  logger that no longer existed. A quit task of Max now stops the network
  threads of every mirror (those found over mDNS, the builds in progress, and
  the clients' devices) before `exit()`.
- Max: quitting Max, or freeing an `ossia.client`, while a mirror was being
  built on a server that accepts the WebSocket and never answers the tree
  request waited for that build until it timed out (30 s, Max frozen), then
  wrote two HTTP errors in the console. The build is now given up: it stops at
  its next step, is waited for 2 s at most, and writes nothing.
- Max: Max's main thread was held for seconds, then minutes, after a large tree
  change of a device (a Live set of 64 tracks, 47 MB): `ossia.client` sent a
  message for each node created or removed, each with a symbol of the full
  address, which Max keeps (about 1.3 ms a node on that tree, measured inside
  Max: a track has 5,278 nodes). Since the tree changes are applied on the main
  thread, this held it; before, it held Max's scheduler. A batch of changes now
  costs a counter and a path each, and one message (see Behavior changes). The
  per-node messages are those of ossia: **ossia-prism 2.1.0+prism.12 and ossia's
  `master` have this cost**, on the scheduler thread.
- OSCQuery client: a value read that failed (404, the node gone from the server)
  put every later answer on the parameter read before it: the answers were paired
  with the reads in order, and a failed read never took its place. Each read now
  carries its address and who waits for it (`[value-pairing]`, red on the former
  code, polled or not). ossia's `master` pairs them the same way. **ossia-prism
  2.1.0+prism.12 has this defect.**
- OSCQuery client: the value reads still to send for a node the server removed
  were sent, and came back 404; they are dropped when the node is removed
  (`[value-reads-cancelled]`: 17 of 1,276 reached the server; before, 234 in the first 1.5 s, and the rest after). The
  reads of a polled mirror are applied on the polling thread, as its tree
  changes are.
- Max: the message `namespace` read the value of each parameter nothing follows,
  one request each: on a Live set of 64 tracks, 394,442 requests answered in 77
  ms each by LiveOSCQuery, about 8 hours, and a line in the console for each read
  of a track deleted meanwhile. This came from PRISM (`2.1.0+prism.12`, the read
  of a parameter nothing follows), not from ossia. Now one reading of their tree
  (`[bulk-refresh]`), and the errors of value reads give one line, then at most
  one a second with how many failed (`[value-read-errors]`: 2 lines for 100
  failures). **ossia-prism 2.1.0+prism.12 has this defect.**
- OSCQuery client: the tree changes and the readings that come of them are put
  in the mirror's queue by the WebSocket thread (`PATH_REMOVED`, `PATH_ADDED`)
  and by the HTTP thread (the reading of a `PATH_CHANGED`), and applied by the
  thread that polls: the queue was a single-producer queue, which two threads may
  corrupt, and which builds with ThreadSanitizer replace with a queue that keeps
  the order of each thread only. A path removed then added again could end
  removed (`[command-order]`: 20 rounds of 20 under ThreadSanitizer). The queue
  now keeps the order across threads. ossia's `master` puts in it from the
  WebSocket thread only. **ossia-prism 2.1.0+prism.12 has this defect** (the
  reading of a `PATH_CHANGED`, from the HTTP thread).
- OSCQuery client: a polled mirror applied a removal (`PATH_REMOVED`, the tree
  read again without some nodes) a subtree at once: a track of the Live set held
  the main thread for its 5,278 nodes. Removals now go in the slices of the
  budget too, the deepest first (`[sliced-removal]`: longest call 10 ms, 120 ms
  before with a cost of 20 µs a node).

- Max: `ossia.client`, and the mirrors ossia-max builds for the OSCQuery devices announced over mDNS, never connected to a device whose tree takes more than 3 s to come, as Live with a large set: the attempt waited 3 s for the tree, destroyed the mirror, and tried again a second later, without end (in the bench: 15 attempts in 60 s, none connected, each WebSocket open 3.06 s). The attempt now waits for the tree as long as the HTTP client does (30 s at each step), and a tree that fails ends it at once (a `GET /` answered 500: 0.07 s instead of 3.07 s). `oscquery_mirror_protocol::update()` keeps its 3 s, and returns false for a tree that failed.
- Max: Max could crash (`EXC_BAD_ACCESS`, or an abort) when an `ossia.client` connected by name, or polled its device, while the main thread walked the device's tree: `namespace`, the explorer, the objects being registered. `ossia.client` applied the tree changes the server sent (`PATH_ADDED`, `PATH_REMOVED`, the paths read again after `PATH_CHANGED`) from its poll clock, which Max runs on its scheduler thread when Overdrive is on, while the main thread walked the same nodes; the crash report of Max 9.2.1 shows both stacks at once, a node removed on the scheduler thread (`client::poll_message`, `run_commands`, `remove_child`) and the same node read on the main thread (`node_base::get_namespace`). The removals of a device that changed while no client polled it wait in its queue: the next `ossia.client` that connects by name applies them at once. Reproduced in Max: tracks deleted in Live while no patch was open, then a patch connecting by name and asking `namespace`: a crash at the first try. The poll, the connection and the reconnection of `ossia.client` now run on Max's main thread (the clocks only set qelems), and the tree changes are applied there in slices of 10 ms at most, the rest at the next poll, at once: on a Live set of 64 tracks, a reading of the tracks takes 110 to 120 ms to apply whole, the tree read again 300 ms. Values do not go through it and keep their path. **ossia-prism 2.1.0+prism.12, the latest Release, has this defect**, as ossia's `master` and ossia#876 have.
- OSCQuery client: the tree read again (`update`, the message `update` of `ossia.client`, the connection by URL) was applied on a network thread, the HTTP thread of the mirror, while the thread that polls the device could be walking it (`[namespace-reread]` of `tests/Network/ReproLargeTreeTest.cpp`, under AddressSanitizer: a node freed by the reading and read by the polling thread, 3 runs of 3; under ThreadSanitizer: data races, then an abort, 5 runs of 5; the same on the code of 2.1.0+prism.12). A mirror polled as ossia-max polls it (`set_polled`) applies every change of its tree only in `run_commands` and `run_commands_for(budget)`, the tree read again included, merged into the nodes there are instead of cleared and built again: an `ossia.remote` stays bound through it. `update` of `ossia.client` no longer waits for the tree: the values come out once it is applied. **ossia-prism 2.1.0+prism.12 has this defect.**
- OSCQuery client: at each `PATH_CHANGED` the mirror opened a new HTTP connection to read the address again, whatever was under way; on a server that takes seconds per reading, they piled up (24 at once in the bench, 14 TCP connections between Max and Live). A path is now read once at a time; a `PATH_CHANGED` received during its reading gives one more, after it; a reading of an ancestor covers the path when it was asked after the `PATH_CHANGED`, otherwise the ancestor is read once more. The requests go through two queues, one connection each: the tree, and the rest (values, `HOST_INFO`, commands) in the order they were asked. 10 `PATH_CHANGED` during a reading: 2 readings instead of 10, 2 HTTP connections at once instead of 55.
- Tests: `C API: asio server knows a sender by its address and port` failed now and then in a full run of the suite, right after a build. The application firewall of macOS, when it is on, holds the first flow from another address than the loopback that a binary it does not know yet receives, while it decides on that binary: 1.5 to 3.5 s, once 48 s, longer than the 2 s the test waited for its datagram. Before the check, a warm-up datagram from the same address is now waited for, up to 10 s; the test is skipped only if it never comes, with the reason in its output (`ctest -V`, `Testing/Temporary/LastTest.log`). On failure, the test also says whether its datagram left, from which interface, and what the server saw (`?PEERS`). Measured: 21 runs of 21 passed without a build in between; 1 failure in 5 runs of freshly linked binaries without the warm-up; with it, the first run after a build waited 5.7 s and passed. Mutation: a warm-up of 0 s skips both cases.
- Max: `get protocols` of an `ossia.device` lists its OSCQuery server, and `get oscquery_clients` its clients. Both looked for the server of the C API, which `ossia.device` does not build: after `expose oscquery`, `get protocols` gave a `protocol` message without arguments, and `get oscquery_clients` gave `oscquery_clients_size 0` with clients connected. What they report is now built in `device_protocols.cpp`, without Max, and tested there (`tests/Network/DeviceProtocolsTest.cpp`): before, the server of `ossia.device` not listed and none of its 2 clients; after, the server with its OSC and WebSocket ports, and both clients, with the UDP port they stream to, or -1 for the one that receives over the WebSocket. Not run in Max. Same code in ossia 2.1.0.

### Changed

- Tests: `ClientTests.TreeReadAndValuesBothWays` of the Unity package (PlayMode)
  waits for the server to list the `LISTEN` of `/level` before it pushes a
  value: a value changed before the server applied the `LISTEN` does not reach
  the client (README, Known limits).
- Unity: the example `CustomDevice.cs` serves its device with the OSCQuery server the Controller uses, on a network context of its own, which `OnApplicationQuit` frees before the reset of the library: the server that does not send a client's own values back to it and arbitrates crossing writes (`ReproWebSocketTest`). It used `new Ossia.OSCQuery (osc, ws)`, the server of the C API, which in `2.1.0+prism.12` did neither (on this base it does both, see Added). Its scripts compile (`tools/check_unity_scripts.sh`), and `PlayCycleTests.StopWithCustomDeviceAndAClient` passes with it (a new project, Unity 6000.3, batchmode: EditMode 26 of 26, PlayMode 37 of 37).

## [2.1.0+prism.12] - 2026-11-11

A client gets only the addresses it listens to, and the server applies `ACCESS`; `?PEERS` and `CLIENT_NAME` say who follows what under neutral names; a read of a parameter nothing follows no longer waits for the server; the server follows the OSCQuery proposal where it did not; Max makes one connection to a device announced again, and its console no longer shows red lines for clients that leave as they connect or servers that close as a client stops.

### Behavior changes

- OSCQuery server: `ACCESS` is applied. What a client writes to a read-only parameter (`GET`) is ignored, over UDP, over the WebSocket, as JSON and through a pattern; `?VALUE` on a write-only parameter (`SET`) answers 204. What stops working: a client that writes over the network to a parameter published as `GET`. A value set locally, by the patch or the script, is not affected.
- OSCQuery server: as in the proposal, a client gets only the addresses it sent `LISTEN` for, one address each, and `IGNORE` stops one: a `LISTEN` on a container delivers nothing below it, and a client that never sent `LISTEN` gets no value. An address counts from the moment the server has read its `LISTEN`. The libossia mirror sends `LISTEN` for every parameter that has a callback (`ossia.remote`, `bind` of `ossia.v8connector`, `Ossia.Remote`), and reading a parameter without one asks the server for its value, without waiting: the read returns the last value known, and asks at most every 100 ms for an address (one request in flight, given up after 1 s); an answer older than a write of this client is dropped, so it never brings back the value the write replaced (`C API: an answer older than a write of this client does not undo it`). Read every frame (an `Update` of Unity, a `metro` on `namespace` in Max), it took 0.5 to 1.2 ms and sent 60 requests per second when it waited for the answer; it now takes 0.01 to 0.03 ms and sends 9 to 10 per second; 50 parameters read in one frame took 67 ms, now 2 to 6 ms. A callback (`ossia.remote`, `Ossia.Remote`) is the way to follow a value. What stops working: a client that relied on receiving values without sending `LISTEN` for them, or on receiving the addresses it did not listen to.

### Added

- OSCQuery server: `?PEERS` and `CLIENT_NAME`, declared in the `EXTENSIONS` of `HOST_INFO` (specification: `propositions/oscquery-peers-extension.md` of PRISM). `?PEERS` answers at the root only: the clients (address, port, the name a client gave, its OSC port, the addresses it listens to, its packet count) and the senders of OSC that are not clients, most recent first; what the server cannot fill is left out. `CLIENT_NAME` names the client that sends it. Tests `C API: ?PEERS ...`.
- OSCQuery client: the mirror gives its name with `CLIENT_NAME` to a server that declares it, else with `PRISM_NAME` to a server that declares `PRISM_CONNECTIONS`.
- OSCQuery client: a `PATH_CHANGED` makes the mirror read the address again, as the proposal says: the node is created or reloaded, a 404 removes it as `PATH_REMOVED` does; on the root, the whole tree is read again.
- `tools/prism-map` reads `?PEERS` when a server declares it, else `?PRISM_CONNECTIONS`.

### Deprecated

- `?PRISM_CONNECTIONS` and `PRISM_NAME`, kept unchanged during the transition to `?PEERS` and `CLIENT_NAME`, are to be removed in a later version.

### Fixed

- OSCQuery server: `LISTEN` and `IGNORE` with a `DATA` that is not a string are ignored. `{"COMMAND":"LISTEN","DATA":12}` from any peer of the network took the server down.
- OSCQuery server: a node not found answers 404 and a bad request 400; both ended as 500. A 204 is no longer logged as an error by the HTTP client.
- OSCQuery server: a number that is not finite and a map are written as `null`: one such parameter made the whole tree unreadable for a strict JSON parser.
- OSCQuery server: `HOST_INFO` declares `ECHO` as the device has it (it said true with the echo off, the default), and declares `EXTENDED_TYPE`, which it writes.
- OSCQuery server: a UDP sender is known by its address and its port: two clients on two machines with the same source port were taken for one.
- OSCQuery server: one `ATTRIBUTES_CHANGED` for a new parameter (there were two), and none after `PATH_REMOVED` for the parameter of the removed node.
- OSCQuery server: an attribute query agrees with the tree: an attribute a node does not have is `{}`, an attribute the server does not know is 204 (it gave `null`, `"none"` or another value).
- OSCQuery server: the fragment of a URL is disregarded, as the proposal says.
- OSCQuery client: the value of a parameter the server adds comes once, however late the second change of the parameter, and when a Remote reads it before following it (it came twice: `ClientTests.AddressAddedLaterGetsItsValueOnce`, `C API: an added parameter read then followed gets its value once`).
- Max: the listener of `_oscjson._tcp` keeps the connection it is building to a device that withdraws and makes its announcement again: a server that restarted got two connections of the package, the first dropped. Measured with the bench of TouchDesigner 0.3.5: 4 to 5 connections of the package per run, 1 to 2 times two at once, in 5 runs with `2.1.0+prism.11`; 3 per run, one after each restart of the server, never two at once, in 2 runs.
- Tests: the tests of UDP senders are reported as skipped on a machine with no interface other than the loopback; they counted as passed.
- OSCQuery client: an HTTP error names the host, the port and the request (`HTTP Error: <host>:<port><request>: <error>`). The line `HTTP Error: Host not found (authoritative)` seen in Max's console named neither: on macOS, a device found by name is reached at the host name of its announcement, which each request of the client resolves again, and a name that does not resolve at that moment gave that line with nothing to tell which device. Test `C API: an HTTP error names the host and the request`.
- OSCQuery server: a client that leaves as soon as its WebSocket is open is no error. It put `oscquery_server_protocol::on_connectionOpen: remote_endpoint: Invalid argument` in red in Max's console, with `2.1.0+prism.11` as well: such a client has no address any more when the server takes it. It was never in `?PEERS`, and the clients that stay are listed with their address and port as before. Tests `C API: asio server: a client that leaves as it connects is no error` and its WebSocket++ counterpart; in Max, `tests/Max/check_console.py`, 200 such clients against an `ossia.device`: the line many times with `2.1.0+prism.11`, none after.
- OSCQuery client: a mirror stopped while its server is closing the connection is no error, and stops at once. It put `Error when stopping WS server` in red in Max's console, with `2.1.0+prism.11` as well, and waited for the server to end the connection, up to the 5 s of the WebSocket closing handshake. Test `C API: a mirror stopped as its server closes is no error`: 5.1 s and the red line before, 0.4 s after; in Max, `tests/Max/check_console.py`, the `disconnect` of an `ossia.client`: 4.70 s and the line with `2.1.0+prism.11`, 0.05 s and no line after.
- Unity: the sample "Follow a device" keeps following Max when Unity loses the focus. It has no Controller, which sets `Application.runInBackground`, so Unity paused play as soon as Max was clicked, and the cube stopped following (found by hand on `152eba718`). `FollowADevice.cs` sets it as it wakes, and the Unity README states the host condition: Unity must keep playing without the focus.
- Unity README: running the package's tests in a new project needs `"com.unity.test-framework": "1.6.0"` in the `dependencies` of `Packages/manifest.json`, as well as `"testables": ["io.ossia.ossia-unity"]`; the README gave only the second (found by hand on `152eba718`).

## [2.1.0+prism.11] - 2026-11-09

Max no longer freezes when a Minuit device leaves the network, nor announces services without end when one comes; its connections to announced devices name the package; an `ossia.remote` gets the value of a node added while connected once; and a value written to the inlet of `ossia.parameter` is no longer lost while the object outputs a value of the network.

### Added

- Build: configuring the Max package stops when the first line of `docs/prism/LISEZMOI.txt`, which the package carries at its root, is not `ossia-prism <version of the package>`, or when the sources are built at a release tag other than `v<version>` (`src/ossia-max/check_version.cmake`).
- Tests: `tests/Max/check_minuit.py`, a Minuit device that comes makes no service of Max's own on the network, and one that leaves does not freeze Max (it freezes a Max with the defect, and asks for `--may-freeze`); `minuit_listener_device_does_not_announce`, the same without Max; `oscquery_directory_names_its_client`, the name the package gives a server; `oscquery_mirror_added_node_value_once`, the value of a node the server adds, once; `tests/Max/check_remote.py`, the same in Max, an `ossia.remote` by URL and by name, against a libossia server in another process; `tests/Max/check_outlet.py`, what `ossia.parameter` outputs when a value of the network and a value of the inlet come together; in Unity, `ClientTests.AddressAddedLaterGetsItsValueOnce` and `ClientTests.ServerListsTheClientUnderItsOwnName`, the second a guard: the name of a client of Unity does not change in this version.

### Changed

- Max: the version of the package is `2.1.0+prism.11`; `docs/prism/LISEZMOI.txt` says it (it still said `2.1.0+prism.9`).

### Fixed

- Max: a Minuit device that comes no longer makes Max announce services without end. Each client the listener of `_minuit._tcp` built announced itself, the listener built a client for that announcement, and so on: 2576 services after three runs of the test in one Max, Max at about 700 % CPU, until it quit; each announcement held the scheduler 634 to 745 ms. The clients of the listener no longer announce themselves: one service for one announcement, the metro of the test stopping at most 0.11 s, 3 runs of 3. Same code in ossia 2.1.0.

- Max: a Minuit device that leaves the network no longer freezes Max. The listener of `_minuit._tcp` took its own lock twice on a withdrawn announcement, on the scheduler thread with Overdrive, as soon as the package was loaded; same code in ossia 2.1.0 and up to `2.1.0+prism.10`. With `2.1.0+prism.10`, Max froze 1 s after the withdrawal; after, the metro of the test goes on, 6 runs of 6.
- Max: the connection the package opens to each announced OSCQuery device, which `connect <name>` reuses, gives the server the name `max_client_<process>`, not the name of that device: a map from `?PRISM_CONNECTIONS` no longer shows an edge from a device to itself.
- Max: an `ossia.remote` gets the value of a node the server adds while the client is connected once, not twice: the client read it again for each of the two `ATTRIBUTES_CHANGED` the server sends for a new parameter. Measured on the mirror without Max: 2 values before, 1 after. In Max (`tests/Max/check_remote.py`, by URL and by name): once in 47 runs of 48; twice by URL in one, seen once in 48 runs, before the server's log was kept, not reproduced. Without Max, 2 values once in a full run of the tests on a loaded machine, 0 of 60 when the test ran alone: a known defect, see the README.
- Unity: a `Remote` gets the value of a node the device adds while the Client is connected once: the same fix, in the mirror the Client uses. `ClientTests.AddressAddedLaterGetsItsValueOnce`, with the published packages: twice with `2.1.0+prism.10`, 3 runs of 3; once with `2.1.0+prism.11`, 3 runs of 3.
- Max: a value written to the inlet of `ossia.parameter` while the object outputs a value of the network on another thread is no longer lost without a message. With a consumer of about 100 ms on the outlet: 20 lost in 20 before, none after.
- Tools: `prism_map.py --html` draws an edge from a device to itself as a loop above its box; it was a line of no length, invisible. `test_prism_map.py` closes the sockets of its fake servers, and a test that leaves one open fails. The README of the tool cites the TouchDesigner OSCQuery component, whose server answers `?PRISM_CONNECTIONS` from `oscquery` 0.3.3.

## [2.1.0+prism.10] - 2026-11-05

Taking control, listening on one address, a map of who follows whom and a panel built from a device's tree, for Max and Unity. The Unity package: the crash at the end of Play is gone, an exposed object publishes its transform once, `[Ossia.Expose]` takes bounds, a unit and an access mode. The core: a client reads a value again after a crossing, a boolean is served as `true` or `false`, and the server answers `?PRISM_CONNECTIONS`. Max: the defects of `ossia.client`, `[ossia] @bundle`, `dump` and the range of a list are fixed.

### Breaking

- Unity: `ExposeAttributes` publishes the transform of its GameObject as `position`, `rotation` and `localScale` only. `localPosition`, `eulerAngles`, `localEulerAngles`, `localRotation`, `right`, `up`, `forward` and `lossyScale` are no longer in the tree: they said again what the three say, and, applied back, they disagreed with them (see Fixed). A client that follows or writes one of these addresses gets nothing from it. To migrate: `.../transform/eulerAngles`, `localEulerAngles` and `localRotation` become `.../transform/rotation`, the rotation in world space as a quaternion (x, y, z, w), not three angles; `localPosition` becomes `position`, in world space; `lossyScale` becomes `localScale`, relative to the parent; `up`, `right` and `forward` have no replacement: compute them from `rotation`.

### Added

- C API: `ossia_protocol_oscquery_server_asio_create_bound(context, osc_port, ws_port, address)`, the server of `ossia_protocol_oscquery_server_asio_create` listening on one address: `127.0.0.1` for the clients of the machine, the address of one interface for that network. Such a server is not announced over mDNS. Test `C API: a server on 127.0.0.1 only`: reached on 127.0.0.1, refused through another interface, not announced.
- OSCQuery server: `?PRISM_CONNECTIONS`, declared in the `EXTENSIONS` of `HOST_INFO`, lists the clients connected (address, port, the name an ossia-prism client sends with `PRISM_NAME`, OSC port, sender port, addresses listened to, packets) and the other senders of OSC, the last 256 (address, port, packets, last packet). The clients of the core send their device name when the server declares the extension. Tests `C API: ?PRISM_CONNECTIONS lists the clients and the senders`, `C API: ?PRISM_CONNECTIONS keeps the last 256 senders`.
- Tools: `tools/prism-map/prism_map.py` draws the map of the OSCQuery devices of a network from `?PRISM_CONNECTIONS` (text, JSON, Graphviz or HTML), browsing mDNS or given hosts; tested against fake servers (`test_prism_map.py`).
- Max: `@hold <ms>` on `ossia.parameter` and `ossia.remote`, taking control: after a value comes in by the inlet, the values of the network are held for that long, then the last one held comes out. Checked in Max by `tests/Max/check_max.py`.
- Max: `expose oscquery <OSC port> <WebSocket port> <address>` on `ossia.device` listens on that address only, and is not announced over mDNS; the outlet adds the address to `expose 1 oscquery <ports>`. Checked by `tests/Max/check_max.py`.
- Max: `extras/ossia.panel.html`, a page that builds a control for each parameter of an OSCQuery device from its tree, follows it over the WebSocket and holds a control for 500 ms after the user releases it; `examples/ossia.panel.maxpat` opens it in a `jweb` next to an `ossia.parameter @hold 500`. Logic tested outside a browser (`tests/Network/OssiaPanelTest.js`).
- Max: a PRISM tab in the help of `ossia.parameter`: `@hold`, `dump`, and `[pattr]` patched into the inlet.
- Unity: `[Ossia.Expose]` takes `Min`, `Max`, `Unit` and `Access` (`Tests/Runtime/ExposeOptionsTests.cs`).
- Unity: `Controller.listenAddress`, the address both ports listen on; on one address the device is not announced (`Tests/Runtime/ListenAddressTests.cs`).
- Unity: the events `ExposedObject.Received (name, value)` and `Remote.Received (value)`, raised for each value received from the network; the sample "Custom parameters" pauses its spin while a client sets the rotation (`ClientTests.RemoteRaisesReceivedForTheValuesOfTheDevice`).
- Tests: `tests/Max/check_max.py`, the fixes of Max checked in a running Max, with no click and without quitting it; `tests/binary_paths.py`, no path of the build machine in the binaries of a package.
- Unity: `Ossia.Controller.Hold()` and `Ossia.Controller.Let(bool playStops = false)` are public: a script that builds its own device, as `CustomDevice.cs` does, counts it with the Controllers and the Clients, so that the reset of the library, when Play stops, waits for all of them.

### Changed

- Max: `[ossia.client <name>]`, created with a name only, takes that name and connects nothing; it sent itself a `connect` with no argument every second. `connect` with no argument prints the help of the protocols once.
- Max: `ossia.client` connected by name takes the tree of the listener's mirror instead of reading it again: no node removed and created again, no `ossia.remote` registered again.
- Unity: `[Ossia.Expose]` without a name takes the name of the field or property; the public fields a script inherits are exposed; a `Vector2`, `Vector3` or `Vector4` has no unit of its own (the transform's `position` keeps `position.cart3D`); `ExposeComponents` no longer prints a line per property.

### Removed

- Max: `@trim_address` of `ossia.v8connector`, which nothing read.

### Fixed

- OSCQuery server: a boolean is served as `true` or `false`; it was `null` (`value_to_json.hpp`). Test `C API: a bool is served as true or false`.
- OSCQuery client: when a value received crosses one the client sent on the same address less than 500 ms before, the client asks the server for the value 100 ms later. Against a server that does not answer crossed writes, 20 divergences in 20 crossings before, 0 in 100 after. A value read again that did not change is not a new one: what follows the parameter does not get it twice. Tests `C API: a mirror reads the value again after a crossing`, `C API: a value read again that did not change is not a new value`.
- OSCQuery client of asio (`oscquery_mirror_asio.cpp`): it declares the port its values leave from; it declared a random one, and a server with echo sent the client's values back to it. Test `C API: ossia_device_set_echo spares an asio mirror`.
- Max: `@reconnect 0` on `ossia.client` also stops the attempts of a first connection that fails.
- Max: `[ossia]` groups what its objects push during a tick in OSC bundles (`@bundle`); the attribute did nothing.
- Max: `dump` on `ossia.parameter` and `ossia.remote` sends every attribute by the right outlet; it was written as a value.
- Max: a list parameter bounded by `@min` and `@max` carries the range on every component; it was on the first only.
- Builds: the binaries no longer hold the paths of the machine that built them (`-ffile-prefix-map`); 70 such strings in the Max package before, 0 after.
- Unity: with Send Updates, the `Controller` no longer sets back a value an exposed object published itself when the object publishes before the `Controller` reads its message queue in the frame (the same execution order, 0, for both). The guard of `2.1.0+prism.9` kept the last publication only: the value of the frame before, sent at the end of that frame, came back after the object had published the one of this frame, and was applied. Measured in the demo, a field `rotation` went back 394 times in 4.1 s, to its own value, with no value from the network; in the test, the angle went back in 60 frames of 120 and the object turned at half its speed. A binding now keeps the values it pushed until each comes back. Play Mode test `TurningObjectTests.AngleNeverGoesBack`: a script turns an exposed object while a client sets its speed over OSC, the object publishing first.
- Unity: `ExposeAttributes` published every `Vector3` and `Quaternion` property of the transform (`rotation`, `eulerAngles`, `up`, `right`, `forward`...). Applied back, they disagreed: `up` and `right` hold a part of the orientation only, and the object took another one; with the values set back each frame, the cube of the demo alternated between two fixed angles. Play Mode test `TurningObjectTests.TransformValueWrittenBackGivesTheOrientationRead`: while a script turns the object and a client sets its speed, a client writes back, one at a time, each transform value as it read it; `right` gave `(0, 202.5, 0)` for `(20, 202.5, 0)`, `up` another orientation.
- Unity: leaving Play in the editor with an `Ossia.Client` connected no longer crashes Unity. In `2.1.0+prism.9`, the `OnApplicationQuit` of the Controller reset the library (`ossia_device_reset_static`), which deleted the Client's mirror with the Controller's device; the Client, disabled afterwards, freed that mirror again in `OnDisable`: a SIGSEGV, a bus error or an abort in `ossia_device_free`, at the first Stop or later. The Controllers and the Clients now count the devices they hold, and the library is reset once the last of them has freed its own. Edit Mode test `PlayCycleTests.StopWithAClientConnected`: a Controller, a Client that follows it and a Remote, Play then Stop twice. A player quits in the same order: not measured.
- Unity: the `Controller` reads the value each message of its queue carries, not the value the parameter holds when it reads the queue: two messages of an address in one frame applied the same value twice, and a value the object published could count as received. A value that a later one replaced before the queue is read is not applied: the field keeps what the parameter and the clients hold.
- Unity: the example `CustomDevice.cs` no longer resets the library unconditionally in its `OnApplicationQuit`, which crashed Unity the same way when a Client was in the scene. It holds its device through the shared count (`Controller.Hold()` once `newDevice` is made, `Controller.Let(true)` in `OnApplicationQuit`), and the reset that frees `newDevice` and its ports waits for the Clients and the Controllers. Edit Mode test `PlayCycleTests.StopWithCustomDeviceAndAClient`: `CustomDevice` and a Client that follows it, with a Remote, Play then Stop twice, the ports free after each Stop.

## [2.1.0+prism.9] - 2026-11-03

Unity package: Send Updates on by default, no echo of a received value, a Controller that frees its ports when it is destroyed, the server of ossia-max with the changes of a frame in OSC bundles, and a client, `Ossia.Client` and `Ossia.Remote`, that follows a remote device. C API: five functions for a client and for a server that sends bundles. Max package: a PRISM tab in two helps; its objects are those of `2.1.0+prism.8`, but an `ossia.device` exposed over OSCQuery behaves differently through the core it is built on: it no longer sends a client's value back to it, and it answers a crossed write. The core: the OSCQuery server of ossia-max knows which client a value comes from, and answers the writes that cross one of its values.

### Added

- Max: the helps of `ossia.device` and `ossia.client` have a PRISM tab, with examples on ports 7411 to 7414: for `ossia.device`, `expose oscquery` and the mDNS announcement, `announced <name>`, `stop <index>`, `@bundle`; for `ossia.client`, connection by name and by address to a device of the tab, reconnection and `@reconnect` as it behaves, the loop of `[ossia.client <name>]` at its creation, the tree read again by name, `@bundle`, values in both directions.
- Unity: `Ossia.Client` follows a remote OSCQuery device, by its mDNS name or by `ws://host:port`, on a thread of its own, shows where the connection stands, applies the tree changes, and connects again every second when the server goes away, until it is back. `Ossia.Remote` binds a field or a property of a script to an address of that device, both ways, on the main thread: every change of the field leaves whatever its source, a value received does not go back, and the changes of a frame leave in one OSC bundle. Measured against a libossia server: the tree read, the server's value applied, the field sent (script, Inspector, animation), 0 echo over 5 s of concurrent writes, reconnection, connection by name, eight changes of a frame in one datagram.
- Unity: the sample "Follow a device", a scene that follows the device `follow_me` of the Max patch `FollowADevice.maxpat`: Max sets a cube's size, color and spin, Unity sends its angle back.
- C API: `ossia_device_connected` (whether a mirror's WebSocket is up), `ossia_device_run_commands` (applies the tree changes a mirror received), `ossia_device_set_echo` (a server forwards a client's value to its other clients), `ossia_device_push_bundle` (sets values and sends them as OSC bundles) and `ossia_protocol_oscquery_server_asio_create` (the OSCQuery server of ossia-max, on a network context). Each has its test (`tests/C/unit-tests/unit-tests-c-network.cpp`).
- Tests: the cross bench of the Unity package with Max and TouchDesigner (`tests/Unity/cross/cross_run.py`), one command and no click: Unity as server followed by Max, TouchDesigner and a second Unity, Unity as client of Max and TouchDesigner, by address and by name, values both ways, the echo counted on each side, 20 crossed writes per pair, and the sample "Follow a device" with its Max patch; `RESULT: PASS`. The "doc only" test of "Follow a device" in a new project (`doc_follow.py`): `RESULT: PASS`.
- Unity: `forwardToClients` on the Controller, on by default: a value one client sends reaches the other clients, never its sender (`Tests/Runtime/ForwardTests.cs`).
- Unity: Play Mode tests of a client and Unity writing the same address (a libossia OSCQuery mirror in the test, a script, the Inspector, an animation), and of a Controller destroyed then created again on the same ports; an Edit Mode test of the default of Send Updates.

### Changed

- Unity: Send Updates (`sendUpdates` of `ExposeAttributes` and `ExposeComponents`) is on by default: what changes in Unity reaches the clients without a box to tick. The box stays, to turn it off, and a scene keeps the value it saved: the sample "Exposed cube" keeps it unchecked, "Custom parameters" checked. A change of behaviour, not listed under Breaking: the binding had no user yet.

- Unity: the Controller exposes its device through the OSCQuery server of ossia-max (it was the WebSocket++ server of the C API), on a network context a thread of the Controller runs; the values received still wait for the main thread. What the exposed objects change during a frame leaves at its end, in OSC bundles: eight fields changed in one frame reach a client in one datagram, where they took eight. `bundles` on the Controller, on by default, turns it off.

- Max: the version of the package is `2.1.0+prism.9`. Its objects and helps are unchanged except the PRISM tabs; `ossia.device` behaves differently through the core (see Fixed).

### Fixed

- Unity: a value received from a client does not leave again. With Send Updates, it was applied to the field, then seen as a change and pushed back to every client that listens, its sender included. Measured with a client and a script writing the same address in turns for 5 s, 297 writes each: before, every value the client wrote came back to it (298, its 297 writes and its last one), none after; the client then receives the script's 297 values and its last one, Unity and the client end on the last value written, and nothing moves once both stop. The server forwards it to the other clients instead (`forwardToClients`, below).
- Core, Max and Unity: crossed writes no longer diverge. When the server sets a value (a change in Unity, in a Max patch) and a client writes another one to the same address in the same instant, each value crosses the other: the server applied the client's value last, the client applied the server's after sending its own, and each kept the other's. The server now answers a client's write that comes less than 100 ms after it sent that client a different value on that address with its final value, to that client only; the answer opens no window, and a write past it, or that leaves the value sent, gets nothing (`oscquery_server_protocol_base::set_crossing_window`). Measured with the C API, a server and a client, 20 crossings: 20 divergences before, 0 after; with a second client and the echo on, 20 and 0; Unity's Controller and a client, 0 in 20. Listed under Fixed, and a change of behaviour as well: in this case only, a value goes back to its sender. Within the window the server cannot tell a crossing from a write made right after receiving its value: such a write gets its own value back, once.
- Core, Max and Unity: the OSCQuery server of ossia-max sent a value it forwards back to its sender too. When its device echoes (what `expose oscquery` sets in `ossia.device`, `forwardToClients` in Unity), the server forwards a client's value to its other clients; it did not tell which client the value came from (`oscquery_server_protocol_base::on_osc_message`, `on_binary_ws_message`). It now knows the client by the UDP port its values come from, as the WebSocket++ server does, and by its connection over the WebSocket. Measured with the C API, two clients A and B: B receives what A writes, A does not, over UDP and over the WebSocket; before, A received its value back (1 value). Measured in Max 9 with the cross bench (`tests/Unity/cross/`), an `ossia.device` exposed over OSCQuery and followed by a Unity client that writes 20 values: 20 came back to the client with the library of `2.1.0+prism.8`, none with that of `2.1.0+prism.9`.
- Unity: a `Controller` destroyed without leaving Play frees its device, its ports and its mDNS announcement. The C API keeps a device by its name until it is freed: the Controller kept its server, and a new Controller of the same name got the old device back, its tree and its server, its own server failing on the ports (`Underlying Transport Error`). An exposed object stops publishing once its Controller is gone.

## [2.1.0+prism.8] - 2026-11-02

Documentation, and one fix in the Unity package: no object of the Max package behaves differently from `2.1.0+prism.7`. Published for macOS universal (Apple Silicon and Intel), as `2.1.0+prism.7`.

### Added

- Unity: the sample "Custom parameters" (Package Manager, Samples): the script `CustomParameters.cs`, whose fields `speed` (`float`), `axis` (`int`), `spin` (`bool`), `color` (`Color`) and `size` (`Vector3`) are marked `[Ossia.Expose]` and turn, scale and color a cube, exposed under `/Shape/CustomParameters`; its scene, with an `OssiaController` and `ExposeAttributes` sending updates; and the Max patch `CustomParameters.maxpat`, an `ossia.client` connected by name with one `ossia.remote` per field. The build writes a `.meta` file for each script of a sample, its GUID derived from its path, so that the sample's scene finds its script once imported.

### Changed

- Unity: the package's README is rewritten: installation from a new project, declaring your own parameters with the code of the sample, the tree a client gets (`curl` output), the values in both directions and Send Updates, the accepted types, the limits of `[Ossia.Expose]` (a name only: no range, unit, access mode), `ExposeComponents` with an example, `CustomDevice.cs` and its port conflict with the `Controller`, a reference of every component with its defaults, troubleshooting. The upstream section, whose paths and settings no longer applied, is removed. `LISEZMOI.txt` becomes a short English pointer to the README.
- Max: the README gives the installation and the update in English, declaring parameters with `ossia.v8connector` and the tree a client gets, the attributes of the object and of `add` with their defaults, the helper's functions, the limits not written before, a troubleshooting table and the cross test with Unity; the upstream README, whose downloads install the official package, is replaced by a short section on upstream. `docs/prism/LISEZMOI.txt`, copied at the root of the package, becomes a short English pointer to the README.
- Max: the reference of `ossia.v8connector` lists `get` and `namespace` with what they output, and the defaults of its attributes (`@priority` is a float); the reference of `ossia.client` documents `get devices` instead of a `getdevices` message that does not exist, and the messages of its outlet; the reference of `ossia.device` names `announced` on its outlet. The help of `ossia.v8connector`: the right outlet's messages, a sentence on models that contradicted the README, and the platforms line no longer tied to `2.1.0+prism.5`. In its Basic tab, the comments that overlapped once their text was longer are moved and resized.
- Max: `@reconnect` of `ossia.client` is documented as the code behaves: it governs only the attempts after a loss. A first connection that fails, an unreachable URL or a name not found, is tried again every second whatever `@reconnect` says, until it succeeds, a `disconnect` or a new `connect`, as in ossia 2.1.0. The notes of `2.1.0+prism.6` said that `@reconnect 0` stops the attempts without this limit; the reference of `ossia.client` said that off, nothing is tried.
- Max: the README writes `stop <index>` for `ossia.device`, `stop 0` for the first `expose`, in the known defects and the troubleshooting; it said `stop`, which the object refuses with "missing arguments for message "stop"".
- Max: the README and the reference of `ossia.client` say that `[ossia.client <name>]`, created with a name only, sends itself `connect` without argument as it is created, then, every second, `connect` with nothing after it on its outlet and the help of the protocols in the console, until a `connect` with arguments or a `disconnect`; the notes of `2.1.0+prism.6` described the attempts of `connect <name>` and not this. The README also explains why a connection by name reports every node removed then created: the client reads the tree again.
- Unity: the patch of the sample "Custom parameters" creates `[ossia.client]` without argument; with `[ossia.client custom]`, it printed the help of the protocols every second from its opening.
- Unity: the Package Manager's menu item is "Install package from tarball…" in Unity 6.3; the notes of `2.1.0+prism.7` said "Add package from tarball".

### Fixed

- Unity: with Send Updates checked on `ExposeAttributes`, the `Controller` set back a field or a transform value to what `ExposeAttributes` had published the frame before, once Unity called the script that changes it between the two (Unity chooses that order). The values a binding pushes come back to it through the `Controller`'s message queue, and were applied again: the cube of the sample "Custom parameters" turned by jerks, measured in the editor at 60 frames per second at 0.45 to 0.6 times its speed, 1.0 with the fix. A binding no longer applies the value it published while the parameter still holds it; a value from a client is applied as before. The binding is that of ossia 2.1.0 (`unity3d/impl/ParameterBindings.cs`).

## [2.1.0+prism.7] - 2026-11-02

Published for macOS universal (Apple Silicon and Intel): the Max package and the Unity package. Windows x64 to come: same version, added to the Release later.

Max package **ossia-prism**: its objects behave as in `2.1.0+prism.6`. The changes of the core below serve the Unity package; ossia-max calls none of them.

Unity package **ossia (PRISM)** (`io.ossia.ossia-unity`), for macOS universal, installed with the Package Manager's "Add package from tarball". Tested with Unity 6.3 LTS on Apple Silicon, in the editor and in macOS players, Mono and IL2CPP. Not tested: macOS Intel, Windows, Linux, iOS.

### Added

- Unity: the `Controller` has the fields `deviceName`, `oscPort` and `wsPort`, set in the inspector; their defaults are the values fixed before in the code: `unity`, 1234, 5678.
- Unity: the `Controller` field `runInBackground` (on by default) sets `Application.runInBackground` at runtime, without changing the project settings, so that the scene keeps following the values received when Unity loses focus.
- Unity: the `Controller` reads the name its device is announced under over mDNS (field `resolveAnnouncedName`, on by default), on a thread of its own that browses for two seconds once the server runs: read-only property `AnnouncedName`, a console line, and a warning when the system announced it under another name than `deviceName` (`unity (2)`, the name being taken on the network). Before, nothing said so.
- C API: `ossia_oscquery_list_devices`, the OSCQuery devices announced over mDNS (name, host, WebSocket port) within the given browsing time, freed with `ossia_oscquery_devices_free`. No effect in Max: ossia-max does not call the C API.
- `ossia::net::list_oscquery_devices(timeout)`: browses for the given time; `list_oscquery_devices()` still browses for five seconds. No effect in Max: ossia-max calls neither.
- Unity: the sample "Exposed cube" (Package Manager, Samples): an `OssiaController` and a cube whose transform is exposed.
- Unity: Edit Mode and Play Mode tests in the package (`Tests/`): a round trip of each value type, the native callbacks, a second Play, the mDNS announcement and its withdrawal, a cube moved by an OSC message from outside.
- Unity: `LISEZMOI.txt` in the package, and the README's sections on installation, the `Controller`, focus, Max and mDNS.

### Fixed

- Unity: the package the build assembles installs and compiles: it carries `ossia.asmdef`, without which Unity compiled none of its scripts, and a `.meta` file for each file and folder, without which Unity ignored them all in a package installed from a tarball (150 assets ignored). Its version is the tag without its leading `v`; its macOS library is enabled for any CPU, no longer for x86_64 only, which the Apple Silicon editor did not load.
- Unity: a player builds: `PresetController.cs` declared its inspector drawer, editor code, outside `#if UNITY_EDITOR`, and any player build, Mono or IL2CPP, failed to compile (`PropertyDrawer` not found).
- Unity: the scene follows the values received when Unity loses focus: with the project's Run In Background off, Unity stopped `Update`, where the `Controller` applies them, until its window was focused again.
- Unity: `Vector4` and `Quaternion` are sent x, y, z, w, the order they are read in and the order of ossia's `orientation.quaternion`; they were sent w, x, y, z. A peer that reordered the components it received from Unity must stop doing so.
- Unity: a `Color32` no longer throws `InvalidCastException`: it is sent and read with components from 0 to 255 (`color.rgba8`).
- Unity: `Value.GetList()` reads the list it is given; it read it as a list of floats, past its end, and a list of ints aborted Unity.
- Unity: every native function the binding imports exists in the library with that signature: `ossia_value_to_char`, `ossia_devices_read_json`, `ossia_preset_set_debug_logger`, `ossia_preset_free_string` and `ossia_devices_get_node_parameter` did not exist (`EntryPointNotFoundException` when called), eight others had a wrong signature.
- Unity: the native callbacks (node and parameter deletion, debug log) are static methods marked `[MonoPInvokeCallback]`, which an IL2CPP player requires; they were lambdas.
- C API: the strings it returns are allocated with `malloc`, as `ossia_string_free` frees them with `free`; some were allocated with `new[]`. `ossia_free_string` (presets) frees them with `free` too, no longer with `delete[]`. No effect in Max: ossia-max does not call the C API.

## [2.1.0+prism.6] - 2026-11-01

Published for macOS universal (Apple Silicon and Intel). Windows x64 to come: same version, added to the Release later.

### Added

- `ossia.device` exposed over OSCQuery: `announced <name>` on the outlet, about a second after `expose`, with the name the device is announced under over mDNS; when that name is already taken on the network, the system announces the device as `name (2)`, and the console warns. Before, nothing said so.

### Changed

- `ossia.client` connected by name (`connect <name>`): when the device's WebSocket goes down while it is still announced, the outlet sends `disconnected` then `connect 0 <name>` within about a second, and the client tries again every second until the device answers; before, it stayed connected to a dead device until the announcement went (60 s after a TouchDesigner killed, never for a server stopped but still announced). `@reconnect 0` stops the attempts, as for a connection by URL, and also after the device is no longer announced.
- An OSCQuery server withdraws its mDNS announcement when it stops (`stop` on an `ossia.device`), before it closes its connections; before, only when it was destroyed.

### Fixed

- `stop` sent to an `ossia.device` exposed over OSCQuery quit Max (`stop 0` after `expose oscquery`, three times out of three): the server was destroyed while the closing of its UDP socket, posted to its network context, still pointed to it, and while the WebSocket of a connected client (the zeroconf listener's own mirror of the device, in the same Max) was closing: the next poll threw out of the scheduler, `close: Bad file descriptor` for the first, `mutex lock failed` for the second. The defect existed in `2.1.0+prism.5`, `2.1.0+prism.4` and ossia 2.1.0.
- `ossia.client` finds by name a device of the same Max (`connect <name>` to an `ossia.device` exposed in that Max): the mirrors of the announced devices are built on a thread of their own. Before, they were built on the Max clock that also polls the device's server, which could never answer: the device was never found (`devices 0`), and each attempt held that clock for 1.5 s.
- A device announced before its server answers, or whose build failed, is tried again every second while it is announced; before, it was never tried again until it was announced anew.
- `ossia.v8connector`: when its `ossia.client` goes from one device to another while the first stays alive (connected by name to the zeroconf listener's shared mirror, then by URL, as the fallback of a demo does), the bindings on the first device are released. Before, each bound address followed both (`bind <address> 2`), and every value set left twice, once through the listener's mirror.

## [2.1.0+prism.5] - 2026-10-30

Published for macOS universal (Apple Silicon and Intel). Windows x64 to come: same version, added to the Release later.

### Added

- `ossia.device` and `ossia.client`: attribute `@bundle` (default -1: on when the device speaks OSCQuery, off for plain OSC and Minuit). What `ossia.parameter`, `ossia.remote` and `ossia.view` push during a tick of the scheduler leaves at its end, in OSC bundles of at most 1400 bytes over UDP; nothing is merged, two values of one address both leave, in order.
- `ossia.v8connector`: attribute `@bundle` (default 1). The values an instance sets during a tick leave together at the end of the tick, in OSC bundles of at most 1400 bytes over UDP; a parameter set several times leaves once with its last value, and with `@repetitions 0` a value equal to the current one does not leave. `@bundle 0` sends one message per value, as before.
- `examples/ossia.v8connector.load.maxpat`: 3000 parameters set at each frame and followed by a client in the same Max, drawn as a cloud of points, with a toggle for `@bundle`.
- Extras menu: `ossia-prism examples` opens each example of `ossia.v8connector` (demo, grid, load) in one click.
- A load bench (`v8connector_load`), whose results are in the README.

### Changed

- Frames on the network, by default with OSCQuery: the values of `ossia.parameter`, `ossia.remote` and `ossia.view` leave at the end of the scheduler's tick in OSC bundles, no longer one message each as soon as they are pushed. A peer that decodes OSC bundles sees the same values in the same order; `@bundle 0` on the `ossia.device` or `ossia.client` restores the previous frames.
- `ossia.client` connected by URL: `connect 1 ...` comes out a little after the `connect` message, when the connection made on its own thread is done (tens of milliseconds on a local network), no longer before `connect` returns.
- With `@bundle 1`, the default, the values of `ossia.v8connector` reach the network at the end of the tick, in bundles, instead of one message as soon as each is set. A peer that decodes OSC bundles sees the same values; `@bundle 0` restores the previous frames.

### Fixed

- Clicking `connect` on an `ossia.client` connected by URL could crash Max: its poll, on the scheduler thread, applied the tree changes of the mirror that `connect`, on the main thread, was destroying. The poll and `connect`, `disconnect` and the end of a connection no longer run at once. The race was there in `2.1.0+prism.4` and in ossia 2.1.0.
- Deleting the global `[ossia]` object stops the servers it exposed and frees their ports: exposing again on the same ports works. Before, they stayed on the global device, unpolled.
- `ossia.v8connector`: a parameter created resolves again only the bindings it can satisfy. With 3000 binds waiting and 3000 parameters arriving one by one, every creation resolved every binding: 15 s in one poll of the client, Max frozen, the client's HTTP requests timing out.
- The load example connects its client once the emitter has declared its leaves (a `declared` message), instead of 500 ms after load; `[print load_view]`, which flooded the console, is gone.
- `expose` sent to the global `[ossia]` object crashed Max (null network context), for instance on loading `examples/model_view_example.maxpat` or clicking `expose oscquery` in `examples/pattern-matching_examples.maxpat`. The defect existed in `2.1.0+prism.4` and in ossia 2.1.0. `[ossia]` now creates and polls its network context, as `ossia.device` does.
- `ossia.client` connected by URL builds its device and reads the tree on a thread of its own. On the main thread, each attempt froze Max for up to 4.5 s, and a client could never connect to an `ossia.device` of the same Max, whose server that thread polls.
- The OSCQuery client sends bundles: `push_bundle` and `push_raw_bundle` of its mirror were TODOs that sent nothing.
- A device exposed through a multiplex (`ossia.device`) forwards a bundle to its protocols, instead of pushing its values one by one.
- The OSCQuery client and server send bundles of values in which a parameter may come several times (`push_bundle` of `bundle_element`), instead of setting and pushing each value again.
- `ossia.v8connector` finds an address through an index: setting 3000 bound addresses took 9.1 ms per tick with bundles, 17.6 ms without, now 1.8 ms and 8.6 ms.

## [2.1.0+prism.4] - 2026-10-30

Published for macOS universal (Apple Silicon and Intel). Windows x64 to come: same version, added to the Release later.

### Added

- `ossia.client`: attribute `@reconnect` (default 1), see Fixed.
- `[ossia.v8connector]` without an argument: the parameters sit directly under the node of the enclosing `ossia.model`, or the root of the enclosing `ossia.device` or `ossia.client`, or the root of the global device, next to the `ossia.parameter` objects. An address already taken, by another instance or by an `ossia.parameter`, is refused as `refused <address> already exists`, never renamed. The instance removes only its own parameters and the nodes they created. With an argument, nothing changes.

### Fixed

- `ossia.client` connected by URL (`connect oscquery ws://host:port`) received nothing more once the server's WebSocket went down (the server stopped, for instance a TouchDesigner component turned off), reported nothing and never reconnected, while its own sends still left over UDP. It now reports the loss with `connect 0 <parameters>` on its outlet, tries again every second from the main thread until the server answers on its port, then connects as the first time: the tree is read again, every followed parameter (`bind` of `ossia.v8connector`, `ossia.remote`) subscribes again with `LISTEN`, and the outlet sends `connect 1 <parameters>`. A `disconnect`, a new `connect` or the deletion of the object stop the attempts. New attribute `@reconnect` (default 1) to turn this off.
- Max could crash in `ossia.v8connector` when a device it follows with `bind` went away and came back, for instance a server found by name whose announcement disappears and reappears. The object kept a pointer to the destroyed device, because `ossia.client` clears its device before it announces its removal; it now notices the destruction of every device it knows by itself.
- `ossia.client` connected by name (`connect <name>`) applies the tree changes the server sends after the connection (`PATH_ADDED`, `PATH_REMOVED`, `ATTRIBUTES_CHANGED`), as a client connected by URL does: a parameter added on the server appears, and a `bind` to it resolves.

## [2.1.0+prism.3] - 2026-10-30

Published for macOS universal (Apple Silicon and Intel). Windows x64 to come: same version, added to the Release later.

### Breaking

- `add` refuses a `@type` that its `@unit` would change, with the reason (`color.rgb` is `vec3f`, `color.rgba` is `vec4f`, `gain.db` is `float`). Such a declaration was accepted before, and the parameter silently took the type of the unit.
- Every refusal of `add`, `bind`, `set`, `remove` or `unbind` also comes out of the left outlet as `refused <address> <reason>`. `refused` is now a reserved address, like `ready`; a script that forwards every message of the left outlet without the helper receives these messages too.

### Added

- `@clip none`, the OSCQuery name of the free mode, is accepted by `ossia.v8connector` (`ossia.parameter` still expects `free`).
- The JavaScript helper reports `refused` messages in the Max console and calls `onRefused(address, reason)` when it is set.
- Recipes in the README, the help and `docs/prism/LISEZMOI.txt`: adding and removing parameters from a script, which instance owns a parameter, the role of the name argument.
- The list of differences from ossia 2.1.0, fixed and known defects, in the README.
- A test of the JavaScript helper outside Max, `tests/Network/V8ConnectorHelperTest.js`, run with Node.
- The ossia-prism section of the README and this changelog.

### Fixed

- The OSCQuery server writes a single `EXTENDED_TYPE` key per parameter. For a parameter with a unit, libossia 2.1.0 wrote the unit's `EXTENDED_TYPE` (the components of a color) then the node's own extended type (`vecf`) under the same key, so a client keeping the last duplicate key lost the color. This applies to every object that publishes a parameter, not only `ossia.v8connector`.

## [2.1.0+prism.2] - 2026-10-23

### Changed

- The Max package is named `ossia-prism`: install folder, name in `package-info.json`, and the line `ossia-prism 2.1.0+prism.2, PRISM CNRS` posted in the Max console when the object loads. The objects keep their `ossia.*` names and existing patchers open unchanged; remove the `ossia` folder installed by `2.1.0+prism.1` or by the official package before installing this one.
- Help patcher: new Limits tab; layout of the help and demo patchers.
- The help, the demo and the reference page name the author, Julien Bayle, PRISM (CNRS); the reference page shows a minimal script using the JavaScript helper.

## [2.1.0+prism.1] - 2026-10-23

### Added

- `ossia.v8connector`, a node of the ossia tree whose parameters are declared by messages from a `v8` or `v8ui` script: `add` (attribute names of `ossia.parameter`; a numeric type requires `@min` and `@max`, or `@range`), `remove`, `clear`, `set`. It registers like `ossia.model`, and creates its node on the first `add`.
- `bind` and `unbind`: follow a parameter that exists elsewhere, addressed as `ossia.remote` does, without creating anything.
- Left outlet: values changed by another source, bounded to the range then filtered (mute, enable, repetitions) like the outlet of every ossia object, a value corrected by the parameter sent back to its sender, and `ready` once the object has registered. Initialization follows `ossia.parameter`: the default is stored, then output.
- The JavaScript helper `javascript/ossia.v8connector.js` (`declare`, `add`, `remove`, `set`, `bind`, `on`, `dispatch`), which reaches the object by its scripting name and replays its declarations on `ready`, so the object can be deleted and recreated.
- Help and demo patchers, reference page, and the headless test of the object's core, `tests/Network/V8ConnectorTest.cpp`.
- Package version `2.1.0+prism.1`, installed in a folder named `ossia`.

[2.1.0+prism.2]: https://gitlab.prism.cnrs.fr/labo/outils/libossia/-/tags/v2.1.0%2Bprism.2
[2.1.0+prism.1]: https://gitlab.prism.cnrs.fr/labo/outils/libossia/-/tags/v2.1.0%2Bprism.1
