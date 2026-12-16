add_library(core_fixture STATIC fixture/fixture.cpp)
target_include_directories(core_fixture PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(core_fixture PUBLIC core bcrypt)

add_executable(core_tests main.cpp crypto_tests.cpp image_tests.cpp)
target_link_libraries(core_tests PRIVATE core core_fixture doctest::doctest)
add_test(NAME core_tests COMMAND core_tests)
