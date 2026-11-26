cmake_minimum_required(VERSION 3.25)

project(WinSvcTemplate
    VERSION 1.0.0
    DESCRIPTION "Production-quality C++17 Windows service template"
    LANGUAGES CXX RC)

if(NOT WIN32)
    message(FATAL_ERROR "This project builds a Windows service and only supports Windows.")
endif()

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(WINSVC_BUILD_TESTS "Build the GoogleTest unit tests (needs vcpkg, feature 'tests')" OFF)
option(WINSVC_ENABLE_TEST_HOOKS
    "Compile the --crash-after / --slow-stop / --wait-for-debugger start arguments. Turn OFF for shipping builds."
    ON)
option(WINSVC_ENABLE_ASAN "Build with MSVC AddressSanitizer (/fsanitize=address)" OFF)

# ---------------------------------------------------------------------------
# Global toolchain settings
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static CRT (/MT, /MTd): the service runs on a clean machine without the
# Visual C++ Redistributable. vcpkg uses the matching x64-windows-static triplet.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# PDBs for Debug *and* Release: Release crash dumps are useless without symbols.
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,Release,RelWithDebInfo>:ProgramDatabase>")

# Shared warning level / defines, applied to every target through one interface library.
add_library(winsvc_build_options INTERFACE)
target_compile_options(winsvc_build_options INTERFACE
    /W4 /WX /permissive- /utf-8 /Zc:__cplusplus
    $<$<BOOL:${WINSVC_ENABLE_ASAN}>:/fsanitize=address>)
target_compile_definitions(winsvc_build_options INTERFACE
    UNICODE _UNICODE
    WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00          # Windows 10 / Server 2016 and later
    $<$<BOOL:${WINSVC_ENABLE_TEST_HOOKS}>:WINSVC_ENABLE_TEST_HOOKS=1>)
target_link_options(winsvc_build_options INTERFACE
    $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>)

# Generated headers (version.h, messages.h) live here.
set(WINSVC_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
configure_file(src/version.h.in "${WINSVC_GENERATED_DIR}/version.h" @ONLY)

# ---------------------------------------------------------------------------
# winsvc_core: pure logic (parsing, state rules, naming). No side effects on
# the system, so every function is unit-testable.
# ---------------------------------------------------------------------------
add_library(winsvc_core STATIC
    src/core/cli.cpp
    src/core/log_rotation.cpp)
target_include_directories(winsvc_core PUBLIC src "${WINSVC_GENERATED_DIR}")
target_link_libraries(winsvc_core PUBLIC winsvc_build_options)

# ---------------------------------------------------------------------------
# winsvc_runtime: everything that talks to Windows (SCM, Event Log, files,
# threads). Kept as a library so the unit tests can exercise it too.
# ---------------------------------------------------------------------------
add_library(winsvc_runtime STATIC
    src/win/win_util.cpp
    src/win/file_logger.cpp
    src/win/logger.cpp)
target_link_libraries(winsvc_runtime PUBLIC winsvc_core shell32 ole32)

# ---------------------------------------------------------------------------
# Service executable
# ---------------------------------------------------------------------------
add_executable(winsvc
    src/main.cpp)
target_link_libraries(winsvc PRIVATE winsvc_runtime)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(WINSVC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
