add_library(core STATIC
    image.cpp
    format.cpp
    cipher.cpp)
target_include_directories(core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(core PUBLIC cxx_std_20)
target_link_libraries(core PUBLIC bcrypt)
