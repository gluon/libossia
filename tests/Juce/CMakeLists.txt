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
target_sources(ossia_JuceTest PRIVATE JuceTest.cpp JuceHostingTest.cpp)
# The tests run the message loop themselves; they host the example's VST3
target_compile_definitions(ossia_JuceTest PRIVATE
  JUCE_MODAL_LOOPS_PERMITTED=1
  JUCE_PLUGINHOST_VST3=1
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0)
target_link_libraries(ossia_JuceTest PRIVATE
  ossia_juce ossia Catch2::Catch2WithMain
  juce::juce_audio_processors_headless juce::juce_events
  juce::juce_recommended_config_flags)

# Where the example's VST3 is built, for the hosting case
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/juce_test_paths.hpp"
  CONTENT "#pragma once
namespace ossia_juce_test
{
constexpr const char* gain_vst3 = R\"(${OSSIA_JUCE_GAIN_VST3})\";
}
")
target_include_directories(ossia_JuceTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_dependencies(ossia_JuceTest OssiaJuceGain_VST3)

add_test(NAME ossia_target_JuceTest COMMAND ossia_JuceTest)
