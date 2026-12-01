# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#
# A gain whose parameters are published over OSCQuery by the ossia-juce module:
# VST3 and standalone, and AU on macOS.

set(ossia_juce_gain_formats VST3 Standalone)
if(APPLE)
  list(APPEND ossia_juce_gain_formats AU)
endif()

juce_add_plugin(OssiaJuceGain
  VERSION 0.1.0
  PRODUCT_NAME "ossia-juce Gain"
  COMPANY_NAME "ossia"
  BUNDLE_ID "io.ossia.juce.gain"
  PLUGIN_MANUFACTURER_CODE Ossi
  PLUGIN_CODE OjGn
  AU_EXPORT_PREFIX OssiaJuceGainAU
  FORMATS ${ossia_juce_gain_formats}
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  COPY_PLUGIN_AFTER_BUILD FALSE)

juce_generate_juce_header(OssiaJuceGain)
target_sources(OssiaJuceGain PRIVATE GainProcessor.cpp)
target_compile_definitions(OssiaJuceGain PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_DISPLAY_SPLASH_SCREEN=0
  JUCE_REPORT_APP_USAGE=0)
target_link_libraries(OssiaJuceGain
  PRIVATE ossia_juce ossia juce::juce_audio_utils
  PUBLIC juce::juce_recommended_config_flags)

if(APPLE)
  # Each binary exports its entry points and nothing else: two plugins that
  # each carry libossia and Boost in a process would otherwise share some of
  # their weak symbols. As PRISM Automation does (plugin/CMakeLists.txt).
  target_link_options(OssiaJuceGain_VST3 PRIVATE
    "LINKER:-exported_symbol,_GetPluginFactory" "LINKER:-exported_symbol,_bundleEntry"
    "LINKER:-exported_symbol,_bundleExit")
  target_link_options(OssiaJuceGain_AU PRIVATE
    "LINKER:-exported_symbol,_OssiaJuceGainAUFactory" "LINKER:-exported_symbol,_JuceAUFactory")
  # Each bundle signed last, once every file is in it: a host such as Live
  # does not load a VST3 whose signature does not cover its moduleinfo.json.
  foreach(format VST3 AU)
    add_custom_command(TARGET OssiaJuceGain_${format} POST_BUILD
      COMMAND xcrun codesign --force --sign - --timestamp=none "$<TARGET_BUNDLE_DIR:OssiaJuceGain_${format}>"
      VERBATIM)
  endforeach()
endif()
