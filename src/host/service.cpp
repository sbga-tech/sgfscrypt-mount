#include "server.h"
#include "request.h"
#include "windows.h"
#include <ShlObj.h>
#include <iostream>
#include <mutex>

namespace host {
namespace {
constexpr wchar_t pipeName[] = LR"(\\.\pipe\sgfscrypt.mount.v1)";
constexpr wchar_t serviceName[] = L"SgFscryptMount";
constexpr DWORD idleTimeout = 30000;
Handle stop;
SERVICE_STATUS_HANDLE registration = nullptr;
std::mutex statusLock;

void report(DWORD state, DWORD error = ERROR_SUCCESS) {
    std::lock_guard guard(statusLock);
    if (state == SERVICE_RUNNING && WaitForSingleObject(stop.get(), 0) == WAIT_OBJECT_0) return;
    SERVICE_STATUS status{};
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = state;
    status.dwWin32ExitCode = error;
    if (state == SERVICE_RUNNING) status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    if (state == SERVICE_STOP_PENDING || state == SERVICE_START_PENDING) {
        status.dwCheckPoint = 1;
        status.dwWaitHint = 30000;
    }
    SetServiceStatus(registration, &status);
}

DWORD WINAPI control(DWORD code, DWORD, void*, void*) {
    if (code == SERVICE_CONTROL_STOP || code == SERVICE_CONTROL_SHUTDOWN) {
        report(SERVICE_STOP_PENDING);
        SetEvent(stop.get());
        return ERROR_SUCCESS;
    }
    return code == SERVICE_CONTROL_INTERROGATE ? ERROR_SUCCESS : ERROR_CALL_NOT_IMPLEMENTED;
}

void WINAPI service_main(DWORD, wchar_t**) {
    registration = RegisterServiceCtrlHandlerExW(serviceName, control, nullptr);
    if (!registration) return;
    report(SERVICE_START_PENDING);
    try {
        serve(pipeName, stop.get(), INFINITE, [] { report(SERVICE_RUNNING); });
        report(SERVICE_STOPPED);
    } catch (const std::system_error& e) {
        report(SERVICE_STOPPED, e.code().value());
    } catch (const std::exception&) {
        report(SERVICE_STOPPED, ERROR_GEN_FAILURE);
    }
}

using Service = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;

Service install(SC_HANDLE manager) {
    PWSTR folder = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DONT_VERIFY, nullptr, &folder)))
        throw std::runtime_error("Cannot locate Program Files");
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owned(folder, CoTaskMemFree);
    const auto path = std::filesystem::canonical(executable());
    const auto root = std::filesystem::canonical(folder).wstring() + L"\\";
    if (_wcsnicmp(path.c_str(), root.c_str(), root.size()))
        throw std::runtime_error("Install from a protected folder under Program Files");
    const auto command = L"\"" + path.wstring() + L"\" service";
    Service service(CreateServiceW(manager, serviceName, L"sgfscrypt Mount Service", SERVICE_START | DELETE,
        SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, command.c_str(), nullptr,
        nullptr, nullptr, nullptr, nullptr), CloseServiceHandle);
    if (!service) fail("Cannot install mount service");
    return service;
}

BOOL WINAPI console_control(DWORD code) {
    if (code != CTRL_C_EVENT && code != CTRL_BREAK_EVENT && code != CTRL_CLOSE_EVENT) return FALSE;
    SetEvent(stop.get());
    return TRUE;
}
}

int run(std::wstring_view command) {
    stop = handle(CreateEventW(nullptr, TRUE, FALSE, nullptr), "Cannot create shutdown event");
    if (command == L"service") {
        SERVICE_TABLE_ENTRYW table[] = {{const_cast<wchar_t*>(serviceName), service_main}, {nullptr, nullptr}};
        if (!StartServiceCtrlDispatcherW(table)) fail("Service dispatcher");
        return 0;
    }
    if (command != L"run" && command != L"install" && command != L"uninstall") throw std::invalid_argument("Unknown host operation");
    if (!IsUserAnAdmin()) throw std::runtime_error("Mounting disks requires administrator rights");
    const DWORD access = command == L"install" ? SC_MANAGER_CREATE_SERVICE : SC_MANAGER_CONNECT;
    Service manager(OpenSCManagerW(nullptr, nullptr, access), CloseServiceHandle);
    if (!manager) fail("Cannot access Windows services");
    if (command == L"uninstall") {
        Service service(OpenServiceW(manager.get(), serviceName, SERVICE_STOP | DELETE), CloseServiceHandle);
        if (!service) fail("Cannot open mount service");
        SERVICE_STATUS status{};
        if (!ControlService(service.get(), SERVICE_CONTROL_STOP, &status) && GetLastError() != ERROR_SERVICE_NOT_ACTIVE)
            fail("Cannot stop mount service");
        if (!DeleteService(service.get())) fail("Cannot remove mount service");
        return 0;
    }
    Service service = command == L"install" ? install(manager.get()) :
        Service(OpenServiceW(manager.get(), serviceName, SERVICE_START), CloseServiceHandle);
    if (service) {
        if (!StartServiceW(service.get(), 0, nullptr)) {
            const auto error = GetLastError();
            if (error != ERROR_SERVICE_ALREADY_RUNNING) {
                if (command == L"install") (void)DeleteService(service.get());
                fail("Cannot start mount service", error);
            }
        }
        return 0;
    }
    if (GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) fail("Cannot open mount service");
    SetConsoleCtrlHandler(console_control, TRUE);
    serve(pipeName, stop.get(), idleTimeout, nullptr);
    return 0;
}
}
