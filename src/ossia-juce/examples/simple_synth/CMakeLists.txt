# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
#
# One synth, two plugins from the same sources:
#   SimpleSynth           JUCE only
#   SimpleSynthOSCQuery   the same, plus ossia-juce
# The one difference: SIMPLE_SYNTH_OSCQUERY=1, and the module linked.

set(simple_synth_formats VST3 Standalone)
if(APPLE)
  list(APPEND simple_synth_formats AU)
endif()

function(simple_synth target product code oscquery)
  juce_add_plugin(${target}
    VERSION 0.3.0
    PRODUCT_NAME "${product}"
    COMPANY_NAME "ossia"
    BUNDLE_ID "io.ossia.juce.${target}"
    PLUGIN_MANUFACTURER_CODE Ossi
    PLUGIN_CODE ${code}
    AU_EXPORT_PREFIX ${target}AU
    FORMATS ${simple_synth_formats}
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

  target_sources(${target} PRIVATE SimpleSynthProcessor.cpp)
  target_compile_definitions(${target}
    PUBLIC
      JUCE_WEB_BROWSER=0
      JUCE_USE_CURL=0
      JUCE_VST3_CAN_REPLACE_VST2=0
      JUCE_REPORT_APP_USAGE=0
    PRIVATE
      SIMPLE_SYNTH_OSCQUERY=${oscquery})
  target_link_libraries(${target}
    PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags)

  # ossia-juce: the module, and libossia under it
  if(oscquery)
    target_link_libraries(${target} PRIVATE ossia_juce ossia)
  endif()

  if(APPLE)
    # Each binary exports its entry points and nothing else (see
    # examples/gain/CMakeLists.txt); each bundle signed once complete
    target_link_options(${target}_VST3 PRIVATE
      "LINKER:-exported_symbol,_GetPluginFactory" "LINKER:-exported_symbol,_bundleEntry"
      "LINKER:-exported_symbol,_bundleExit")
    target_link_options(${target}_AU PRIVATE
      "LINKER:-exported_symbol,_${target}AUFactory" "LINKER:-exported_symbol,_JuceAUFactory")
    foreach(format VST3 AU)
      add_custom_command(TARGET ${target}_${format} POST_BUILD
        COMMAND xcrun codesign --force --sign - --timestamp=none "$<TARGET_BUNDLE_DIR:${target}_${format}>"
        VERBATIM)
    endforeach()
  endif()
endfunction()

simple_synth(SimpleSynth "Simple Synth" SmSy 0)
simple_synth(SimpleSynthOSCQuery "Simple Synth OSCQuery" SmSq 1)
