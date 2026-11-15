cmake_minimum_required(VERSION 3.24)
project(Melodia VERSION 3.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Melodia (Мелодия) v3.1 требует Windows 11 (x64) для сборки!")
endif()

find_package(Qt6 COMPONENTS Core Gui Widgets Svg REQUIRED)

find_package(Python3 COMPONENTS Interpreter Development REQUIRED)
include(FetchContent)
FetchContent_Declare(
    pybind11
    URL https://github.com/pybind/pybind11/archive/refs/tags/v2.12.0.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(pybind11)

FetchContent_Declare(
    Corrosion
    URL https://github.com/corrosion-rs/corrosion/archive/refs/tags/v0.5.0.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(Corrosion)

corrosion_import_crate(MANIFEST_PATH rust_audio_engine/Cargo.toml)

add_executable(Melodia WIN32
    src/main.cpp
    src/TrackRowWidget.h
    src/MainWindow.h
    src/MainWindow.cpp
    src/SettingsDialog.h
    src/SettingsDialog.cpp
    src/RustAudioBridge.h
    src/app_icon.rc
)

target_include_directories(Melodia PRIVATE src)

target_link_libraries(Melodia PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Svg
    pybind11::embed
    rust_audio_engine
    dwmapi
    user32
    propsys
    runtimeobject
    ole32
    oleaut32
)

add_custom_command(TARGET Melodia POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/python_services $<TARGET_FILE_DIR:Melodia>/python_services
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/plugins $<TARGET_FILE_DIR:Melodia>/plugins
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/themes $<TARGET_FILE_DIR:Melodia>/themes
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/config $<TARGET_FILE_DIR:Melodia>/config
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/assets $<TARGET_FILE_DIR:Melodia>/assets
)
