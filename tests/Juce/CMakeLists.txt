# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#
# The ossia-juce module without a DAW: one program, its cases tagged. JUCE and
# the module come from src/ossia-juce (OSSIA_JUCE=ON).

# On MSVC, libossia compiles with -DNOGDI -DLF_FACESIZE=32 in CMAKE_CXX_FLAGS
# (cmake/OssiaConfiguration.cmake). JUCE needs the GDI declarations (wingdi.h):
# the targets of this folder are built without them. A product that adds
# libossia as a subdirectory does not inherit them.
string(REPLACE "-DNOGDI" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
string(REPLACE "-DLF_FACESIZE=32" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")

juce_add_console_app(ossia_JuceTest VERSION 0.1.0 PRODUCT_NAME "ossia_JuceTest")
target_sources(ossia_JuceTest PRIVATE
  JuceTest.cpp JuceQueueTest.cpp JuceNodesTest.cpp JuceGraphTest.cpp JuceHookTest.cpp
  JuceMountTest.cpp)
# The cases that host the examples' VST3s ([hosting], [synth]): with the
# examples only (OSSIA_JUCE_EXAMPLES)
if(OSSIA_JUCE_EXAMPLES)
  target_sources(ossia_JuceTest PRIVATE JuceHostingTest.cpp JuceSynthTest.cpp)
endif()
# The tests run the message loop themselves; they host the example's VST3
target_compile_definitions(ossia_JuceTest PRIVATE
  JUCE_MODAL_LOOPS_PERMITTED=1
  JUCE_PLUGINHOST_VST3=1
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0)
target_link_libraries(ossia_JuceTest PRIVATE
  ossia_juce ossia Catch2::Catch2WithMain
  juce::juce_audio_processors_headless juce::juce_data_structures juce::juce_events
  juce::juce_recommended_config_flags)

# Where the examples' VST3s are built, for the hosting cases
if(OSSIA_JUCE_EXAMPLES)
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/juce_test_paths.hpp"
    CONTENT "#pragma once
namespace ossia_juce_test
{
constexpr const char* gain_vst3 = R\"(${OSSIA_JUCE_GAIN_VST3})\";
constexpr const char* synth_vst3 = R\"(${OSSIA_JUCE_SYNTH_VST3})\";
constexpr const char* synth_oscquery_vst3 = R\"(${OSSIA_JUCE_SYNTH_OSCQUERY_VST3})\";
}
")
  target_include_directories(ossia_JuceTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
  add_dependencies(ossia_JuceTest OssiaJuceGain_VST3 SimpleSynth_VST3 SimpleSynthOSCQuery_VST3)
endif()

add_test(NAME ossia_target_JuceTest COMMAND ossia_JuceTest)

# Windows: a standalone program on the module that never calls WSAStartup,
# which JUCE calls for its own sockets, those of the tests above. Built with them.
if(MSVC)
  juce_add_console_app(ossia_JuceWinsockTest VERSION 0.1.0 PRODUCT_NAME "ossia_JuceWinsockTest")
  target_sources(ossia_JuceWinsockTest PRIVATE JuceWinsockTest.cpp)
  target_compile_definitions(ossia_JuceWinsockTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(ossia_JuceWinsockTest PRIVATE
    ossia_juce ossia
    juce::juce_audio_processors_headless juce::juce_data_structures juce::juce_events
    juce::juce_recommended_config_flags)
  add_dependencies(ossia_JuceTest ossia_JuceWinsockTest)
  add_test(NAME ossia_target_JuceWinsockTest COMMAND ossia_JuceWinsockTest)
endif()

# The server frames of spec/frames, replayed against the module: the runner of
# tests/Network built again with its ossia-juce adapter (JuceSpecAdapter.hpp).
# POSIX, as the runner is. It reads spec/frames and
# tests/Network/SpecFramesKnown.json from the root of the repository.
if(NOT WIN32)
  juce_add_console_app(ossia_JuceSpecFramesTest VERSION 0.1.0 PRODUCT_NAME "ossia_JuceSpecFramesTest")
  target_sources(ossia_JuceSpecFramesTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../Network/SpecFramesTest.cpp")
  target_compile_definitions(ossia_JuceSpecFramesTest PRIVATE
    OSSIA_SPEC_FRAMES_JUCE=1
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0)
  if(APPLE)
    target_compile_definitions(ossia_JuceSpecFramesTest PRIVATE CATCH_CONFIG_NO_CPP17_UNCAUGHT_EXCEPTIONS)
  endif()
  target_include_directories(ossia_JuceSpecFramesTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../catch")
  target_link_libraries(ossia_JuceSpecFramesTest PRIVATE
    ossia_juce ossia Catch2::Catch2WithMain
    juce::juce_audio_processors_headless juce::juce_data_structures juce::juce_events
    juce::juce_recommended_config_flags)
  add_test(NAME ossia_target_JuceSpecFramesTest COMMAND ossia_JuceSpecFramesTest)
  set_tests_properties(ossia_target_JuceSpecFramesTest PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../..")
endif()
