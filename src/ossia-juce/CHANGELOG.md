# Changelog

All notable changes to **ossia-juce**, the JUCE module of this repository (`src/ossia-juce/ossia_juce`), are documented in this file. Its tags are `ossia-juce/vX.Y.Z`; the rest of libossia has its own changelog at the root.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/).

## [0.3.0] - 2027-01-01

For a host with a hub (prism-host): clients listen to triggers, the host sends some itself, and a hook gets what the client wrote, who it is and when. The module comes with libossia 2.1.0+prism.30. A plugin or a host built on 0.2 needs no change, only a new build; a hook of two arguments still works.

### Added

- Clients listen to a trigger (`LISTEN_CALLS`, rule R20 of `spec/`): each one a client writes goes to the others that listen, in order, never merged, and leaves no value. `add_trigger<N>(path, capacity, false)` for a trigger no client listens to. With a hook, it leaves once accepted, and to nobody when refused. `[hook-calls]`.
- `graph_server::emit(address, v)`: a trigger of the host, to every client that listens to it, for what reached the host by another way than its OSCQuery server.
- A hook may take a `write`: the address, the value the node would take (`v`), the value as the client wrote it, neither clipped nor converted (`written`), the client (`client`) and the time it arrived (`arrived`). A hub can now refuse a value out of range, or of another type, on a parameter of the processor too. `[hook-written]`.
- A list of strings: `std::vector<std::string>` in `value`, for `add_value`, `set` and the hooks (`/host/create ["paroi-1", "solid"]`). `[hook-strings]`.

### Behavior changes

- `value` has one alternative more, the last one: a `std::visit` over it must handle `std::vector<std::string>`. `write_hook` is a class, no longer a `std::function`: assigning one to a variable of that type no longer compiles.
- With a hook, a trigger waits 5 s at most for the message thread; past that it is refused without a call of the hook, and counted by `dropped_writes()`. A value waits as long as before.
- In the tree, a trigger has the attribute `LISTEN_CALLS`.

### Changed

