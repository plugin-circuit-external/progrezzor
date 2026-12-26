# Progrezzor as a WCLAP, see circuit-forge/cmake/circuit-forge.cmake for the two configurations. It needs no submodules.
cmake_minimum_required(VERSION 3.25)
project(progrezzor-wclap VERSION 1.1.0 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CIRCUIT_FORGE "${CMAKE_CURRENT_LIST_DIR}/../../circuit-forge" CACHE PATH "circuit-forge checkout")

set(CIRCUIT_FORGE_JUCE_DEFINITIONS
    JucePlugin_Name="Progrezzor" JucePlugin_Desc="Progrezzor" JucePlugin_Manufacturer="Henrik Juhl"
    JucePlugin_VersionString="${PROJECT_VERSION}" JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1
    JucePlugin_ProducesMidiOutput=1 JucePlugin_IsMidiEffect=0 JucePlugin_EditorRequiresKeyboardFocus=0
    JUCE_USE_MP3AUDIOFORMAT=0)
include("${CIRCUIT_FORGE}/cmake/circuit-forge-juce.cmake")

set(ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(SRC "${ROOT}/src")
set(BUNDLE "${CMAKE_BINARY_DIR}/progrezzor.wclap")

add_library(progrezzor_processor OBJECT "${SRC}/PluginProcessor.cpp"
    "${SRC}/engine/ChordEngine.cpp" "${SRC}/engine/Library.cpp" "${SRC}/engine/QuickText.cpp" "${SRC}/engine/ChordPro.cpp"
    "${SRC}/engine/KeyGuess.cpp" "${SRC}/engine/LoopPlan.cpp" "${SRC}/engine/LoopCursor.cpp")
target_include_directories(progrezzor_processor PUBLIC "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated" "${SRC}")
target_compile_definitions(progrezzor_processor PUBLIC PROGREZZOR_BUILD_ID="c77fccb" # the original's commit
    $<$<NOT:$<STREQUAL:${CIRCUIT_FORGE_VARIANT},editor>>:PROGREZZOR_HEADLESS=1>)
target_compile_options(progrezzor_processor PRIVATE -w)
target_link_libraries(progrezzor_processor PUBLIC circuit_forge_juce)

if(CIRCUIT_FORGE_VARIANT STREQUAL "editor")
    set(FONTS "${CIRCUIT_FORGE}/.toolchains/fonts/DejaVuSans.ttf" "${CIRCUIT_FORGE}/.toolchains/fonts/DejaVuSans-Bold.ttf")
    circuit_forge_binary_data(WEB_FONTS WebFonts ${FONTS})
    circuit_forge_binary_data(BINARY_DATA BinaryData "${ROOT}/resources/fonts/ChakraPetch/ChakraPetch-SemiBold.ttf"
        "${ROOT}/resources/fonts/ChakraPetch/ChakraPetch-Bold.ttf" "${ROOT}/resources/fonts/Inter/Inter-SemiBold.otf")
    circuit_forge_binary_data(LICENCE_DATA LicenceData "${ROOT}/THIRD-PARTY-NOTICES.txt")
    target_sources(progrezzor_processor PRIVATE ${BINARY_DATA}) # it includes the editor's header
    add_executable(progrezzor_editor editor.cpp "${SRC}/PluginEditor.cpp" ${WEB_FONTS} ${LICENCE_DATA})
    target_compile_options(progrezzor_editor PRIVATE -w)
    target_link_libraries(progrezzor_editor PRIVATE progrezzor_processor)
    circuit_forge_editor(progrezzor_editor BUNDLE "${BUNDLE}" PAGE "${CMAKE_CURRENT_LIST_DIR}/index.html")
else()
    file(GLOB PIANO CONFIGURE_DEPENDS "${ROOT}/resources/piano/piano_*.flac")
    circuit_forge_binary_data(PIANO_DATA PianoData ${PIANO})
    target_sources(progrezzor_processor PRIVATE ${PIANO_DATA})
    add_executable(progrezzor_module module.cpp "${CIRCUIT_FORGE}/modules/wclap_juce/plugin.cpp")
    target_link_libraries(progrezzor_module PRIVATE progrezzor_processor)
    circuit_forge_module(progrezzor_module BUNDLE "${BUNDLE}")
    add_custom_command(TARGET progrezzor_module POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy "${ROOT}/LICENSE" "${BUNDLE}/LICENSE" VERBATIM)
endif()
