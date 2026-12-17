#include "cleanup.h"
#include "request.h"
#include <iostream>
#include <map>

namespace host {
namespace {
Handle monitor() {
    HANDLE input = nullptr, output = nullptr;
    if (!CreatePipe(&input, &output, nullptr, 0)) fail("Cannot create mount cleanup pipe");
    Handle read(input), write(output);
    if (!SetHandleInformation(input, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) fail("Cannot share cleanup pipe");
    SIZE_T size = 0;
    (void)InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<BYTE> storage(size);
    auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) fail("Cannot prepare cleanup process");
    std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>, decltype(&DeleteProcThreadAttributeList)>
        guard(attributes, DeleteProcThreadAttributeList);
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &input, sizeof(input), nullptr, nullptr))
        fail("Cannot pass cleanup pipe");
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input;
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION process{};
    const auto host = executable().parent_path() / L"sgfscrypthost.exe";
    auto command = L"\"" + host.wstring() + L"\" cleanup";
    if (!CreateProcessW(host.c_str(), command.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
        nullptr, nullptr, &startup.StartupInfo, &process)) fail("Cannot start mount cleanup");
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return write;
}

uint64_t identity(HANDLE folder) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(folder, &info)) fail("Cannot identify mount folder");
    return (static_cast<uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
}
}

DWORD remove_mount(const std::wstring& link, const std::wstring& volume) noexcept {
    wchar_t current[MAX_PATH]{};
    if (!GetVolumeNameForVolumeMountPointW(link.c_str(), current, MAX_PATH)) {
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND || error == ERROR_NOT_A_REPARSE_POINT) return ERROR_SUCCESS;
        return error;
    }
    if (_wcsicmp(current, volume.c_str())) return ERROR_SUCCESS;
    return DeleteVolumeMountPointW(link.c_str()) ? ERROR_SUCCESS : GetLastError();
}

void Cleanup::send(const std::string& message) {
    DWORD sent = 0;
    if (!WriteFile(pipe_.get(), message.data(), static_cast<DWORD>(message.size()), &sent, nullptr)) fail("Mount cleanup unavailable");
}

void Cleanup::watch(const std::wstring& link, const std::wstring& volume, bool created, HANDLE directory) {
    if (!pipe_) pipe_ = monitor();
    send(Json::array({text(link), text(volume), created, identity(directory)}).dump() + "\n");
    ++count_;
}

void Cleanup::forget(const std::wstring& link) noexcept {
    if (!--count_) {
        pipe_.reset();
        return;
    }
    try {
        send(Json(text(link)).dump() + "\n");
    } catch (const std::exception&) {
        return;
    }
}

int cleanup_after_exit() {
    if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE) return 1;
    struct Record { std::wstring volume; bool created; uint64_t id; };
    std::map<std::wstring, Record> active;
    std::string line;
    while (std::getline(std::cin, line)) {
        auto message = Json::parse(line, nullptr, false);
        if (message.is_discarded()) break;
        if (message.is_string()) active.erase(path_of(message.get<std::string>()).wstring());
        else active[path_of(message.at(0).get<std::string>()).wstring()] = {
            path_of(message.at(1).get<std::string>()).wstring(), message.at(2).get<bool>(), message.at(3).get<uint64_t>()};
    }
    for (const auto& [link, record] : active) {
        auto path = link.substr(0, link.size() - 1);
        HANDLE raw = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (raw == INVALID_HANDLE_VALUE) continue;
        Handle folder(raw);
        wchar_t current[MAX_PATH]{};
        if (identity(raw) != record.id || !GetVolumeNameForVolumeMountPointW(link.c_str(), current, MAX_PATH) ||
            _wcsicmp(current, record.volume.c_str())) continue;
        if (DeleteVolumeMountPointW(link.c_str()) && record.created) {
            folder.reset();
            (void)RemoveDirectoryW(path.c_str());
        }
    }
    return 0;
}
}
