cmake_minimum_required(VERSION 3.23)
project(Melodia VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Melodia 1.0.0 требует 64-битную целевую платформу (x86_64)!")
endif()

if(WIN32)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MSVC)
        add_compile_options(/Zc:__cplusplus /permissive- /utf-8)
    endif()
elseif(UNIX AND NOT APPLE)
    add_compile_options(-Wall -Wextra -Wno-unused-parameter)
else()
    message(FATAL_ERROR "Melodia 1.0.0 поддерживает только Windows 10/11 (x64) и Linux (x86_64)!")
endif()

find_package(Qt6 COMPONENTS Core Gui Widgets Svg Network Concurrent REQUIRED)

find_package(Python3 COMPONENTS Interpreter Development REQUIRED)

# Поддержка системного pybind11 (Fedora: python3-pybind11 / pybind11-devel) с fallback на FetchContent
find_package(pybind11 CONFIG QUIET)
if(NOT pybind11_FOUND)
    include(FetchContent)
    FetchContent_Declare(
        pybind11
        URL https://github.com/pybind/pybind11/archive/refs/tags/v2.12.0.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(pybind11)
else()
    message(STATUS "Melodia: Используется системный пакет pybind11 (${pybind11_DIR})")
endif()

# Поддержка Corrosion либо прямой офлайн-линковки статической библиотеки rust_audio_engine
option(MELODIA_USE_CORROSION "Использовать Corrosion для сборки Rust-крейта" OFF)
option(MELODIA_OFFLINE_BUILD "Собирать Rust из уже загруженных зависимостей" OFF)

if(MELODIA_USE_CORROSION)
    include(FetchContent)
    FetchContent_Declare(
        Corrosion
        URL https://github.com/corrosion-rs/corrosion/archive/refs/tags/v0.5.0.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(Corrosion)
    corrosion_import_crate(MANIFEST_PATH rust_audio_engine/Cargo.toml)
    set(RUST_ENGINE_TARGET rust_audio_engine)
else()
    find_program(CARGO_EXECUTABLE cargo REQUIRED)
    if(WIN32)
        set(RUST_LIB_FILENAME "rust_audio_engine.lib")
    else()
        set(RUST_LIB_FILENAME "librust_audio_engine.a")
    endif()

    set(RUST_TARGET_DIR "${CMAKE_BINARY_DIR}/cargo-target")
    set(RUST_STATIC_LIB "${RUST_TARGET_DIR}/release/${RUST_LIB_FILENAME}")

    set(CARGO_OFFLINE_FLAG "")
    if(MELODIA_OFFLINE_BUILD)
        set(CARGO_OFFLINE_FLAG "--offline")
    endif()

    # Rust panic locations can embed the developer's registry path even in stripped Release builds.
    if(DEFINED ENV{CARGO_HOME} AND NOT "$ENV{CARGO_HOME}" STREQUAL "")
        set(CARGO_BUILD_HOME "$ENV{CARGO_HOME}")
    elseif(WIN32)
        set(CARGO_BUILD_HOME "$ENV{USERPROFILE}/.cargo")
    else()
        set(CARGO_BUILD_HOME "$ENV{HOME}/.cargo")
    endif()
    cmake_path(NORMAL_PATH CARGO_BUILD_HOME)
    cmake_path(NATIVE_PATH CARGO_BUILD_HOME CARGO_NATIVE_HOME)
    set(CARGO_PROJECT_PATH "${CMAKE_SOURCE_DIR}")
    cmake_path(NATIVE_PATH CARGO_PROJECT_PATH CARGO_NATIVE_PROJECT)
    string(ASCII 31 RUST_FLAG_SEPARATOR)
    set(CARGO_BUILD_FLAGS "$ENV{CARGO_ENCODED_RUSTFLAGS}")
    if(CARGO_BUILD_FLAGS STREQUAL "" AND DEFINED ENV{RUSTFLAGS})
        string(REPLACE " " "${RUST_FLAG_SEPARATOR}" CARGO_BUILD_FLAGS "$ENV{RUSTFLAGS}")
    endif()
    if(NOT CARGO_BUILD_FLAGS STREQUAL "")
        string(APPEND CARGO_BUILD_FLAGS "${RUST_FLAG_SEPARATOR}")
    endif()
    string(APPEND CARGO_BUILD_FLAGS
        "--remap-path-prefix=${CARGO_NATIVE_HOME}/registry=/cargo/registry"
        "${RUST_FLAG_SEPARATOR}--remap-path-prefix=${CARGO_NATIVE_PROJECT}=/melodia")
    if(WIN32)
        string(APPEND CARGO_BUILD_FLAGS
            "${RUST_FLAG_SEPARATOR}--remap-path-prefix=${CARGO_BUILD_HOME}/registry=/cargo/registry"
            "${RUST_FLAG_SEPARATOR}--remap-path-prefix=${CMAKE_SOURCE_DIR}=/melodia")
    endif()

    set(RUST_BUILD_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/BuildRust.cmake")
    configure_file(cmake/BuildRust.cmake.in "${RUST_BUILD_SCRIPT}" @ONLY)
    add_custom_command(
        OUTPUT "${RUST_STATIC_LIB}"
        COMMAND ${CMAKE_COMMAND} -P "${RUST_BUILD_SCRIPT}"
        DEPENDS "${RUST_BUILD_SCRIPT}"
                "${CMAKE_SOURCE_DIR}/rust_audio_engine/src/lib.rs"
                "${CMAKE_SOURCE_DIR}/rust_audio_engine/Cargo.toml"
                "${CMAKE_SOURCE_DIR}/rust_audio_engine/Cargo.lock"
                "${CMAKE_SOURCE_DIR}/.cargo/config.toml"
        COMMENT "Сборка нативного аудиодвижка rust_audio_engine (release)..."
        VERBATIM
    )

    add_custom_target(rust_audio_engine_build DEPENDS "${RUST_STATIC_LIB}")
    add_library(rust_audio_engine_static STATIC IMPORTED GLOBAL)
    set_target_properties(rust_audio_engine_static PROPERTIES
        IMPORTED_LOCATION "${RUST_STATIC_LIB}"
    )
    add_dependencies(rust_audio_engine_static rust_audio_engine_build)
    set(RUST_ENGINE_TARGET rust_audio_engine_static)
endif()

set(MELODIA_SOURCES
    src/AvatarCrop.cpp
    src/ModalPanel.cpp
    src/MelodiaComboBox.cpp
    src/Onboarding.h
    src/Onboarding.cpp
    src/UiMotion.h
    src/UiMotion.cpp
    src/HomePage.h
    src/HomePage.cpp
    src/TrackRowWidget.h
    src/PlaylistsViewWidget.h
    src/PlaybackPluginAPI.h
    src/PlaybackManager.h
    src/PlaybackManager.cpp
    src/SpotifySoloistPlugin.h
    src/SpotifySoloistPlugin.cpp
    src/SpotifySoloistSession.h
    src/SpotifySoloistSession.cpp
    src/MainWindow.h
    src/MainWindow.cpp
    src/SettingsDialog.h
    src/SettingsDialog.cpp
    src/RustAudioBridge.h
)

add_library(melodia_ui OBJECT ${MELODIA_SOURCES})
target_include_directories(melodia_ui PUBLIC src)

if(WIN32)
    add_executable(Melodia WIN32 src/main.cpp src/app_icon.rc)
else()
    add_executable(Melodia src/main.cpp)
endif()
target_link_libraries(Melodia PRIVATE melodia_ui)

if(WIN32)
    set(PLATFORM_LIBS
        dwmapi
        user32
        shell32
        propsys
        runtimeobject
        ole32
        oleaut32
        ws2_32
        userenv
        bcrypt
        ntdll
        crypt32
        secur32
        ncrypt
        advapi32
        mmdevapi
        avrt
    )
else()
    find_package(Threads REQUIRED)
    find_package(OpenSSL REQUIRED)
    set(PLATFORM_LIBS
        Threads::Threads
        OpenSSL::SSL
        OpenSSL::Crypto
        dl
        m
    )
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(ALSA QUIET alsa)
        if(ALSA_FOUND)
            list(APPEND PLATFORM_LIBS ${ALSA_LIBRARIES})
        else()
            list(APPEND PLATFORM_LIBS asound)
        endif()
    else()
        list(APPEND PLATFORM_LIBS asound)
    endif()
endif()

target_link_libraries(melodia_ui PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Svg
    Qt6::Concurrent
    Qt6::Network
    pybind11::embed
    ${RUST_ENGINE_TARGET}
    ${PLATFORM_LIBS}
)

add_executable(test_mock_playback_plugin
    tests/test_mock_playback_plugin.cpp
    src/PlaybackPluginAPI.h
    src/PlaybackManager.h
    src/PlaybackManager.cpp
    src/MockPlaybackPlugin.h
    src/MockPlaybackPlugin.cpp
)

target_include_directories(test_mock_playback_plugin PRIVATE src)

target_link_libraries(test_mock_playback_plugin PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
)
enable_testing()
add_test(NAME playback_plugin_contract COMMAND test_mock_playback_plugin)
set_tests_properties(playback_plugin_contract PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

find_package(Qt6 COMPONENTS Test QUIET)
if(TARGET Qt6::Test)
    add_executable(test_spotify_soloist_plugin
        tests/test_spotify_soloist_plugin.cpp
        src/PlaybackPluginAPI.h
        src/SpotifySoloistPlugin.h
        src/SpotifySoloistPlugin.cpp
    )
    target_include_directories(test_spotify_soloist_plugin PRIVATE src)
    target_link_libraries(test_spotify_soloist_plugin PRIVATE Qt6::Test Qt6::Widgets)
    add_test(NAME spotify_soloist_plugin_contract COMMAND test_spotify_soloist_plugin)
    add_executable(test_spotify_soloist_session
        tests/test_spotify_soloist_session.cpp
        src/SpotifySoloistSession.h
        src/SpotifySoloistSession.cpp
    )
    target_include_directories(test_spotify_soloist_session PRIVATE src)
    target_link_libraries(test_spotify_soloist_session PRIVATE Qt6::Test Qt6::Network)
    add_test(NAME spotify_soloist_session_contract COMMAND test_spotify_soloist_session)

    add_executable(test_wave_navigation tests/test_wave_navigation.cpp)
    target_link_libraries(test_wave_navigation PRIVATE melodia_ui Qt6::Test)
    add_test(NAME wave_navigation_contract COMMAND test_wave_navigation)
    if(WIN32)
        # Match the Windows platform plugin deployed alongside the test executable.
        set_tests_properties(wave_navigation_contract PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_FORCE_STDERR_LOGGING=1")
    else()
        set_tests_properties(wave_navigation_contract PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endif()

add_custom_target(melodia_runtime_files
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/python_services $<TARGET_FILE_DIR:Melodia>/python_services
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/plugins $<TARGET_FILE_DIR:Melodia>/plugins
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/themes $<TARGET_FILE_DIR:Melodia>/themes
    COMMAND ${CMAKE_COMMAND} -E make_directory
        $<TARGET_FILE_DIR:Melodia>/config
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_SOURCE_DIR}/config/settings.default.json $<TARGET_FILE_DIR:Melodia>/config/settings.default.json
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/assets $<TARGET_FILE_DIR:Melodia>/assets
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/docs $<TARGET_FILE_DIR:Melodia>/docs
    VERBATIM
)
add_dependencies(Melodia melodia_runtime_files)
