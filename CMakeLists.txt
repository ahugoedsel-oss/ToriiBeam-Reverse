cmake_minimum_required(VERSION 3.24)

# Universal Binary: debe fijarse ANTES de project()
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Universal binary" FORCE)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS" FORCE)

project(TORIIBEAM VERSION 1.0.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.8        # cambia por el último tag 8.x si lo prefieres
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(JUCE)

# WebUI/index.html -> BinaryData::index_html / BinaryData::index_htmlSize
juce_add_binary_data(TORIIBEAM_WebUI SOURCES WebUI/index.html)

juce_add_plugin(TORIIBEAM
    COMPANY_NAME            "Kid Miyagi"
    PRODUCT_NAME            "TORIIBEAM"
    PLUGIN_MANUFACTURER_CODE Kmiy
    PLUGIN_CODE             Trbm
    FORMATS                 VST3 AU
    BUNDLE_ID               com.kidmiyagi.toriibeam
    IS_SYNTH                FALSE
    NEEDS_MIDI_INPUT        FALSE
    NEEDS_MIDI_OUTPUT       FALSE
    NEEDS_WEB_BROWSER       TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    AU_MAIN_TYPE            kAudioUnitType_Effect
    VST3_CATEGORIES         Fx Reverb)

target_sources(TORIIBEAM PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginProcessor.h
    Source/PluginEditor.cpp
    Source/PluginEditor.h)

target_compile_definitions(TORIIBEAM PUBLIC
    JUCE_WEB_BROWSER=1
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(TORIIBEAM
    PRIVATE
        TORIIBEAM_WebUI
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)