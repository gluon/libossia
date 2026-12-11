# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#
# The tests and the example of the ossia-juce module, with OSSIA_JUCE=ON. A
# product does not come here: it adds the module folder ossia_juce with
# juce_add_module and links it with ossia (README.md).

cmake_minimum_required(VERSION 3.22)

# On MSVC, libossia compiles with -DNOGDI -DLF_FACESIZE=32 in CMAKE_CXX_FLAGS
# (cmake/OssiaConfiguration.cmake). JUCE needs the GDI declarations (wingdi.h):
# the targets of this folder are built without them. A product that adds
# libossia as a subdirectory does not inherit them.
string(REPLACE "-DNOGDI" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
string(REPLACE "-DLF_FACESIZE=32" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")

# JUCE 9.0.6, pinned by the hash of its commit. Without network, give a
# checkout of that commit with -DFETCHCONTENT_SOURCE_DIR_JUCE=<folder>.
include(FetchContent)
FetchContent_Declare(JUCE
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG 654bdbc7a9db0dae90849b44abe91f339e9f0768 # 9.0.6
  GIT_PROGRESS TRUE)
FetchContent_MakeAvailable(JUCE)

juce_add_module("${CMAKE_CURRENT_SOURCE_DIR}/ossia_juce")
target_link_libraries(ossia_juce INTERFACE ossia)

# OSSIA_JUCE_EXAMPLES=OFF: the module alone, for its tests without the hosting
# cases (cmake/OssiaOptions.cmake)
if(OSSIA_JUCE_EXAMPLES)
  add_subdirectory(examples/gain)
  add_subdirectory(examples/graph_host)
  add_subdirectory(examples/simple_synth)

  # The VST3s of the examples, for the hosting tests of tests/Juce
  set(OSSIA_JUCE_GAIN_VST3
    "$<TARGET_GENEX_EVAL:OssiaJuceGain_VST3,$<TARGET_PROPERTY:OssiaJuceGain_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>"
    CACHE INTERNAL "")
  set(OSSIA_JUCE_SYNTH_VST3
    "$<TARGET_GENEX_EVAL:SimpleSynth_VST3,$<TARGET_PROPERTY:SimpleSynth_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>"
    CACHE INTERNAL "")
  set(OSSIA_JUCE_SYNTH_OSCQUERY_VST3
    "$<TARGET_GENEX_EVAL:SimpleSynthOSCQuery_VST3,$<TARGET_PROPERTY:SimpleSynthOSCQuery_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>"
    CACHE INTERNAL "")
endif()