- [docs/host.md](docs/host.md#the-value-a-hook-gets) no longer says to declare a node without `min` nor `max` to see what a client wrote.

### Built on

- libossia 2.1.0+prism.30.

### Known issues

As in 0.2.5. With a hook, a bundle still reaches it message by message, and the reason of a refusal goes to the JUCE log only.

### Tried

| What | On | Result |
|---|---|---|
| The tests of the module, without a DAW, the new ones included: `[hook-written]`, `[hook-calls]`, `[hook-calls-late]`, `[hook-strings]` | macOS arm64, Windows x64, Linux x86_64 | pass |
| The server frames of `spec/frames` (`spec/` 1.6.0), against the module | macOS arm64, Linux x86_64 | pass; those the module cannot play are listed in `spec/conformance.md` |
| The plugin of `docs/integration.md`, built from the source archive | macOS 15 arm64 | built: VST3, AU and standalone |

Not tried: prism-host with this version; a DAW, OSCQuery Inspector, PRISM Automation and Max. ThreadSanitizer was not run again.

## [0.2.5] - 2026-12-31

The documentation said that a hook gets the value as the client wrote it. It gets the value the node would take. The module comes with libossia 2.1.0+prism.29. A plugin or a host built on an earlier 0.2 needs no change.

### Behavior changes

From libossia, in the servers of the module:

- What a client writes in one bundle reaches the other clients in one bundle, where they got one message per value. With a hook, nothing changes: each value goes to them once the hook has accepted it, as a message of its own.
- The OSC module of JUCE (`juce_osc`, tried in 9.0.6) refuses whole a bundle that holds a boolean: a client that receives with it now loses the values another client wrote beside one. It lost them already in the bundles a host sends.

### Fixed

- Documentation: a value written over OSC is clipped to the `RANGE` of its node and converted to its type before a hook gets it. `docs/api.md`, `docs/host.md` and the header said "the value as written". [docs/host.md](docs/host.md#the-value-a-hook-gets) says what to do meanwhile: `add_value` without `min` nor `max`. The code does not change.

### Built on

- libossia 2.1.0+prism.29.

### Known issues

As in 0.2.4.

## [0.2.4] - 2026-12-30

A host that takes a processor out of its own tree while a client writes to it no longer crashes. The module comes with libossia 2.1.0+prism.28. A plugin or a host built on an earlier 0.2 needs no change, only a new build.

### Behavior changes

- Windows: a fixed port that another program or server holds is an error. Both listened before, and a client reached either.
- A port in use: `start()` throws one line that names it, `port 5678 (WebSocket and HTTP) is in use by another server or program`, a `std::runtime_error` where it was a `boost::system::system_error`. The text before carried that of the system, which on Windows does not say that the port is in use, and a source line of Boost.

### Fixed

- `unmount()`, or the destruction of a mounted processor, crashed a host whose server runs on another thread when a client wrote to the processor meanwhile, over UDP or WebSocket. libossia now keeps the nodes until the message is applied, and the module takes its callbacks off them first: once `unmount` returns, no message reaches the processor. The servers of the module, that of a plugin and `graph_server`, change their tree on their network thread and were not concerned. `[mount-churn]` and `[mount-wait]` of `tests/Juce/JuceMountTest.cpp`.

### Changed

- Windows: the module no longer calls `WSAStartup` nor `WSACleanup`. libossia starts Winsock when the first server of the binary starts, not when the plugin is loaded, and leaves it started. `tests/Juce/JuceWinsockTest.cpp`, a standalone program that never calls `WSAStartup`.

### Built on

- libossia 2.1.0+prism.28.

### Known issues

- `mount()` on the tree of a host whose server runs on another thread: a client that reads a node while its attributes are being set can crash the host, as before. Keep the two apart, or use `graph_server`, which does ([docs/host.md](docs/host.md#mount-and-unmount)).
- As in 0.2.3: no option lets in a page served from another site, or under a name of the Internet.
- As in 0.2.0: with a hook, a bundle received over OSC reaches it message by message, and the reason of a refusal goes to the JUCE log only.

### Tried

| What | On | Result |
|---|---|---|
| The module and its tests without a host, the hosting of the examples' VST3s included | macOS arm64, Windows 11 x64, Linux x86_64 | pass |
| `[mount-churn]`, clients that write, against 0.2.3 | macOS arm64 | crashes, as it must |
| `[mount-churn]`, a client that reads, against 0.2.3 | macOS arm64 | passes: this version corrects nothing seen there |
| `[mount-churn]` and `[mount-wait]` under AddressSanitizer | macOS arm64 | pass; 0.2.3 uses freed memory when a client writes |
| A standalone program that never calls `WSAStartup` | Windows 11 x64 | its server opens and answers |
| The server frames of `spec/frames` (`spec/` 1.4.0), against the module | macOS arm64, Linux x86_64 | pass; those the module cannot play are listed in `spec/conformance.md` |
| The plugin of `docs/integration.md`, built from the source archive | macOS 15 arm64 | built, VST3, AU and standalone |

Not tried: a DAW, OSCQuery Inspector, PRISM Automation and Max with this version; a DAW on Linux; ThreadSanitizer, not run again.

## [0.2.3] - 2026-12-27

The page of another site no longer reads nor writes a plugin. The module comes with libossia 2.1.0+prism.27, whose OSCQuery server refuses it. The code of the module is that of 0.2.0: a plugin built on 0.2.0, 0.2.1 or 0.2.2 needs no change, only a new build, and it is not protected until then.

### Behavior changes

- A web page of another site is answered 403, over HTTP and over the WebSocket, by the server of a plugin and by that of a host (`graph_server`). Programs that are not browsers, and pages served from this machine or its local network, are answered as before. A page opened from a file in a browser reads over HTTP and no longer writes: serve it from this machine.
- Over HTTP, a request whose `Host` is a name of the Internet is answered 403, except the name of this machine for a program: use the address, the short name or the name in `.local`. The rule, whole: [docs/plugin.md](docs/plugin.md#web-pages).

### Fixed

- Any page of any site, open in a browser of the machine or of its network, could write every parameter of a plugin: a browser lets it open a WebSocket to `127.0.0.1`, and nothing looked at its `Origin`. The fix is in libossia, in the server the module runs. `[origin]` of `tests/Juce/JuceTest.cpp`, with `Origin: http://attacker.example`: refused here, answered and written by 0.2.2.

### Changed

- The text of 0.2.2 on the 30 s of an answer is corrected, below: the server gives an answer up once the system has taken nothing more of it for the client for 30 s, not only when the client is silent. A client that reads a few tens of KiB per second or less can still be cut. The server does the same as in 0.2.2.

### Built on

- libossia 2.1.0+prism.27. The changes of 2.1.0+prism.26 are in the WebSocket client, which the module, a server, does not use.

### Known issues

- A page served from another site, or under a name of the Internet, that of this machine included, cannot be let in: `set_allowed_origins()` of libossia has no option in the module.
- As in 0.2.0: with a hook, a bundle received over OSC reaches it message by message, and the reason of a refusal goes to the JUCE log only.

### Tried

| What | On | Result |
|---|---|---|
| The module and its tests without a host, `[origin]` and the hosting of the examples' VST3s included | macOS arm64 (Xcode 27.3), Windows 11 x64, Linux x86_64 | pass |
| `[origin]` against 0.2.2 | macOS arm64 (Xcode 27.3) | fails, as it must |
| The server frames of `spec/frames` (`spec/` 1.3.0), against the module | macOS arm64 (Xcode 27.3), Linux x86_64 | pass; those the module cannot play are listed in `spec/conformance.md` |
| The plugin of `docs/integration.md`, built from the source archive | macOS 15 arm64 | built, VST3, AU and standalone |

Not tried: a real browser against a plugin, the origin is written by the test; a slow client against a plugin; a DAW, OSCQuery Inspector, PRISM Automation and Max with this version; a DAW on Linux; ThreadSanitizer, not run again.

## [0.2.2] - 2026-12-25

The module comes with libossia 2.1.0+prism.25, whose OSCQuery server no longer cuts a client because it takes more than 30 s to read a large tree. The code of the module is that of 0.2.0: a plugin built on 0.2.0 or 0.2.1 needs no change, only a new build.

### Fixed

- A client was cut 30 s after the server started to send it an answer, even while it was receiving, so a tree read more slowly than that never arrived. The 30 s now count from the last part the system took for the client; a client that stops reading is still cut, and so can be one that reads a few tens of KiB per second or less (corrected on 2026-12-26: this said that only the silence of the client counted). The fix is in libossia, in the server the module runs: `[slow-reader]` of `tests/Network/HttpSlowPeerTest.cpp`.

### Built on

- libossia 2.1.0+prism.25. Its other changes are in the OSCQuery client, the HTTP client of the QML protocols and a bench: the module, a server, uses none of them.

### Known issues

- As in 0.2.0: with a hook, a bundle received over OSC reaches it message by message, and the reason of a refusal goes to the JUCE log only.

### Tried

| What | On | Result |
|---|---|---|
| The module and its tests without a host, the hosting of the examples' VST3s included | macOS arm64 (Darwin 27.2.1, Xcode 27.3), Windows 11 x64, Linux x86_64 | pass |
| The slow client, against the server of libossia, without the module | the same three | pass |
| The server frames of `spec/frames` (`spec/` 1.3.0), against the module | macOS arm64 (Darwin 27.2.1, Xcode 27.3), Linux x86_64 | pass; those the module cannot play are listed in `spec/conformance.md` |
| The plugin of `docs/integration.md`, built from the source archive | macOS 15 arm64 | built, VST3, AU and standalone |

Not tried: a slow client against a plugin; a DAW, OSCQuery Inspector, PRISM Automation and Max with this version; a DAW on Linux; ThreadSanitizer, not run again.

## [0.2.1] - 2026-12-24

The documentation says that Linux is tried, and the module comes with libossia 2.1.0+prism.24. The code of the module is that of 0.2.0: a plugin built on 0.2.0 needs no change.

### Changed

- The README no longer gives Linux as not tried: the module, its examples and its tests build there with GCC 14 (Ubuntu 24.04), and the tests pass, those that host the VST3s of the examples included. They have passed there since 14 December, on the commit of 0.2.0, once the build machine had `libxi-dev` and `libasound2-dev`.

### Built on

- libossia 2.1.0+prism.24. What it changes is in the OSCQuery client and in the packages for Max and Unity: the module, a server, uses none of it.

### Known issues

- As in 0.2.0: with a hook, a bundle received over OSC reaches it message by message, and the reason of a refusal goes to the JUCE log only.

### Tried

| What | On | Result |
|---|---|---|
| The module and its tests without a host, the hosting of the examples' VST3s included | macOS arm64 (Darwin 27.2.1, Xcode 27.3), Windows 11 x64, Linux x86_64 | pass |
| The server frames of `spec/frames` (`spec/` 1.3.0), against the module | macOS arm64 (Darwin 27.2.1, Xcode 27.3), Linux x86_64 | pass; those the module cannot play are listed in `spec/conformance.md` |
| The plugin of `docs/integration.md`, built from the source archive | macOS 15 arm64 | built, VST3, AU and standalone |

Not tried: a DAW, OSCQuery Inspector, PRISM Automation and Max with this version; a DAW on Linux; ThreadSanitizer, not run again.

## [0.2.0] - 2026-12-13

The interval of the cap becomes an option, and a value a client writes no longer restarts it.

### Added

- `options::send_interval_ms`: the interval of the cap, 10 ms by default as before. 0 sends each change at the next read of the send thread. `set_options` applies it without restarting the server. `[r17]` of `tests/Juce/JuceTest.cpp`, given at construction and once the server runs.

### Changed

- A value a client writes no longer restarts the interval of the cap (rule R17 of `spec/rules.md`). The value of the host the cap held is still dropped, but the next one waits for the end of the interval opened by the last value that left, as if the write had not come. In 0.1.0 it left at once. `[r17]` of `tests/Juce/JuceTest.cpp`, and the frame `server/r17-write-keeps-the-interval` of `spec/`.

### Built on

- libossia 2.1.0+prism.23: the module comes from the same commit.

### Known issues

- The two changes prism-host asked for a hook (D-0143 of PRISM), planned for 0.1.1 in the notes of 0.1.0, are not in this version: a bundle received over OSC still reaches the hook message by message, and the reason of a refusal still goes to the JUCE log only.
- Linux is still not tried. On the build machine, the examples, which the tests host, do not compile: its image lacks two headers JUCE asks for, `X11/extensions/XInput2.h` (package `libxi-dev`) and `alsa/asoundlib.h` (package `libasound2-dev`). The files of the module compile there, and the core of libossia passes; the tests of the module, `[r17]` among them, have not run on Linux.

### Tried

| What | On | Result |
|---|---|---|
| The module and its tests without a host, the hosting of the example's VST3 included | macOS 15 arm64, Windows 11 x64 | pass |
| The same tests under ThreadSanitizer, `[r17]` and the cases of concurrency three times each | macOS 15 arm64 | no race; pass. Two mutants of the module that race are reported |
| `[r17]`: a client's write drops the value held and keeps the interval, interval given at construction and set once running | macOS 15 arm64, Windows 11 x64 | pass |
| The server frames of `spec/frames` for R1, R2, R12 and R17, against the module | macOS 15 arm64 | pass |
| The same R17 frames against the module put back to `reset()` | macOS 15 arm64 | `r17-write-keeps-the-interval` fails, as it must |
| Five mutants of the module on R17 (the write restarts the interval, the held value is kept, the interval of the options not applied or not kept) | macOS 15 arm64 | each one caught by `[r17]` |

Not tried: Linux; a DAW, OSCQuery Inspector, PRISM Automation and Max with this version.

## [0.1.0] - 2026-12-11

The first version: a JUCE module that publishes the parameters of a plugin over OSCQuery.

### Added

- `ossia::juce::parameter_server`: publishes the parameters of an `AudioProcessor` over OSCQuery, with one line in the processor. A server per instance, with ports chosen by the system by default (fixed ports as an option), announced over mDNS. It starts at the first `prepareToPlay` or when the editor opens, never while a host scans the plugin; `start()` for an application.
- The tree: a node per parameter, at its parameter ID. Float, int and bool parameters in their own unit with their range, a choice as a string with `VALS`, any other parameter normalised; meters read-only; the name in `DESCRIPTION`, and the unit for the labels `dB`, `Hz` and `ms`.
- Values: a thread per binary reads the parameters every 2 ms and sends what changed, at most one value per parameter every 10 ms, the last one always. The audio thread runs no code of the module. A value a client writes is applied on the message thread as a gesture, so a host can record it.
- Nodes the plugin declares, next to its parameters: `add_value` (a value of a type, an access, a callback on the message thread; `set()` from any thread but the audio thread) and `add_trigger<N>` (an impulse or 1 to 4 floats: each message written is one trigger, delivered to the audio thread by `drain()` through a bounded queue, with no allocation; a full queue refuses and counts).
- The nodes of the module: `/ossia-juce/instance` (an instance ID drawn at construction and kept in the state), `/ossia-juce/publisher` (`plugin`, `host`, `plugin+host` or `none`) and `/ossia-juce/dropped` (the triggers refused by a full queue).
- The publish mode, `options::publish_mode`: Auto (default), Yes or No. In Auto, a host of the same program that mounts the plugin publishes it, and the plugin's own server does not start. `save_state` and `restore_state` keep it in the state of the plugin, with the instance ID, the name and the ports; a duplicated track keeps an ID of its own.
- The host side: `mount` and `unmount` build the tree of a processor under a node of the host's libossia device; `graph_server` publishes the processors of a graph with one OSCQuery server, each under its name, and changes its tree on its network thread.
- The example `examples/gain`: VST3 and standalone, and AU on macOS; a trigger `/strike [x, y, v]` that plays a click; its window shows the publish mode, who publishes, the server, the instance ID and the strikes dropped. `examples/graph_host`: two instances of the gain in an `AudioProcessorGraph`, under `/bol` and `/verre` of one `graph_server`.
- `examples/simple_synth`: a polyphonic synth (sawtooth or sine, envelope, resonant low-pass filter, gain; an `AudioProcessorValueTreeState`) built as two plugins from the same sources, `SimpleSynth` (JUCE only) and `SimpleSynthOSCQuery` (with the module and a trigger `/note [pitch, velocity]`). The documentation starts with it: the README of the module opens on the twelve lines between the two plugins, then the README of the synth builds it and plays it from OSCQuery Inspector, a terminal (`/note`), PRISM Automation and a DAW.
- `graph_server` for a host with a hub (D-0137 of PRISM), optional: `add(processor, name, hook)` gives every value a client writes to the hook on the message thread, one call per message, never merged, in the order of arrival; accepted, it goes to the other clients; refused, its node takes back its value. `set(address, value)` writes the tree and sends to every client; `add_value` adds a node of the host; `options::write_queue` bounds the writes that wait, `dropped_writes()` counts those beyond it. Without a hook, nothing changes. `examples/graph_host --hub` shows it.
- Tests without a host in `tests/Juce`, the hosting of the example's VST3 and a graph of two instances included, on macOS and Windows; the server frames of `spec/frames` replayed against the module.
- On Windows, the module starts Winsock (`WSAStartup`) itself.
- `-DOSSIA_JUCE_EXAMPLES=OFF` (with `-DOSSIA_JUCE=ON`): the module and its tests without the examples and the cases that host their VST3s, for a Linux without the ALSA headers.
- The documentation, in `docs/`: adding the module to a CMake project of your own, from the fork at a tag (`integration.md`); a plugin (`plugin.md`); a host and its hub (`host.md`); the threads (`threads.md`); checking it works from a terminal, OSCQuery Inspector, PRISM Automation and Max (`check.md`); the whole API (`api.md`). The README says what the module is, the platforms tried, the limits and the license.

### Built on

- libossia 2.1.0+prism.22, merged into the branch of the module.

### Fixed in libossia for the module

- An OSCQuery server (asio) given port 0 says the ports the system chose: `get_osc_port()`, `get_ws_port()`, `HOST_INFO` and the mDNS announcement.
- `local.cpp` builds with MSVC (`std::span` of an incomplete `bundle_element`).

### Known issues

- REAPER (7.71, its default settings) records the values a client writes only while the window of the plugin is open. Its setting `Parameter automation notifications` (Preferences, Plug-ins, VST), at `Process all notifications`, records them with the window closed. See the README, Known issues.
- Linux is not tried: the build machine does not have the ALSA headers.

### Known limits

- A choice (`AudioParameterChoice`, a string with `VALS`) cannot be bound in PRISM Automation (0.1.0 to 0.3.0), which binds numbers and booleans only. A client that writes strings, such as OSCQuery Inspector, controls it.
- On Windows, the mDNS announcement needs the Bonjour service; without it, a client reaches the server at a fixed port.
- Projucer is not supported: CMake only.
- The parameters and the declared nodes are read when the processor is published (its server starts, or a host mounts it): one added later is not published until then. Parameter groups are not published as levels of the tree.
- A host mounts only a processor of its own program: a plugin it loads from a VST3 or AU file has its own copy of the module, and publishes itself. `graph_server` publishes no processor without the module, and does not follow a graph by itself: the host calls `add` and `remove`.
- The instance ID of a duplicated track is told apart within one plugin binary only: the VST3 and the AU of a plugin do not see each other.
- A parameter that is not one of JUCE's classes is read by its `getValue()`, from the send thread: it must be safe to call from another thread.
- With a hook, the messages of an OSC bundle reach the hook one by one, as separate writes. Planned for 0.1.1 (D-0143 of PRISM): a bundle received over OSC reaches the hook as one batch, all or nothing.
- With a hook, the reason of a refusal goes to the JUCE log only. Planned for 0.1.1 (D-0143 of PRISM): it goes to its writer only, as the message `/host/refused <error> <address>`.

### Tried

| What | On | Result |
|---|---|---|
| The module, its tests and the examples, built; the tests without a host | macOS 15 arm64 (Apple clang 17), Windows 11 x64 (MSVC 14.44) | pass |
| The same tests under ThreadSanitizer; the server frames of `spec/frames` | macOS | no race; pass |
| The commands of `integration.md` (a plugin from an empty folder, the examples from a clone), of `check.md` from a terminal, and the build of `examples/simple_synth` | macOS, from clones of this repository | as documented; `pluginval` at level 5 passes on the plugin built |
| `examples/gain` and `examples/simple_synth`, VST3: announced over mDNS, the values of REAPER seen by a client, the values of a client taken by REAPER, `/note` as the README plays it | REAPER 7.71, macOS | pass |
| PRISM Automation 0.3.0 bound to `/gain`, then to `/cutoff`, an envelope on its slot | REAPER 7.71, macOS | pass |
| The values a client writes, recorded as automation | REAPER 7.71, macOS, track in Latch | with the window of the plugin open, recorded; closed, recorded only with the setting of Known issues |

Not tried: Linux; OSCQuery Inspector and Max with these plugins; the commands of the documentation as written on Windows, where the same targets are built another way; an AU in a host; a DAW on Windows; any DAW other than REAPER.
