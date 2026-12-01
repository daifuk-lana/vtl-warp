cmake_minimum_required(VERSION 3.22)

project(VTLWarp VERSION 0.1.0)

# Power-on FFT size: 1024 (default, ~21.3 ms latency @48 kHz) or 512
# (~10.7 ms, coarser envelope). This is only the initial state of the
# runtime "Low Latency" toggle; both sizes are always available in the
# GUI. See DESIGN.md for the trade-off notes.
set(VTWARP_FFT_SIZE 1024 CACHE STRING "STFT size: 512 or 1024")
if(NOT (VTWARP_FFT_SIZE EQUAL 512 OR VTWARP_FFT_SIZE EQUAL 1024))
    message(FATAL_ERROR "VTWARP_FFT_SIZE must be 512 or 1024 (got ${VTWARP_FFT_SIZE})")
endif()

# JUCE is expected at ~/workspace/libs/JUCE (cloned by the setup step).
# Override with -DJUCE_DIR=/path/to/JUCE if needed.
if(NOT DEFINED JUCE_DIR)
    set(JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../libs/JUCE")
endif()
add_subdirectory(${JUCE_DIR} JUCE)

juce_add_plugin(VTLWarp
    COMPANY_NAME "VTLWarp Project"
    BUNDLE_ID com.vtwarp.vtwarp
    PLUGIN_MANUFACTURER_CODE Vtwp
    PLUGIN_CODE Vtw1
    FORMATS VST3 Standalone
    PRODUCT_NAME "VTL Warp"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES "Fx")

juce_generate_juce_header(VTLWarp)

target_sources(VTLWarp PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/DSP/WarpEngine.cpp
    Source/GUI/SpectrumGraph.cpp)

target_compile_definitions(VTLWarp PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    VTWARP_FFT_SIZE=${VTWARP_FFT_SIZE})

target_link_libraries(VTLWarp PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)
