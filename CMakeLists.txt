cmake_minimum_required(VERSION 3.22)
project(sgfscrypt-mount LANGUAGES CXX)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Use the x64 Microsoft C++ toolchain")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
add_compile_options(/utf-8 /permissive- /W4 /EHsc /MP)
include_directories(src)

include(CTest)
option(SGFSCRYPT_MOUNTER "Build the Windows mount host" ON)

function(single_header name path url digest)
    set(root "${CMAKE_BINARY_DIR}/include")
    file(DOWNLOAD "${url}" "${root}/${path}" EXPECTED_HASH SHA256=${digest} TLS_VERIFY ON TIMEOUT 30)
    add_library(${name} INTERFACE)
    target_include_directories(${name} SYSTEM INTERFACE "${root}")
    add_library(${name}::${name} ALIAS ${name})
endfunction()

add_subdirectory(src/core)
if(BUILD_TESTING)
    single_header(doctest doctest/doctest.h
        https://raw.githubusercontent.com/doctest/doctest/v2.4.12/doctest/doctest.h
        94029a7d32da24a56249658147dbd2b33ff0b9ed665295cbbaf19aafff5b0ced)
    add_subdirectory(tests/core)
endif()
if(SGFSCRYPT_MOUNTER)
    add_library(gui_crt STATIC src/gui/static_crt.cpp)
    target_compile_options(gui_crt PRIVATE /Zl)
    single_header(nlohmann_json nlohmann/json.hpp
        https://raw.githubusercontent.com/nlohmann/json/v3.12.0/single_include/nlohmann/json.hpp
        aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63)
    add_subdirectory(src/disk)
    add_subdirectory(src/host)
    if(BUILD_TESTING)
        add_subdirectory(tests/host)
    endif()
endif()
