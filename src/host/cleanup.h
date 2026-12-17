#pragma once

#include "windows.h"
#include <string>

namespace host {
class Cleanup {
    Handle pipe_;
    size_t count_ = 0;
    void send(const std::string& message);
public:
    void watch(const std::wstring& link, const std::wstring& volume, bool created, HANDLE directory);
    void forget(const std::wstring& link) noexcept;
};

int cleanup_after_exit();
DWORD remove_mount(const std::wstring& link, const std::wstring& volume) noexcept;
}
