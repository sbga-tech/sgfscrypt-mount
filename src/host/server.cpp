#include "server.h"
#include "mounts.h"
#include <sddl.h>

namespace host {
namespace {
constexpr DWORD limit = 1u << 20;
constexpr DWORD transferTimeout = 10000;

Handle caller_token(HANDLE pipe, DWORD access) {
    if (!ImpersonateNamedPipeClient(pipe)) fail("Cannot identify caller");
    HANDLE raw = nullptr;
    const BOOL ok = OpenThreadToken(GetCurrentThread(), access, TRUE, &raw);
    const auto status = GetLastError();
    if (!RevertToSelf()) std::terminate();
    if (!ok) fail("Cannot open caller token", status);
    return Handle(raw);
}

void authorize_control(HANDLE pipe) {
    auto token = caller_token(pipe, TOKEN_QUERY);
    alignas(SID) BYTE admins[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(admins);
    BOOL allowed = FALSE;
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admins, &size) ||
        !CheckTokenMembership(token.get(), admins, &allowed)) fail("Cannot check administrator rights");
    if (!allowed) throw std::runtime_error("Managing the mount service requires administrator rights");
}

User identify(HANDLE pipe) {
    User caller{caller_token(pipe, TOKEN_QUERY | TOKEN_IMPERSONATE), {}};
    const auto raw = caller.token.get();
    SECURITY_IMPERSONATION_LEVEL level{};
    DWORD size = 0;
    if (!GetTokenInformation(raw, TokenImpersonationLevel, &level, sizeof(level), &size) || level < SecurityImpersonation)
        throw std::runtime_error("The client must allow impersonation for local file access");
    alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    if (!GetTokenInformation(raw, TokenUser, buffer, sizeof(buffer), &size)) fail("Cannot identify user");
    LPWSTR sid = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &sid)) fail("Cannot identify SID");
    std::unique_ptr<wchar_t, decltype(&LocalFree)> guard(sid, LocalFree);
    caller.sid = sid;
    return caller;
}

Handle listener(const wchar_t* name) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)", SDDL_REVISION_1, &descriptor, nullptr)) fail("Pipe permissions");
    std::unique_ptr<void, decltype(&LocalFree)> guard(descriptor, LocalFree);
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    return handle(CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, limit, limit, 0, &security), "Cannot start mount host");
}

struct Operation {
    HANDLE pipe;
    HANDLE stop;
    Handle event = handle(CreateEventW(nullptr, TRUE, FALSE, nullptr), "Pipe event");
    OVERLAPPED state{};
    DWORD bytes = 0;

    OVERLAPPED* start() {
        state = {};
        state.hEvent = event.get();
        bytes = 0;
        return &state;
    }

    DWORD wait(BOOL ok, DWORD timeout = transferTimeout) {
        if (ok) return ERROR_SUCCESS;
        DWORD status = GetLastError();
        if (status != ERROR_IO_PENDING) return status;
        HANDLE handles[] = {stop, event.get()};
        const DWORD result = WaitForMultipleObjects(2, handles, FALSE, timeout);
        if (result == WAIT_OBJECT_0 + 1) return GetOverlappedResult(pipe, &state, &bytes, FALSE) ? ERROR_SUCCESS : GetLastError();
        (void)CancelIoEx(pipe, &state);
        (void)GetOverlappedResult(pipe, &state, &bytes, TRUE);
        return result == WAIT_TIMEOUT ? ERROR_TIMEOUT : ERROR_OPERATION_ABORTED;
    }
};
}

void serve(const wchar_t* name, HANDLE stop, HostMode mode, void (*ready)()) {
    auto pipe = listener(name);
    Operation op{pipe.get(), stop};
    Mounts mounts;
    std::string buffer(limit, '\0');
    if (ready) ready();
    Lifetime lifetime(mode, GetTickCount64());
    bool stopping = false;
    while (!stopping && WaitForSingleObject(stop, 0) == WAIT_TIMEOUT) {
        const bool wasEmpty = mounts.empty();
        const DWORD timeout = lifetime.wait_time(wasEmpty, GetTickCount64());
        if (!timeout) break;
        auto status = op.wait(ConnectNamedPipe(pipe.get(), op.start()), timeout);
        if (status == ERROR_TIMEOUT || status == ERROR_OPERATION_ABORTED) break;
        if (status == ERROR_SUCCESS || status == ERROR_PIPE_CONNECTED) {
            status = op.wait(ReadFile(pipe.get(), buffer.data(), limit, &op.bytes, op.start()));
            if (status == ERROR_SUCCESS || status == ERROR_MORE_DATA) {
                Json response;
                try {
                    if (status == ERROR_MORE_DATA) throw std::invalid_argument("Request exceeds 1 MiB");
                    auto request = Json::parse(buffer.begin(), buffer.begin() + op.bytes);
                    const auto& command = request.at("command");
                    if (command == "stop" || command == "keepRunning") {
                        authorize_control(pipe.get());
                        if (command == "stop") {
                            if (!mounts.empty()) throw std::runtime_error("Unmount all images before stopping the service");
                            stopping = true;
                        } else {
                            lifetime.keep_running();
                        }
                        response = {{"ok", true}};
                    } else {
                        response = mounts.dispatch(request, identify(pipe.get()));
                        if (command == "list") {
                            response["canStop"] = mounts.empty();
                            switch (lifetime.mode()) {
                            case HostMode::OnDemand: response["hostMode"] = "onDemand"; break;
                            case HostMode::Manual: response["hostMode"] = "manual"; break;
                            case HostMode::Installed: response["hostMode"] = "installed"; break;
                            }
                        }
                    }
                } catch (const std::exception& e) {
                    response = failure(e);
                }
                auto reply = response.dump(-1, ' ', false, Json::error_handler_t::replace);
                if (reply.size() > limit) reply = R"({"ok":false,"error":"Reply exceeds 1 MiB"})";
                if (op.wait(WriteFile(pipe.get(), reply.data(), static_cast<DWORD>(reply.size()), &op.bytes, op.start())) == ERROR_SUCCESS) {
                    char eof;
                    (void)op.wait(ReadFile(pipe.get(), &eof, 1, &op.bytes, op.start()));
                }
            }
        } else if (status != ERROR_NO_DATA && status != ERROR_BROKEN_PIPE && status != ERROR_PIPE_NOT_CONNECTED) {
            fail("Cannot accept connection", status);
        }
        (void)DisconnectNamedPipe(pipe.get());
        if (!wasEmpty && mounts.empty()) lifetime.last_unmounted(GetTickCount64());
    }
}
}
