cmake_minimum_required(VERSION 3.24)

project(GriffinWireless VERSION 1.0.0 LANGUAGES CXX RC)

# Link the MSVC runtime statically so the portable EXE has no VC runtime prerequisite.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT WIN32)
    message(FATAL_ERROR "Griffin Wireless is a Windows-only application.")
endif()

add_executable(GriffinWireless WIN32
    src/main.cpp
    src/battery_reader.cpp
    app.rc
)

target_compile_features(GriffinWireless PRIVATE cxx_std_20)
target_compile_definitions(GriffinWireless PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
    WINVER=0x0A00
)
target_include_directories(GriffinWireless PRIVATE src)
target_link_libraries(GriffinWireless PRIVATE
    setupapi
    hid
    shell32
    comctl32
    user32
    gdi32
    advapi32
)

if(MSVC)
    target_compile_options(GriffinWireless PRIVATE /W4 /permissive- /EHsc /utf-8)
    target_link_options(GriffinWireless PRIVATE /SUBSYSTEM:WINDOWS)
endif()

enable_testing()
add_executable(protocol_tests tests/protocol_tests.cpp)
target_compile_features(protocol_tests PRIVATE cxx_std_20)
target_include_directories(protocol_tests PRIVATE src)
add_test(NAME protocol_tests COMMAND protocol_tests)
