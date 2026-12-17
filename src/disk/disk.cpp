#include "disk.h"
#include "vhdx.h"

#include "../core/image.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

#include <sddl.h>
#include <virtdisk.h>
#include <winioctl.h>
#include <winternl.h>
typedef NTSTATUS* PNTSTATUS;
#include <winfsp/winfsp.h>

namespace sgfscrypt {

namespace {

constexpr wchar_t kFileName[] = L"disk.vhdx";
constexpr wchar_t kWinFspFileName[] = L"\\disk.vhdx";
constexpr wchar_t kSecuritySddl[] = L"O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FRFX;;;WD)";
constexpr wchar_t kPhysicalDrive[] = L"PhysicalDrive";
constexpr UINT32 kImmutableTimeout = INFINITE;
constexpr auto kVolumeWait = std::chrono::seconds(10);
constexpr auto kVolumePoll = std::chrono::milliseconds(100);

struct Context {
    bool directory;
};

constexpr Context kRootContext{true};
constexpr Context kFileContext{false};

struct VolumeContext {
    const Vhdx* vhdx = nullptr;
    FSP_FILE_SYSTEM* fileSystem = nullptr;
    PSECURITY_DESCRIPTOR security = nullptr;
    HANDLE attached = nullptr;
    std::wstring volume;
    bool started = false;
};

VolumeContext* get_context(FSP_FILE_SYSTEM* fileSystem) {
    return static_cast<VolumeContext*>(fileSystem->UserContext);
}

bool is_root(const wchar_t* name) {
    return name && wcscmp(name, L"\\") == 0;
}

bool is_file(const wchar_t* name) {
    return name && _wcsicmp(name, kWinFspFileName) == 0;
}

void fill_info(const Vhdx& vhdx, bool directory, FSP_FSCTL_FILE_INFO* info) {
    std::memset(info, 0, sizeof(*info));
    info->FileAttributes = directory
        ? FILE_ATTRIBUTE_DIRECTORY
        : FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
    info->FileSize = directory ? 0 : vhdx.size();
    info->AllocationSize = (info->FileSize + 4095) & ~static_cast<uint64_t>(4095);
    info->IndexNumber = directory ? 1 : 2;
    info->HardLinks = 1;
}

NTSTATUS copy_security(const VolumeContext& context, PSECURITY_DESCRIPTOR descriptor, SIZE_T* size) {
    if (size == nullptr) {
        return STATUS_INVALID_PARAMETER;
    }
    const SIZE_T required = GetSecurityDescriptorLength(context.security);
    if (descriptor == nullptr || *size < required) {
        *size = required;
        return STATUS_BUFFER_OVERFLOW;
    }
    std::memcpy(descriptor, context.security, required);
    *size = required;
    return STATUS_SUCCESS;
}

NTSTATUS copy_dir_info(const wchar_t* name, const FSP_FSCTL_FILE_INFO& fileInfo, FSP_FSCTL_DIR_INFO* info) {
    const size_t length = wcslen(name);
    if (length == 0 || length >= MAX_PATH || info == nullptr) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    const auto nameBytes = static_cast<UINT16>(length * sizeof(wchar_t));
    std::memset(info, 0, FIELD_OFFSET(FSP_FSCTL_DIR_INFO, FileNameBuf));
    info->FileInfo = fileInfo;
    info->Size = static_cast<UINT16>(FIELD_OFFSET(FSP_FSCTL_DIR_INFO, FileNameBuf) + nameBytes);
    std::memcpy(info->FileNameBuf, name, nameBytes);
    return STATUS_SUCCESS;
}

NTSTATUS get_volume_info(FSP_FILE_SYSTEM* fileSystem, FSP_FSCTL_VOLUME_INFO* info) {
    auto* context = get_context(fileSystem);
    std::memset(info, 0, sizeof(*info));
    info->TotalSize = context->vhdx->size();
    info->FreeSize = 0;
    constexpr wchar_t label[] = L"sgfscrypt";
    info->VolumeLabelLength = static_cast<UINT16>((std::size(label) - 1) * sizeof(wchar_t));
    std::memcpy(info->VolumeLabel, label, info->VolumeLabelLength);
    return STATUS_SUCCESS;
}

NTSTATUS set_volume_label(FSP_FILE_SYSTEM*, PWSTR, FSP_FSCTL_VOLUME_INFO*) {
    return STATUS_MEDIA_WRITE_PROTECTED;
}

NTSTATUS get_security_by_name(
    FSP_FILE_SYSTEM* fileSystem,
    PWSTR fileName,
    PUINT32 attributes,
    PSECURITY_DESCRIPTOR descriptor,
    SIZE_T* descriptorSize) {
    auto* context = get_context(fileSystem);
    const bool root = is_root(fileName);
    if (!root && !is_file(fileName)) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    if (attributes != nullptr) {
        *attributes = root
            ? FILE_ATTRIBUTE_DIRECTORY
            : FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
    }
    if (descriptorSize != nullptr) {
        return copy_security(*context, descriptor, descriptorSize);
    }
    return STATUS_SUCCESS;
}

NTSTATUS create(
    FSP_FILE_SYSTEM*, PWSTR, UINT32, UINT32, UINT32,
    PSECURITY_DESCRIPTOR, UINT64, PVOID*, FSP_FSCTL_FILE_INFO*) {
    return STATUS_MEDIA_WRITE_PROTECTED;
}

NTSTATUS open(
    FSP_FILE_SYSTEM* fileSystem,
    PWSTR fileName,
    UINT32,
    UINT32,
    PVOID* fileContext,
    FSP_FSCTL_FILE_INFO* fileInfo) {
    auto* context = get_context(fileSystem);
    const bool root = is_root(fileName);
    if (!root && !is_file(fileName)) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    if (fileContext == nullptr || fileInfo == nullptr) {
        return STATUS_INVALID_PARAMETER;
    }
    *fileContext = const_cast<Context*>(root ? &kRootContext : &kFileContext);
    fill_info(*context->vhdx, root, fileInfo);
    return STATUS_SUCCESS;
}

NTSTATUS overwrite(
    FSP_FILE_SYSTEM*, PVOID, UINT32, BOOLEAN, UINT64, FSP_FSCTL_FILE_INFO*) {
    return STATUS_MEDIA_WRITE_PROTECTED;
}

NTSTATUS read_file(
    FSP_FILE_SYSTEM* fileSystem,
    PVOID fileContext,
    PVOID buffer,
    UINT64 offset,
    ULONG length,
    PULONG bytesTransferred) {
    auto* context = static_cast<Context*>(fileContext);
    if (context == nullptr || bytesTransferred == nullptr) {
        return STATUS_INVALID_PARAMETER;
    }
    *bytesTransferred = 0;
    if (context->directory) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    if (length > 0 && buffer == nullptr) {
        return STATUS_INVALID_PARAMETER;
    }
    const auto* volume = get_context(fileSystem);
    const uint64_t fileSize = volume->vhdx->size();
    if (offset >= fileSize) {
        return STATUS_END_OF_FILE;
    }
    const auto available = static_cast<ULONG>(std::min<uint64_t>(length, fileSize - offset));
    if (available == 0) {
        return STATUS_SUCCESS;
    }
    try {
        if (!volume->vhdx->read(offset, buffer, available)) return STATUS_UNEXPECTED_IO_ERROR;
    } catch (const std::exception&) {
        return STATUS_UNEXPECTED_IO_ERROR;
    }
    *bytesTransferred = available;
    return STATUS_SUCCESS;
}

NTSTATUS write_file(
    FSP_FILE_SYSTEM*, PVOID, PVOID, UINT64, ULONG,
    BOOLEAN, BOOLEAN, PULONG bytesTransferred, FSP_FSCTL_FILE_INFO*) {
    if (bytesTransferred != nullptr) {
        *bytesTransferred = 0;
    }
    return STATUS_MEDIA_WRITE_PROTECTED;
}

NTSTATUS flush_file(FSP_FILE_SYSTEM* fileSystem, PVOID fileContext, FSP_FSCTL_FILE_INFO* fileInfo) {
    auto* context = static_cast<Context*>(fileContext);
    if (context == nullptr) {
        return STATUS_INVALID_PARAMETER;
    }
    auto* volume = get_context(fileSystem);
    if (fileInfo != nullptr) {
        fill_info(*volume->vhdx, context->directory, fileInfo);
    }
    return STATUS_SUCCESS;
}

NTSTATUS get_file_info(FSP_FILE_SYSTEM* fileSystem, PVOID fileContext, FSP_FSCTL_FILE_INFO* fileInfo) {
    auto* context = static_cast<Context*>(fileContext);
    if (context == nullptr || fileInfo == nullptr) {
        return STATUS_INVALID_PARAMETER;
    }
    fill_info(*get_context(fileSystem)->vhdx, context->directory, fileInfo);
    return STATUS_SUCCESS;
}

NTSTATUS set_basic_info(
    FSP_FILE_SYSTEM*, PVOID, UINT32, UINT64, UINT64, UINT64, UINT64, FSP_FSCTL_FILE_INFO*) {
    return STATUS_MEDIA_WRITE_PROTECTED;
}

NTSTATUS set_file_size(
    FSP_FILE_SYSTEM*, PVOID, UINT64, BOOLEAN, FSP_FSCTL_FILE_INFO*) {
    return STATUS_MEDIA_WRITE_PROTECTED;
}

NTSTATUS can_delete(FSP_FILE_SYSTEM*, PVOID, PWSTR) {
    return STATUS_MEDIA_WRITE_PROTECTED;
}

NTSTATUS rename_file(FSP_FILE_SYSTEM*, PVOID, PWSTR, PWSTR, BOOLEAN) {
    return STATUS_MEDIA_WRITE_PROTECTED;
}

NTSTATUS get_security(
    FSP_FILE_SYSTEM* fileSystem,
    PVOID fileContext,
    PSECURITY_DESCRIPTOR descriptor,
    SIZE_T* descriptorSize) {
    if (fileContext == nullptr || descriptorSize == nullptr) {
        return STATUS_INVALID_PARAMETER;
    }
    return copy_security(*get_context(fileSystem), descriptor, descriptorSize);
}

NTSTATUS set_security(
    FSP_FILE_SYSTEM*, PVOID, SECURITY_INFORMATION, PSECURITY_DESCRIPTOR) {
    return STATUS_MEDIA_WRITE_PROTECTED;
}

NTSTATUS read_directory(
    FSP_FILE_SYSTEM* fileSystem,
    PVOID fileContext,
    PWSTR,
    PWSTR marker,
    PVOID buffer,
    ULONG length,
    PULONG bytesTransferred) {
    auto* context = static_cast<Context*>(fileContext);
    if (context == nullptr || bytesTransferred == nullptr) {
        return STATUS_INVALID_PARAMETER;
    }
    *bytesTransferred = 0;
    if (!context->directory) {
        return STATUS_NOT_A_DIRECTORY;
    }
    auto* volume = get_context(fileSystem);
    FSP_FSCTL_FILE_INFO dirInfo = {};
    fill_info(*volume->vhdx, true, &dirInfo);
    FSP_FSCTL_FILE_INFO fileInfo = {};
    fill_info(*volume->vhdx, false, &fileInfo);
    struct Entry {
        const wchar_t* name;
        const FSP_FSCTL_FILE_INFO* info;
    };
    const Entry entries[] = {
        {L".", &dirInfo},
        {L"..", &dirInfo},
        {kFileName, &fileInfo},
    };
    alignas(FSP_FSCTL_DIR_INFO)
        uint8_t storage[FIELD_OFFSET(FSP_FSCTL_DIR_INFO, FileNameBuf) + MAX_PATH * sizeof(wchar_t)] = {};
    auto* dir = reinterpret_cast<FSP_FSCTL_DIR_INFO*>(storage);
    for (const auto& entry : entries) {
        if (marker != nullptr && marker[0] != L'\0' && _wcsicmp(entry.name, marker) <= 0) {
            continue;
        }
        const NTSTATUS status = copy_dir_info(entry.name, *entry.info, dir);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (!FspFileSystemAddDirInfo(dir, buffer, length, bytesTransferred)) {
            return STATUS_SUCCESS;
        }
    }
    FspFileSystemAddDirInfo(nullptr, buffer, length, bytesTransferred);
    return STATUS_SUCCESS;
}

NTSTATUS get_dir_info_by_name(
    FSP_FILE_SYSTEM* fileSystem,
    PVOID fileContext,
    PWSTR fileName,
    FSP_FSCTL_DIR_INFO* dirInfo) {
    auto* context = static_cast<Context*>(fileContext);
    if (context == nullptr || fileName == nullptr || dirInfo == nullptr) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!context->directory) {
        return STATUS_NOT_A_DIRECTORY;
    }
    if (wcspbrk(fileName, L"\\/:*?") != nullptr) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    auto* volume = get_context(fileSystem);
    if (wcscmp(fileName, L".") == 0 || wcscmp(fileName, L"..") == 0) {
        FSP_FSCTL_FILE_INFO dirInfoValue = {};
        fill_info(*volume->vhdx, true, &dirInfoValue);
        return copy_dir_info(fileName, dirInfoValue, dirInfo);
    }
    if (_wcsicmp(fileName, kFileName) == 0) {
        FSP_FSCTL_FILE_INFO fileInfo = {};
        fill_info(*volume->vhdx, false, &fileInfo);
        return copy_dir_info(kFileName, fileInfo, dirInfo);
    }
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS get_stream_info(
    FSP_FILE_SYSTEM* fileSystem,
    PVOID fileContext,
    PVOID buffer,
    ULONG length,
    PULONG bytesTransferred) {
    auto* context = static_cast<Context*>(fileContext);
    if (context == nullptr || bytesTransferred == nullptr) {
        return STATUS_INVALID_PARAMETER;
    }
    if (context->directory) {
        FspFileSystemAddStreamInfo(nullptr, buffer, length, bytesTransferred);
        return STATUS_SUCCESS;
    }
    FSP_FSCTL_FILE_INFO fileInfo = {};
    fill_info(*get_context(fileSystem)->vhdx, false, &fileInfo);
    alignas(FSP_FSCTL_STREAM_INFO)
        uint8_t storage[sizeof(FSP_FSCTL_STREAM_INFO)] = {};
    auto* stream = reinterpret_cast<FSP_FSCTL_STREAM_INFO*>(storage);
    stream->Size = sizeof(FSP_FSCTL_STREAM_INFO);
    stream->StreamSize = fileInfo.FileSize;
    stream->StreamAllocationSize = fileInfo.AllocationSize;
    FspFileSystemAddStreamInfo(stream, buffer, length, bytesTransferred);
    FspFileSystemAddStreamInfo(nullptr, buffer, length, bytesTransferred);
    return STATUS_SUCCESS;
}

NTSTATUS write_protected_delete(FSP_FILE_SYSTEM*, PVOID, PWSTR, BOOLEAN) {
    return STATUS_MEDIA_WRITE_PROTECTED;
}

FSP_FILE_SYSTEM_INTERFACE kInterface = {
    get_volume_info,
    set_volume_label,
    get_security_by_name,
    create,
    open,
    overwrite,
    nullptr,
    nullptr,
    read_file,
    write_file,
    flush_file,
    get_file_info,
    set_basic_info,
    set_file_size,
    can_delete,
    rename_file,
    get_security,
    set_security,
    read_directory,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    get_stream_info,
    get_dir_info_by_name,
    nullptr,
    write_protected_delete,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

std::wstring find_volume_on_disk(DWORD diskNumber) {
    wchar_t volume[MAX_PATH] = {};
    HANDLE find = FindFirstVolumeW(volume, static_cast<DWORD>(std::size(volume)));
    if (find == INVALID_HANDLE_VALUE) {
        return {};
    }
    std::wstring found;
    do {
        std::wstring device(volume);
        if (!device.empty() && device.back() == L'\\') {
            device.pop_back();
        }
        HANDLE handle = CreateFileW(
            device.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            continue;
        }
        struct Extents {
            VOLUME_DISK_EXTENTS value;
            DISK_EXTENT extra[63];
        } buffer = {};
        DWORD bytes = 0;
        if (DeviceIoControl(
                handle,
                IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                nullptr,
                0,
                &buffer,
                sizeof(buffer),
                &bytes,
                nullptr) &&
            buffer.value.NumberOfDiskExtents > 0 &&
            buffer.value.NumberOfDiskExtents <= 64) {
            bool matches = true;
            for (DWORD index = 0; index < buffer.value.NumberOfDiskExtents; ++index) {
                if (buffer.value.Extents[index].DiskNumber != diskNumber) {
                    matches = false;
                    break;
                }
            }
            if (matches) {
                found = volume;
            }
        }
        CloseHandle(handle);
    } while (found.empty() && FindNextVolumeW(find, volume, static_cast<DWORD>(std::size(volume))));
    FindVolumeClose(find);
    return found;
}

DWORD disk_number_for(const HANDLE attachedVhd) {
    wchar_t physical[MAX_PATH] = {};
    ULONG physicalSize = static_cast<ULONG>(sizeof(physical));
    const DWORD status = GetVirtualDiskPhysicalPath(attachedVhd, &physicalSize, physical);
    if (status != ERROR_SUCCESS) {
        throw std::system_error(static_cast<int>(status), std::system_category(), "GetVirtualDiskPhysicalPath");
    }
    const wchar_t* number = wcsstr(physical, kPhysicalDrive);
    if (number == nullptr) {
        throw std::system_error(ERROR_BAD_PATHNAME, std::system_category(), "GetVirtualDiskPhysicalPath");
    }
    number += std::size(kPhysicalDrive) - 1;
    wchar_t* end = nullptr;
    const unsigned long value = wcstoul(number, &end, 10);
    if (end == number || value > MAXDWORD) {
        throw std::system_error(ERROR_BAD_PATHNAME, std::system_category(), "GetVirtualDiskPhysicalPath");
    }
    return static_cast<DWORD>(value);
}

}

std::wstring volume_for_disk(HANDLE attachedVhd) {
    if (attachedVhd == nullptr || attachedVhd == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("attached disk handle is invalid");
    }
    const DWORD diskNumber = disk_number_for(attachedVhd);
    const auto deadline = std::chrono::steady_clock::now() + kVolumeWait;
    for (;;) {
        std::wstring volume = find_volume_on_disk(diskNumber);
        if (!volume.empty()) {
            return volume;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            throw std::system_error(ERROR_NOT_FOUND, std::system_category(), "no volume appeared on attached disk");
        }
        std::this_thread::sleep_for(kVolumePoll);
    }
}

void Disk::require_runtime() {
    static const NTSTATUS loadStatus = FspLoad(nullptr);
    if (!NT_SUCCESS(loadStatus))
        throw std::runtime_error("Install or repair the x64 WinFsp runtime from https://winfsp.dev/ before mounting encrypted images.");
}

struct Disk::State {
    Vhdx vhdx;
    VolumeContext context;

