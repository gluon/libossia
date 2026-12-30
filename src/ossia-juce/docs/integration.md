# Add ossia-juce to a project of your own

The module lives in the fork of libossia of PRISM, `labo/outils/libossia` on the GitLab of PRISM. A project holds that repository as a git submodule, at a tag of the module, `ossia-juce/vX.Y.Z`: the tag pins the module, libossia and the way libossia is built. JUCE comes from the project itself.

What it takes:

- Read access to `labo/outils/libossia` on the GitLab of PRISM: the repository is not public. Git asks for your account, or the personal access token of the onboarding guide of that GitLab.
- CMake 3.22 or later, Ninja, git, and a C++20 compiler: Apple clang on macOS, MSVC 2022 on Windows, GCC on Linux. The compilers the tests use are in the README, Platforms.
- On Windows, the commands below are for a shell: open an "x64 Native Tools Command Prompt for VS 2022", start the bash of Git for Windows in it with `"%ProgramFiles%\Git\bin\bash.exe"` (not the `bash` of WSL), and run them there. The compiler is then found, and the commands are the same as on macOS and Linux.
- JUCE 9.0.6. The module is written against it.
- On Linux, the packages JUCE asks for its windows and its audio (see the JUCE documentation, `docs/Linux Dependencies.md`), and `libavahi-client-dev` for the mDNS announcement.
- Network access for the first configure: JUCE, the submodules of libossia and a Boost archive pinned by its hash are downloaded.

## A plugin from an empty folder

The commands below make a gain plugin, VST3 and standalone (and AU on macOS), whose parameter is published over OSCQuery. They are the ones the tests of the module replay from an empty folder (CHANGELOG).

```sh
TAG=ossia-juce/v0.2.4
mkdir my-gain && cd my-gain
git init
git submodule add https://gitlab.prism.cnrs.fr/labo/outils/libossia.git third_party/libossia
git -C third_party/libossia checkout "$TAG"
third_party/libossia/tools/prism/submodules.sh
```

`submodules.sh` fetches the 27 submodules of libossia that an OSCQuery server needs, each at the commit the tag records, and no other. `git -C third_party/libossia submodule update --init --recursive` fetches all of them instead: more downloads, the same build.

Then two files. `CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.22)
project(MyGain VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG 9.0.6
  GIT_SHALLOW ON)
FetchContent_MakeAvailable(JUCE)

# libossia, static, OSCQuery only, with Boost pinned by its hash
include(third_party/libossia/tools/prism/Libossia.cmake)
# the module
juce_add_module(third_party/libossia/src/ossia-juce/ossia_juce)

set(formats VST3 Standalone)
if(APPLE)
  list(APPEND formats AU)
endif()

juce_add_plugin(MyGain
  PRODUCT_NAME "My Gain"
  COMPANY_NAME "Me"
  PLUGIN_MANUFACTURER_CODE Meme
  PLUGIN_CODE MyGn
  AU_EXPORT_PREFIX MyGainAU
  FORMATS ${formats}
  COPY_PLUGIN_AFTER_BUILD FALSE)
juce_generate_juce_header(MyGain)
target_sources(MyGain PRIVATE MyGain.cpp)
target_compile_definitions(MyGain PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(MyGain
  PRIVATE ossia_juce ossia juce::juce_audio_utils
  PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

if(APPLE)
  # Each plugin binary exports its entry points and nothing else: two plugins
  # that each carry libossia and Boost could otherwise share weak symbols in a
  # host's process.
  target_link_options(MyGain_VST3 PRIVATE
    "LINKER:-exported_symbol,_GetPluginFactory" "LINKER:-exported_symbol,_bundleEntry"
    "LINKER:-exported_symbol,_bundleExit")
  target_link_options(MyGain_AU PRIVATE
    "LINKER:-exported_symbol,_MyGainAUFactory" "LINKER:-exported_symbol,_JuceAUFactory")
  # Signed last, once every file is in the bundle: Live does not load a VST3
  # whose signature does not cover its moduleinfo.json.
  foreach(format VST3 AU)
    add_custom_command(TARGET MyGain_${format} POST_BUILD
      COMMAND xcrun codesign --force --sign - --timestamp=none "$<TARGET_BUNDLE_DIR:MyGain_${format}>"
      VERBATIM)
  endforeach()
endif()
```

`MyGain.cpp`:

```cpp
#include <JuceHeader.h>

class MyGain final : public juce::AudioProcessor
{
public:
  MyGain()
      : AudioProcessor{BusesProperties()
                           .withInput("Input", juce::AudioChannelSet::stereo())
                           .withOutput("Output", juce::AudioChannelSet::stereo())}
  {
  }

  const juce::String getName() const override { return "My Gain"; }
  void prepareToPlay(double, int) override { }
  void releaseResources() override { }
  void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
  {
    buffer.applyGain(juce::Decibels::decibelsToGain(m_gain.load()));
  }
  double getTailLengthSeconds() const override { return 0.; }
  bool acceptsMidi() const override { return false; }
  bool producesMidi() const override { return false; }
  juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor{*this}; }
  bool hasEditor() const override { return true; }
  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override { }
  const juce::String getProgramName(int) override { return {}; }
  void changeProgramName(int, const juce::String&) override { }

  void getStateInformation(juce::MemoryBlock& data) override
  {
    auto state = m_parameters.copyState();
    oscquery.save_state(state);
    copyXmlToBinary(*state.createXml(), data);
  }
  void setStateInformation(const void* data, int size) override
  {
    if(auto xml = getXmlFromBinary(data, size))
    {
      auto state = juce::ValueTree::fromXml(*xml);
      oscquery.restore_state(state);
      m_parameters.replaceState(state);
    }
  }

private:
  juce::AudioProcessorValueTreeState m_parameters{
      *this, nullptr, "state",
      {std::make_unique<juce::AudioParameterFloat>(
          juce::ParameterID{"gain", 1}, "Gain", juce::NormalisableRange<float>{-60.f, 12.f}, 0.f,
          juce::AudioParameterFloatAttributes{}.withLabel("dB"))}};
  std::atomic<float>& m_gain = *m_parameters.getRawParameterValue("gain");

  // The line of ossia-juce, after what owns the parameters it publishes
  ossia::juce::parameter_server oscquery{*this};
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
  return new MyGain;
}
```

