# Unit tests (GoogleTest from vcpkg, manifest feature "tests").
find_package(GTest CONFIG REQUIRED)

add_executable(winsvc_tests
    unit/test_cli.cpp)

target_link_libraries(winsvc_tests PRIVATE
    winsvc_core
    winsvc_build_options
    GTest::gtest
    GTest::gtest_main)

include(GoogleTest)
# PRE_TEST: discover test names when ctest runs, not at build time. Keeps the
# build working even if the test binary cannot run on the build machine.
gtest_discover_tests(winsvc_tests DISCOVERY_MODE PRE_TEST)
