# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#
# A host of the same program as its plugins, as prism-host: two gains of the
# example in an AudioProcessorGraph, published by one graph_server under /bol
# and /verre. A console program, on the default audio output.

juce_add_console_app(OssiaJuceGraphHost VERSION 0.2.5 PRODUCT_NAME "ossia-juce graph host")
juce_generate_juce_header(OssiaJuceGraphHost)
target_sources(OssiaJuceGraphHost PRIVATE
  GraphHost.cpp
  "${CMAKE_CURRENT_SOURCE_DIR}/../gain/GainProcessor.cpp")
target_include_directories(OssiaJuceGraphHost PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../gain")
target_compile_definitions(OssiaJuceGraphHost PRIVATE
  JUCE_MODAL_LOOPS_PERMITTED=1
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0)
target_link_libraries(OssiaJuceGraphHost
  PRIVATE ossia_juce ossia juce::juce_audio_utils
  PUBLIC juce::juce_recommended_config_flags)
