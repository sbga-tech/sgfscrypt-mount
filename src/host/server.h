#pragma once

#include <Windows.h>
#include <string_view>

namespace host {
void serve(const wchar_t* name, HANDLE stop, DWORD idle, void (*ready)());
int run(std::wstring_view command);
}
