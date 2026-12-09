# ossia-juce

A JUCE module that publishes the parameters of an `AudioProcessor` over [OSCQuery](https://github.com/Vidvox/OSCQueryProposal), with libossia. A client (OSCQuery Inspector, Max, TouchDesigner, PRISM Automation) reads the tree, listens to values and writes them. A value a client writes reaches the plugin as if someone turned the knob: the host sees it, and can record it as automation.

Version 0.1.0, server side only.

## Quick start

One line, a member of the processor, declared after what owns the parameters (an `AudioProcessorValueTreeState`):

```cpp
ossia::juce::parameter_server oscquery{*this};
```

Each parameter is then a node of an OSCQuery server, which starts when the plugin is used and is announced over mDNS. To add the module to a CMake project: [docs/integration.md](docs/integration.md).

## Documentation

| | |
|---|---|
| [docs/integration.md](docs/integration.md) | add the module to a CMake project of your own, from the fork at a tag; build the examples of the module |
| [docs/plugin.md](docs/plugin.md) | a plugin: its parameters, nodes of its own and triggers, the publish setting, the instance ID, its state, name and ports |
| [docs/host.md](docs/host.md) | a host of the same program as its plugins: `graph_server`, mount and unmount, the hook of a hub and `set()` |
| [docs/threads.md](docs/threads.md) | what runs on which thread, and what the audio thread runs |
| [docs/check.md](docs/check.md) | check it works: from a terminal, OSCQuery Inspector, PRISM Automation, Max |
| [docs/api.md](docs/api.md) | the API, whole |
| [CHANGELOG.md](CHANGELOG.md) | what each version changes, and what has been tried |

## Platforms

| Platform | Formats | Compiler | Tried |
|---|---|---|---|
| macOS 15, arm64 | VST3, AU, standalone | Apple clang 17 (Xcode 26.3) | built; the tests without a host pass, under ThreadSanitizer too |
| Windows 11, x64 | VST3, standalone | MSVC 14.44 (Visual Studio 2022 Build Tools 17.14) | built; the tests without a host pass |
| Linux, x86_64 | the module and its tests, without the examples (`-DOSSIA_JUCE_EXAMPLES=OFF`): the build image has no ALSA headers | GCC 14 (Ubuntu 24.04) | not yet |

No DAW has run the module yet. The CHANGELOG says which commit each line was tried on.

## Known limits of 0.1.0

- A choice (`AudioParameterChoice`, published as a string with `VALS`) cannot be bound in PRISM Automation, which binds numbers and booleans only. A client that writes strings (OSCQuery Inspector, Max) controls it.
- On Windows, the mDNS announcement needs the Bonjour service; without it, give the server fixed ports.
- The parameters and the declared nodes are read when the processor is published (its server starts, or a host mounts it): one added later is published at the next start. Parameter groups are not levels of the tree.
- A host mounts only the processors of its own program. `graph_server` does not follow a graph by itself: the host calls `add` and `remove`.
- The instance ID of a duplicated track is told apart within one plugin binary only: the VST3 and the AU of one plugin do not see each other.
- Server side only: no client, no bindings between servers.
- With a hook, what a client sees of a plugin is what the host sends by `set()`: a change made in the plugin's own window reaches no client unless the host sends it.
- With a hook, the messages of an OSC bundle a client sends reach the hook one by one, as separate writes: the hook cannot accept or refuse them together. Planned for 0.1.1.
- With a hook, the reason of a refusal goes to the JUCE log only: its writer sees its node take back its value, not why. Planned for 0.1.1.
- Projucer is not supported: CMake only.

## Planned for 0.1.1

Asked by prism-host, the first host with a hub. Nothing changes for it in 0.1.0.

- A bundle received over OSC reaches the hook as one batch, all or nothing: accepted, all its values are taken; refused, none is, and each of its nodes takes back its value.
- The reason of a refusal goes to its writer only, as the message `/host/refused <error> <address>`, as the OSC of prism-host does. `examples/graph_host --hub` publishes a counter at that address today: it will move.

## This folder

| | |
|---|---|
| `ossia_juce/` | the module |
| `docs/` | the documentation |
| `examples/gain/` | a gain, VST3, AU and standalone, with its server, a trigger `/strike [x, y, v]` that plays a click, and a window that shows the publish setting and who publishes |
| `examples/simple_synth/` | a small polyphonic synth built twice from the same sources, JUCE only and with the module: the difference fits in twelve lines, shown in its README; `/note [pitch, velocity]` plays it |
| `examples/graph_host/` | a host of the same program as its plugins: two gains in an `AudioProcessorGraph`, under `/bol` and `/verre` of one `graph_server`; `--hub` with a hub |
| `CMakeLists.txt` | the tests and the examples, with `-DOSSIA_JUCE=ON`; JUCE 9.0.6 is fetched, pinned by its commit, or taken from `-DFETCHCONTENT_SOURCE_DIR_JUCE=<folder>` |
| `../../tests/Juce/` | the tests without a host, the hosting of the examples' VST3 included (`ossia_JuceTest`), and the server frames of `spec/frames` replayed against the module (`ossia_JuceSpecFramesTest`, macOS and Linux) |

## License

The module is under the license of libossia: LGPLv3, or CeCILL-C (`LICENSE` and `LICENSE.cecill` at the root of the repository). It is linked statically into a plugin: with a closed-source plugin, the LGPL asks that a user can relink it with another version of the library. The plugin itself stays under the license its author chooses for it with JUCE, which has its own terms.
