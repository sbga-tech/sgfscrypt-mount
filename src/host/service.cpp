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
        serve(pipeName, stop.get(), HostMode::Installed, [] { report(SERVICE_RUNNING); });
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

int control_host(bool stopRequested) {
    if (!WaitNamedPipeW(pipeName, 5000)) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return stopRequested ? 0 : ERROR_SERVICE_NOT_ACTIVE;
        fail("Cannot contact the mount service");
    }
    auto pipe = handle(CreateFileW(pipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
        SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr), "Cannot open the mount service pipe");
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(pipe.get(), &mode, nullptr, nullptr)) fail("Cannot set pipe mode");
    auto request = Json{{"command", stopRequested ? "stop" : "keepRunning"}}.dump();
    char reply[1024];
    DWORD length = 0;
    if (!TransactNamedPipe(pipe.get(), request.data(), static_cast<DWORD>(request.size()), reply, sizeof(reply), &length, nullptr))
        fail("Cannot control the mount service");
    const auto response = Json::parse(reply, reply + length);
    if (!response.at("ok").get<bool>()) {
        std::cerr << response.at("error").get<std::string>() << '\n';
        return stopRequested ? ERROR_BUSY : ERROR_GEN_FAILURE;
    }
    return 0;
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
    if (command != L"run" && command != L"start" && command != L"keep" && command != L"stop" &&
        command != L"install" && command != L"uninstall")
        throw std::invalid_argument("Unknown host operation");
    if (!IsUserAnAdmin()) throw std::runtime_error("Managing the mount service requires administrator rights");
    if (command == L"stop" || command == L"keep") return control_host(command == L"stop");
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
    serve(pipeName, stop.get(), command == L"start" ? HostMode::Manual : HostMode::OnDemand, nullptr);
    return 0;
}
}
