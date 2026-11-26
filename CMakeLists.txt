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
    $<$<BOOL:${WINSVC_ENABLE_TEST_HOOKS}>:WINSVC_ENABLE_TEST_HOOKS=1>
    # ASan enables STL container annotations; GoogleTest from vcpkg is built
    # without them, which the linker rejects (LNK2038 annotate_string/vector).
    $<$<BOOL:${WINSVC_ENABLE_ASAN}>:_DISABLE_VECTOR_ANNOTATION _DISABLE_STRING_ANNOTATION>)
target_link_options(winsvc_build_options INTERFACE
    $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>)

# With ASan, MSVC links the ASan runtime as a DLL (also with the static CRT).
# Copy it next to an executable so it runs outside a Developer prompt.
function(winsvc_copy_asan_runtime target)
    if(WINSVC_ENABLE_ASAN)
        get_filename_component(_cl_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set(_asan_dll "${_cl_dir}/clang_rt.asan_dynamic-x86_64.dll")
        if(EXISTS "${_asan_dll}")
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_asan_dll}" "$<TARGET_FILE_DIR:${target}>"
                VERBATIM)
        endif()
    endif()
endfunction()

# Generated headers (version.h, messages.h) live here.
set(WINSVC_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
configure_file(src/version.h.in "${WINSVC_GENERATED_DIR}/version.h" @ONLY)

# ---------------------------------------------------------------------------
# winsvc_core: pure logic (parsing, state rules, naming). No side effects on
# the system, so every function is unit-testable.
# ---------------------------------------------------------------------------
add_library(winsvc_core STATIC
    src/core/cli.cpp
    src/core/log_rotation.cpp
    src/core/pending_wait.cpp
    src/core/service_names.cpp
    src/core/status_tracker.cpp
    src/core/control_queue.cpp
    src/core/stop_policy.cpp)
target_include_directories(winsvc_core PUBLIC src "${WINSVC_GENERATED_DIR}")
target_link_libraries(winsvc_core PUBLIC winsvc_build_options)

# ---------------------------------------------------------------------------
# Event Log message table: mc.exe (Windows SDK, next to rc.exe) compiles
# messages.mc into messages.h (IDs) + messages.rc/MSG00409.bin (resource).
# ---------------------------------------------------------------------------
set(_mc_hints "")
cmake_host_system_information(RESULT _kits_root QUERY WINDOWS_REGISTRY
    "HKLM/SOFTWARE/Microsoft/Windows Kits/Installed Roots" VALUE "KitsRoot10")
if(_kits_root AND CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION)
    list(APPEND _mc_hints "${_kits_root}/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64")
endif()
if(CMAKE_RC_COMPILER)   # Ninja/NMake generators give a full path to rc.exe
    get_filename_component(_rc_dir "${CMAKE_RC_COMPILER}" DIRECTORY)
    list(APPEND _mc_hints "${_rc_dir}")
endif()
find_program(WINSVC_MC_COMPILER NAMES mc HINTS ${_mc_hints} REQUIRED)
message(STATUS "Message compiler: ${WINSVC_MC_COMPILER}")
set(_mc_outputs
    "${WINSVC_GENERATED_DIR}/messages.h"
    "${WINSVC_GENERATED_DIR}/messages.rc"
    "${WINSVC_GENERATED_DIR}/MSG00409.bin")
add_custom_command(
    OUTPUT ${_mc_outputs}
    COMMAND "${WINSVC_MC_COMPILER}" -h "${WINSVC_GENERATED_DIR}" -r "${WINSVC_GENERATED_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/res/messages.mc"
    DEPENDS src/res/messages.mc
    COMMENT "Compiling Event Log message table (mc.exe)"
    VERBATIM)
add_custom_target(winsvc_messages DEPENDS ${_mc_outputs})

# ---------------------------------------------------------------------------
# winsvc_runtime: everything that talks to Windows (SCM, Event Log, files,
# threads). Kept as a library so the unit tests can exercise it too.
# ---------------------------------------------------------------------------
add_library(winsvc_runtime STATIC
    src/win/win_util.cpp
    src/win/file_logger.cpp
    src/win/logger.cpp
    src/win/event_log.cpp
    src/win/service_manager.cpp
    src/app/worker.cpp
    src/app/service_runner.cpp
    src/win/service_host.cpp)
target_link_libraries(winsvc_runtime PUBLIC winsvc_core advapi32 shell32 ole32)
add_dependencies(winsvc_runtime winsvc_messages)

# ---------------------------------------------------------------------------
# Service executable
# ---------------------------------------------------------------------------
add_executable(winsvc
    src/main.cpp
    src/res/version.rc)   # includes the generated messages.rc
add_dependencies(winsvc winsvc_messages)

# Visual Studio: F5 runs the service in console mode.
set_target_properties(winsvc PROPERTIES VS_DEBUGGER_COMMAND_ARGUMENTS "--console")
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT winsvc)
winsvc_copy_asan_runtime(winsvc)
target_link_libraries(winsvc PRIVATE winsvc_runtime)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(WINSVC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
