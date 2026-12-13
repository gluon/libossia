# PRISM Automation: the client frames against the plugin

The client frames of [spec/](../../../spec/) replayed against the engine of PRISM Automation, the network side of the plugin (`prism::automation::Hub`), by the runner of this repository, [tests/Network/SpecFramesTest.cpp](../../Network/SpecFramesTest.cpp). The adapter is [harness.cpp](harness.cpp). It is not built with this repository: it needs a checkout of the plugin, whose `third_party/libossia` gives the library.

```sh
cmake -S tests/spec-adapters/prism-automation -B build-pa -G Ninja -DCMAKE_BUILD_TYPE=Release -DPA_ROOT=<plugin>
cmake --build build-pa --target pa_spec_frames
(cd build-pa && OSSIA_SPEC_ROOT=$PWD/.. PA_SPEC_RESULTS=pa.tsv ./pa_spec_frames "[pa]")
```

`"[pa]"` replays each client frame against the engine, each in a process of its own: a frame that listens to a value or expects one is not applicable, since the plugin writes and does not follow. `"[spec]"`, with `OSSIA_SPEC_ONLY=client/` and the root of the repository as working directory, replays the same frames against the mirror of the library the plugin holds. Catch2 comes from the submodule `3rdparty/Catch2`, or from `-DPA_SPEC_CATCH2=<folder>`. macOS and Linux.
