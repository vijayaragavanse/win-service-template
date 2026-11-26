# x64, static libraries, static CRT, pinned to the VS 2022 (v143) toolset.
#
# Why pin? vcpkg builds dependencies with the *newest* Visual Studio it finds.
# If a newer VS (e.g. 2026 Build Tools) is installed next to VS 2022, GoogleTest
# gets compiled against a newer STL and the test link fails with unresolved
# STL helpers such as __std_rotate. Pinning keeps vcpkg and CMake on one toolset.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_PLATFORM_TOOLSET v143)
