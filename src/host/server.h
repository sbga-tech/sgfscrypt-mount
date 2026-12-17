#pragma once

#include <Windows.h>
#include <string_view>

namespace host {
enum class HostMode { OnDemand, Manual, Installed };

class Lifetime {
    static constexpr DWORD idleTimeout = 30000;
    HostMode mode_;
    ULONGLONG idleSince_;
public:
    Lifetime(HostMode mode, ULONGLONG now) : mode_(mode), idleSince_(now) {}
    HostMode mode() const { return mode_; }
    void keep_running() {
        if (mode_ == HostMode::OnDemand) mode_ = HostMode::Manual;
    }
    void last_unmounted(ULONGLONG now) { idleSince_ = now; }
    DWORD wait_time(bool empty, ULONGLONG now) const {
        if (!empty || mode_ != HostMode::OnDemand) return INFINITE;
        const auto elapsed = now - idleSince_;
        return elapsed >= idleTimeout ? 0 : idleTimeout - static_cast<DWORD>(elapsed);
    }
};

void serve(const wchar_t* name, HANDLE stop, HostMode mode, void (*ready)());
int run(std::wstring_view command);
}
