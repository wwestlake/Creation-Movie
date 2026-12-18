cmake_minimum_required(VERSION 3.22)

set(CREATION_MOVIE_VERSION "0.0.1" CACHE STRING "Djehuti Movie product version")
project(CreationMovie VERSION ${CREATION_MOVIE_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # The installed Windows SDK 19041 C++/WinRT projection uses the legacy
    # coroutine header. Isolate its required language mode to this adapter;
    # the Movie application and all other sources remain C++20.
    set_source_files_properties(Source/MovieVisualCapture.cpp PROPERTIES COMPILE_OPTIONS "/std:c++17;/await")
    string(APPEND CMAKE_CXX_FLAGS_RELEASE " /Zi")
    string(APPEND CMAKE_EXE_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF")
    string(APPEND CMAKE_MODULE_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF")
endif()

if(NOT DEFINED JUCE_DIR)
    message(FATAL_ERROR "Set JUCE_DIR to your JUCE root directory before configuring (same JUCE checkout Djehuti Station and Djehuti Engine use).")
endif()

include(cmake/CreationSharedLLVM.cmake)
configure_creation_shared_llvm(CM "Djehuti Movie")
include(cmake/MovieFFmpeg.cmake)
include(cmake/MovieWebCam.cmake)

set(CREATION_SUITE_SHARED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../shared" CACHE PATH "Path to the Creation Suite shared code root")

add_subdirectory("${JUCE_DIR}" juce)
add_subdirectory(Language)

set(CM_ASSET_SYSTEM_TARGET "")
if(EXISTS "${CREATION_SUITE_SHARED_DIR}/AssetSystem/CMakeLists.txt")
    add_subdirectory("${CREATION_SUITE_SHARED_DIR}/AssetSystem"
                     "${CMAKE_CURRENT_BINARY_DIR}/CreationSuiteSharedAssetSystem")
    set(CM_ASSET_SYSTEM_TARGET creation_suite_asset_system)
endif()

set(CM_VFS_TARGET "")
if(EXISTS "${CREATION_SUITE_SHARED_DIR}/VFS/CMakeLists.txt")
    add_subdirectory("${CREATION_SUITE_SHARED_DIR}/VFS"
                     "${CMAKE_CURRENT_BINARY_DIR}/CreationSuiteSharedVFS")
    set(CM_VFS_TARGET creation_suite_vfs)
endif()

set(CM_SERVICES_TARGET "")
if(EXISTS "${CREATION_SUITE_SHARED_DIR}/Services/CMakeLists.txt")
    add_subdirectory("${CREATION_SUITE_SHARED_DIR}/Services"
                     "${CMAKE_CURRENT_BINARY_DIR}/CreationSuiteSharedServices")
    set(CM_SERVICES_TARGET creation_suite_services)
endif()

set(CM_LITESEMRAG_TARGET "")
if(EXISTS "${CREATION_SUITE_SHARED_DIR}/LiteSemRag/CMakeLists.txt")
    add_subdirectory("${CREATION_SUITE_SHARED_DIR}/LiteSemRag"
                     "${CMAKE_CURRENT_BINARY_DIR}/CreationSuiteSharedLiteSemRag")
    set(CM_LITESEMRAG_TARGET creation_suite_litesemrag)
endif()

# Shared voice synthesis (Kokoro through Sherpa-ONNX). The runtime DLLs are loaded at run time from the exe folder;
# SHERPA_ONNX_RUNTIME_DIR is where they are copied from. Release DLLs serve both configurations (C API, own CRT use).
add_subdirectory("${CREATION_SUITE_SHARED_DIR}/VoiceSynthesis" "${CMAKE_CURRENT_BINARY_DIR}/CreationSuiteSharedVoice")
set(SHERPA_ONNX_RUNTIME_DIR "D:/Djehuti-Deps/sherpa-onnx/v2.0.3/release" CACHE PATH "Folder with sherpa-onnx-c-api.dll, onnxruntime.dll (Sherpa-ONNX v2.0.3 win-x64 shared MD Release)")

set(CM_UI_TARGET "")
if(EXISTS "${CREATION_SUITE_SHARED_DIR}/UI/CMakeLists.txt")
    add_subdirectory("${CREATION_SUITE_SHARED_DIR}/UI"
                     "${CMAKE_CURRENT_BINARY_DIR}/CreationSuiteSharedUI")
    set(CM_UI_TARGET creation_suite_ui)
endif()

set(CM_VIRTUAL_ENGINEER_TARGET "")
if(EXISTS "${CREATION_SUITE_SHARED_DIR}/VirtualEngineer/CMakeLists.txt")
    add_subdirectory("${CREATION_SUITE_SHARED_DIR}/VirtualEngineer"
                     "${CMAKE_CURRENT_BINARY_DIR}/CreationSuiteSharedVirtualEngineer")
    set(CM_VIRTUAL_ENGINEER_TARGET creation_suite_virtual_engineer creation_suite_virtual_engineer_ui)
endif()

set(CM_TIMELINE_TARGET "")
if(EXISTS "${CREATION_SUITE_SHARED_DIR}/Timeline/CMakeLists.txt")
    add_subdirectory("${CREATION_SUITE_SHARED_DIR}/Timeline"
                     "${CMAKE_CURRENT_BINARY_DIR}/CreationSuiteSharedTimeline")
    set(CM_TIMELINE_TARGET creation_suite_timeline)
endif()

set(CM_INTEROP_TARGET "")
if(EXISTS "${CREATION_SUITE_SHARED_DIR}/Interop/CMakeLists.txt")
    add_subdirectory("${CREATION_SUITE_SHARED_DIR}/Interop"
                     "${CMAKE_CURRENT_BINARY_DIR}/CreationSuiteSharedInterop")
    set(CM_INTEROP_TARGET creation_suite_interop)
endif()

if(EXISTS "${CREATION_SUITE_SHARED_DIR}/JuceDocking/CMakeLists.txt")
    add_subdirectory("${CREATION_SUITE_SHARED_DIR}/JuceDocking"
                     "${CMAKE_CURRENT_BINARY_DIR}/CreationSuiteSharedDocking")
endif()

if(NOT TARGET node_system)
    add_subdirectory("${CREATION_SUITE_SHARED_DIR}/NodeSystem" CreationSuiteSharedNodeSystem)
endif()

juce_add_gui_app(CreationMovieApp
    PRODUCT_NAME "Djehuti Movie"
    COMPANY_NAME "LagDaemon Software"
    BUNDLE_ID "com.lagdaemon.creationmovie"
    ICON_BIG "${CREATION_SUITE_SHARED_DIR}/UI/assets/creation_movie.png"
    ICON_SMALL "${CREATION_SUITE_SHARED_DIR}/UI/assets/creation_movie.png"
)

movie_copy_ffmpeg(CreationMovieApp)

juce_generate_juce_header(CreationMovieApp)

target_include_directories(CreationMovieApp PRIVATE
    "${CREATION_SUITE_SHARED_DIR}/JuceDocking"
    "${CREATION_SUITE_SHARED_DIR}/JuceDocking/include"
)

target_sources(CreationMovieApp PRIVATE
    Source/Main.cpp
    Source/MainComponent.cpp
    ThirdParty/qrcodegen/qrcodegen.cpp
    Source/MainComponent.h
    Source/TrackTimeline.inc
    Source/TrackInspector.inc
    Source/TrackUiCheck.inc
    Source/EffectsPanel.inc
    Source/MovieDocument.cpp
    Source/MovieProjectMedia.cpp Source/MovieProjectMedia.h
    Source/MovieRecording.cpp Source/MovieRecordingWriter.cpp
    Source/MovieTracks.cpp
    Source/MovieVisualCapture.cpp Source/MovieDeviceCapture.cpp Source/MovieVisualCapture.h
    Source/MovieTransitions.cpp Source/MovieTransitions.h Source/TransitionPanel.inc Source/MovieTransitionCards.h
    Source/MovieAutomation.cpp Source/MovieAutomation.h
    Source/MovieEffects.cpp
    Source/MovieEffects.h
    Source/MovieDocument.h
    Source/MovieMedia.cpp
    Source/MovieMedia.h
    Source/MoviePlayback.cpp
    Source/MovieWebCam.cpp
    Source/MoviePlayback.h
    Source/MovieExport.cpp
    Source/MovieVoice.cpp Source/MovieVoice.h Source/VoicePanel.inc Source/VoiceCommands.inc
    Source/Legal/EulaText.cpp
    Source/Legal/EulaText.h
    Source/Branding.cpp
    Source/Branding.h
)

target_compile_definitions(CreationMovieApp PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:CreationMovieApp,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:CreationMovieApp,JUCE_VERSION>"
)

target_link_libraries(CreationMovieApp PRIVATE
    ${CM_ASSET_SYSTEM_TARGET}
    ${CM_VFS_TARGET}
    ${CM_SERVICES_TARGET}
    ${CM_LITESEMRAG_TARGET}
    ${CM_VIRTUAL_ENGINEER_TARGET}
    ${CM_TIMELINE_TARGET}
    creation_suite_voice
    ${CM_UI_TARGET}
    ${CM_INTEROP_TARGET}
    movie_ffmpeg
    datachannel-static
    OpenSSL::Crypto
    creation_movie_language_host
    node_system
    CreationDock
    juce::juce_gui_extra
    juce::juce_audio_basics
    juce::juce_audio_devices
    juce::juce_audio_formats
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

if(EXISTS "${SHERPA_ONNX_RUNTIME_DIR}/sherpa-onnx-c-api.dll")
    add_custom_command(TARGET CreationMovieApp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SHERPA_ONNX_RUNTIME_DIR}/sherpa-onnx-c-api.dll" "${SHERPA_ONNX_RUNTIME_DIR}/onnxruntime.dll"
                "${SHERPA_ONNX_RUNTIME_DIR}/onnxruntime_providers_shared.dll" "$<TARGET_FILE_DIR:CreationMovieApp>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CREATION_SUITE_SHARED_DIR}/VoiceSynthesis/ThirdParty/sherpa-onnx/LICENSE-sherpa-onnx.txt"
                "${CREATION_SUITE_SHARED_DIR}/VoiceSynthesis/ThirdParty/LICENSE-kokoro-model-apache-2.0.txt" "$<TARGET_FILE_DIR:CreationMovieApp>"
        COMMENT "Copying Sherpa-ONNX runtime for voice synthesis")
else()
    message(WARNING "Sherpa-ONNX runtime not found in SHERPA_ONNX_RUNTIME_DIR (${SHERPA_ONNX_RUNTIME_DIR}); voice synthesis will report the runtime as missing.")
endif()

if(WIN32)
    target_link_libraries(CreationMovieApp PRIVATE windowsapp d3d11 dxgi dwmapi mfplat mfreadwrite mfuuid mf ole32 propsys)
endif()

install(TARGETS CreationMovieApp
    RUNTIME DESTINATION .
    RESOURCE DESTINATION .
)
install(FILES README.md LICENSE docs/EULA.txt DESTINATION .)

set(CPACK_PACKAGE_NAME "Djehuti Movie")
set(CPACK_PACKAGE_VENDOR "LagDaemon Software")
set(CPACK_PACKAGE_CONTACT "LagDaemon Software")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Djehuti Movie")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_FILE_NAME "djehuti-movie-${CPACK_PACKAGE_VERSION}-win64")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "Djehuti Movie")
set(CPACK_GENERATOR "ZIP;WIX")
set(CPACK_WIX_PROGRAM_MENU_FOLDER "Djehuti Movie")
set(CPACK_WIX_LICENSE_RTF "${CMAKE_CURRENT_SOURCE_DIR}/installer/EULA.rtf")
set(CPACK_PACKAGE_EXECUTABLES "Djehuti Movie" "Djehuti Movie")
set(CPACK_CREATE_DESKTOP_LINKS "Djehuti Movie")

include(CPack)

add_executable(MovieDocumentTests tests/MovieDocumentTests.cpp Source/MovieDocument.cpp Source/MovieTracks.cpp Source/MovieEffects.cpp Source/MovieAutomation.cpp Source/MovieTransitions.cpp)
target_include_directories(MovieDocumentTests PRIVATE Source)
target_link_libraries(MovieDocumentTests PRIVATE creation_suite_timeline juce::juce_data_structures juce::juce_audio_basics juce::juce_gui_basics)
target_compile_definitions(MovieDocumentTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)

if(WIN32)
    add_executable(MovieVisualCaptureTests tests/VisualCaptureTests.cpp Source/MovieVisualCapture.cpp Source/MovieDeviceCapture.cpp Source/MovieWebCam.cpp)
    target_include_directories(MovieVisualCaptureTests PRIVATE Source)
    target_link_libraries(MovieVisualCaptureTests PRIVATE movie_ffmpeg datachannel-static OpenSSL::Crypto juce::juce_gui_basics windowsapp d3d11 dxgi dwmapi mfplat mfreadwrite mfuuid mf ole32 propsys)
    movie_copy_ffmpeg(MovieVisualCaptureTests)
    target_compile_definitions(MovieVisualCaptureTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
endif()
enable_testing()
add_executable(WebCamReceiverTests tests/WebCamReceiverTests.cpp Source/MovieWebCam.cpp)
target_include_directories(WebCamReceiverTests PRIVATE Source)
target_link_libraries(WebCamReceiverTests PRIVATE movie_ffmpeg datachannel-static OpenSSL::Crypto juce::juce_gui_basics)
target_compile_definitions(WebCamReceiverTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
# Keep test hooks on these two sources; do not rebuild JUCE modules for a test-only define.
set_property(SOURCE Source/MovieWebCam.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,WebCamReceiverTests>:MOVIE_WEBCAM_TESTS=1>")
set_property(SOURCE tests/WebCamReceiverTests.cpp APPEND PROPERTY COMPILE_DEFINITIONS MOVIE_WEBCAM_TESTS=1)
movie_copy_ffmpeg(WebCamReceiverTests)
movie_copy_webcam_runtime(WebCamReceiverTests)
movie_copy_webcam_runtime(CreationMovieApp)
if(TARGET MovieVisualCaptureTests)
    movie_copy_webcam_runtime(MovieVisualCaptureTests)
endif()
add_test(NAME movie_document_tracks COMMAND MovieDocumentTests)

# The VFS service is a suite service: every build of Movie brings it up to date and stages it beside the app.
include("${CMAKE_CURRENT_SOURCE_DIR}/../../shared/CMake/CreationSuiteBuildSettings.cmake")
creation_suite_use_vfs_service(CreationMovieApp)

foreach(webcam_target CreationMovieApp WebCamReceiverTests MovieVisualCaptureTests)
    if(TARGET ${webcam_target})
        target_sources(${webcam_target} PRIVATE Source/MovieWebCamNetwork.cpp)
        if(WIN32)
            target_link_libraries(${webcam_target} PRIVATE iphlpapi ws2_32)
        endif()
    endif()
endforeach()
target_sources(WebCamReceiverTests PRIVATE ThirdParty/qrcodegen/qrcodegen.cpp)
