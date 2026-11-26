# Unit tests (GoogleTest from vcpkg, manifest feature "tests").
find_package(GTest CONFIG REQUIRED)

add_executable(winsvc_tests
    unit/test_cli.cpp
    unit/test_log_rotation.cpp
    unit/test_unique_handle.cpp
    unit/test_file_logger.cpp
    unit/test_pending_wait.cpp
    unit/test_service_names.cpp
    unit/test_status_tracker.cpp
    unit/test_control_queue_and_stop_policy.cpp
    unit/test_worker.cpp
    unit/test_service_runner.cpp)

target_link_libraries(winsvc_tests PRIVATE
    winsvc_runtime
    winsvc_build_options
    GTest::gtest
    GTest::gtest_main)

winsvc_copy_asan_runtime(winsvc_tests)

include(GoogleTest)
# PRE_TEST: discover test names when ctest runs, not at build time. Keeps the
# build working even if the test binary cannot run on the build machine.
gtest_discover_tests(winsvc_tests DISCOVERY_MODE PRE_TEST)