Configure and build:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The plugins are in `build/MyGain_artefacts/Release/`: `VST3/My Gain.vst3`, `Standalone/My Gain` (`My Gain.app` on macOS, `My Gain.exe` on Windows), and `AU/My Gain.component` on macOS. Start the standalone and check it is there: [check.md](check.md).

## What the lines do

- `include(third_party/libossia/tools/prism/Libossia.cmake)` builds libossia as a static library with hidden symbols, OSCQuery only, as every product of PRISM does (`tools/prism/README.md`). It sets `PRISM_LIBOSSIA_VERSION` and `PRISM_LIBOSSIA_COMMIT`, to write in the binary if you wish. `-DPRISM_LIBOSSIA_DIR=<folder>` builds on another libossia tree, as the LGPL allows of a static link.
- `juce_add_module(.../ossia_juce)` makes the module a JUCE module of the project; its code compiles with the plugin, in C++20. It needs `juce_audio_processors_headless`, `juce_data_structures` and `juce_events`.
- `target_link_libraries(... ossia_juce ossia ...)`: the module, and libossia.
- In the processor, `ossia::juce::parameter_server oscquery{*this};`, declared after the `AudioProcessorValueTreeState`, publishes its parameters: [plugin.md](plugin.md).

## Windows

- Nothing to do for Winsock: libossia calls `WSAStartup` when the first server of the binary starts, never when the plugin is loaded, and never calls `WSACleanup`. A standalone or a host that calls them itself has nothing to change.
- A TCP port has one server: a fixed port that another program or server holds makes `start()` throw ([plugin.md](plugin.md), Name and ports).
- libossia exports `NOMINMAX`, `WIN32_LEAN_AND_MEAN` and `_CRT_SECURE_NO_WARNINGS` to whatever links it, the module included.
- libossia compiles its own files with `-DNOGDI`, which takes `wingdi.h` away from JUCE. A project that includes `Libossia.cmake` or adds libossia as a subdirectory does not inherit it. Inside the libossia tree, `src/ossia-juce` and `tests/Juce` remove that flag for their targets.
- The mDNS announcement needs the Bonjour service. Without it, give the server fixed ports ([plugin.md](plugin.md), Name and ports).

## Projucer

Not supported in 0.2.4. A Projucer project would need libossia built beforehand, in the `libs` folder of the module.

## The examples of the module, from a clone of the fork

The examples and the tests build inside the libossia tree, with `-DOSSIA_JUCE=ON`. JUCE 9.0.6 is then fetched, pinned by the hash of its commit; `-DFETCHCONTENT_SOURCE_DIR_JUCE=<folder>` takes a checkout of that commit instead. libossia would take a Boost from 1.87 to 1.90 installed on the machine (Homebrew's, for instance): the last two options leave it aside, and libossia downloads Boost 1.90.0 into `3rdparty/`.

```sh
git clone https://gitlab.prism.cnrs.fr/labo/outils/libossia.git
cd libossia
git checkout ossia-juce/v0.2.4
git submodule update --init --recursive
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DOSSIA_JUCE=ON -DOSSIA_TESTING=ON -DOSSIA_STATIC=ON -DOSSIA_OVERRIDE_PROTOCOLS=OSCQUERY -DOSSIA_DNSSD=ON -DOSSIA_DATAFLOW=OFF -DOSSIA_EDITOR=OFF -DOSSIA_QT=OFF -DOSSIA_C=OFF -DOSSIA_SUBMODULE_AUTOUPDATE=OFF -DBoost_NO_SYSTEM_PATHS=ON -DBoost_NO_BOOST_CMAKE=ON
cmake --build build --target OssiaJuceGain_VST3 OssiaJuceGain_Standalone OssiaJuceGraphHost ossia_JuceTest
ctest --test-dir build --output-on-failure -R "^ossia_target_JuceTest$"
```

On macOS, add the target `OssiaJuceGain_AU`. The binaries:

| | |
|---|---|
| `build/src/ossia-juce/examples/gain/OssiaJuceGain_artefacts/Release/` | `VST3/ossia-juce Gain.vst3`, `Standalone/`, `AU/ossia-juce Gain.component` |
| `build/src/ossia-juce/examples/graph_host/OssiaJuceGraphHost_artefacts/Release/` | `OssiaJuceGraphHost`, a program without a window |
| `build/tests/Juce/ossia_JuceTest_artefacts/Release/` | `ossia_JuceTest`, the tests without a host |

`examples/simple_synth` builds the same way, targets `SimpleSynth_VST3`, `SimpleSynthOSCQuery_VST3` and their standalones: its [README](../examples/simple_synth/README.md) gives the lines, and how to play it.

On Linux, the examples need the ALSA headers (`libasound2-dev`), as every JUCE program with audio devices does, and the XInput2 header (`libxi-dev`), which the windows of JUCE ask for. Without them, add `-DOSSIA_JUCE_EXAMPLES=OFF` to the configure line and build the target `ossia_JuceTest` alone: the module and its tests, without the examples and without the cases that host their VST3s.