    explicit State(std::shared_ptr<Image> source) : vhdx(std::move(source)) {}

    ~State() {
        if (context.attached != nullptr) {
            (void)DetachVirtualDisk(context.attached, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
            (void)CloseHandle(context.attached);
            context.attached = nullptr;
        }
        if (context.fileSystem != nullptr) {
            if (context.started) {
                FspFileSystemStopDispatcher(context.fileSystem);
                context.started = false;
            }
            FspFileSystemDelete(context.fileSystem);
            context.fileSystem = nullptr;
        }
        if (context.security != nullptr) {
            (void)LocalFree(context.security);
            context.security = nullptr;
        }
        context.vhdx = nullptr;
    }

    void start() {
        Disk::require_runtime();

        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                kSecuritySddl, SDDL_REVISION_1, &context.security, nullptr)) {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "security descriptor");
        }

        FSP_FSCTL_VOLUME_PARAMS parameters = {};
        parameters.Version = sizeof(parameters);
        parameters.SectorSize = 4096;
        parameters.SectorsPerAllocationUnit = 1;
        parameters.MaxComponentLength = 255;
        parameters.VolumeSerialNumber = 0x66736372;
        parameters.IrpTimeout = 300000;
        parameters.IrpCapacity = 1000;
        parameters.FileInfoTimeout = kImmutableTimeout;
        parameters.CasePreservedNames = 1;
        parameters.UnicodeOnDisk = 1;
        parameters.PersistentAcls = 1;
        parameters.ReadOnlyVolume = 1;
        parameters.PostCleanupWhenModifiedOnly = 1;
        parameters.PostDispositionWhenNecessaryOnly = 1;
        parameters.PassQueryDirectoryFileName = 1;
        parameters.AllowOpenInKernelMode = 1;
        parameters.RejectIrpPriorToTransact0 = 1;
        parameters.VolumeInfoTimeoutValid = 1;
        parameters.VolumeInfoTimeout = kImmutableTimeout;
        parameters.DirInfoTimeoutValid = 1;
        parameters.DirInfoTimeout = kImmutableTimeout;
        parameters.SecurityTimeoutValid = 1;
        parameters.SecurityTimeout = kImmutableTimeout;
        parameters.StreamInfoTimeoutValid = 1;
        parameters.StreamInfoTimeout = kImmutableTimeout;
        (void)wcscpy_s(parameters.FileSystemName, std::size(parameters.FileSystemName), L"sgfscrypt");
        context.vhdx = &vhdx;

