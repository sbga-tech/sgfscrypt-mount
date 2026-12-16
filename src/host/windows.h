#pragma once

#include <Windows.h>
#include <exception>
#include <memory>
#include <string>
#include <system_error>

namespace host {
[[noreturn]] inline void fail(const char* operation, DWORD status = GetLastError()) {
    throw std::system_error(static_cast<int>(status), std::system_category(), operation);
}

struct Close {
    void operator()(HANDLE value) const { CloseHandle(value); }
};
using Handle = std::unique_ptr<void, Close>;

inline Handle handle(HANDLE value, const char* operation) {
    if (!value || value == INVALID_HANDLE_VALUE) fail(operation);
    return Handle(value);
}

class AsUser {
    HANDLE token_;
public:
    explicit AsUser(HANDLE token) : token_(token) {
        if (token && !SetThreadToken(nullptr, token)) fail("Cannot access files as the caller");
    }
    ~AsUser() {
        if (token_ && !RevertToSelf()) std::terminate();
    }
    AsUser(const AsUser&) = delete;
    AsUser& operator=(const AsUser&) = delete;
};

struct User {
    Handle token;
    std::wstring sid;
};
}
