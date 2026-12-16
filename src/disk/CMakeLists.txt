set(winfsp_roots
    "${SGFSCRYPT_WINFSP_ROOT}"
    "$ENV{SGFSCRYPT_WINFSP_ROOT}"
    "[HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node\\WinFsp;InstallDir]"
    "[HKEY_LOCAL_MACHINE\\SOFTWARE\\WinFsp;InstallDir]"
    "C:/Program Files (x86)/WinFsp"
    "C:/Program Files/WinFsp")
find_path(WINFSP_INCLUDE_DIR winfsp/winfsp.h HINTS ${winfsp_roots} PATH_SUFFIXES inc REQUIRED)
find_library(WINFSP_LIBRARY winfsp-x64 HINTS ${winfsp_roots} PATH_SUFFIXES lib REQUIRED)

add_library(disk STATIC disk.cpp vhdx.cpp)
target_include_directories(disk PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_include_directories(disk SYSTEM PRIVATE "${WINFSP_INCLUDE_DIR}")
target_link_libraries(disk PUBLIC core PRIVATE "${WINFSP_LIBRARY}" advapi32 virtdisk delayimp)
target_link_options(disk INTERFACE /DELAYLOAD:winfsp-x64.dll)