        FSP_FILE_SYSTEM* fileSystem = nullptr;
        NTSTATUS status = FspFileSystemCreate(
            const_cast<PWSTR>(L"WinFsp.Disk"),
            &parameters,
            &kInterface,
            &fileSystem);
        if (!NT_SUCCESS(status)) {
            throw std::runtime_error("Cannot start the WinFsp disk. Check that the x64 WinFsp driver is installed and running.");
        }
        context.fileSystem = fileSystem;
        fileSystem->UserContext = &context;

        status = FspFileSystemStartDispatcher(fileSystem, 0);
        if (!NT_SUCCESS(status)) {
            throw std::runtime_error("FspFileSystemStartDispatcher failed");
        }
        context.started = true;

        const std::wstring filePath =
            std::wstring(L"\\\\?\\GLOBALROOT") + fileSystem->VolumeName + L"\\" + kFileName;
        VIRTUAL_STORAGE_TYPE storage = {
            VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN,
            {0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0}},
        };
        OPEN_VIRTUAL_DISK_PARAMETERS openParameters = {};
        openParameters.Version = OPEN_VIRTUAL_DISK_VERSION_2;
        openParameters.Version2.ReadOnly = TRUE;
        HANDLE attached = nullptr;
        DWORD diskStatus = OpenVirtualDisk(
            &storage,
            filePath.c_str(),
            VIRTUAL_DISK_ACCESS_NONE,
            OPEN_VIRTUAL_DISK_FLAG_NONE,
            &openParameters,
            &attached);
        if (diskStatus != ERROR_SUCCESS) {
            throw std::system_error(static_cast<int>(diskStatus), std::system_category(), "OpenVirtualDisk");
        }
        context.attached = attached;

        ATTACH_VIRTUAL_DISK_PARAMETERS attachParameters = {};
        attachParameters.Version = ATTACH_VIRTUAL_DISK_VERSION_1;
        diskStatus = AttachVirtualDisk(
            attached,
            nullptr,
            static_cast<ATTACH_VIRTUAL_DISK_FLAG>(
                ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY | ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER),
            0,
            &attachParameters,
            nullptr);
        if (diskStatus != ERROR_SUCCESS) {
            throw std::system_error(static_cast<int>(diskStatus), std::system_category(), "AttachVirtualDisk");
        }

        context.volume = volume_for_disk(attached);
    }
};

Disk::Disk(std::shared_ptr<Image> image) : state_(std::make_unique<State>(std::move(image))) {
    state_->start();
}

Disk::~Disk() = default;

const std::wstring& Disk::volume() const {
    return state_->context.volume;
}

std::string Disk::filesystem(Image& image) {
    if (image.size() < 512) {
        return {};
    }
    uint8_t boot[512] = {};
    if (!image.read(0, boot, sizeof(boot))) {
        throw std::runtime_error("failed to read payload boot sector");
    }
    VhdxFormat format;
    return boot_format(boot, sizeof(boot), format);
}

}
