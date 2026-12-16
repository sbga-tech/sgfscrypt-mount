add_executable(mount_tests ../core/main.cpp mount_tests.cpp)
target_link_libraries(mount_tests PRIVATE mounts core_fixture doctest::doctest)
add_test(NAME mount_tests COMMAND mount_tests)
