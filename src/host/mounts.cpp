#include "mounts.h"
#include "disk/disk.h"
#include <sddl.h>
#include <virtdisk.h>
#include <algorithm>
#include <cwctype>

namespace host {
namespace fs = std::filesystem;

Path internal_disk(const Path& root, unsigned index, const Path& selection) {
    Paths disks;
    const auto add = [&](const Path& dir) {
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (!standalone(entry.path())) continue;
            const DWORD attributes = GetFileAttributesW(entry.path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) fail("Cannot inspect VHD");
            if (!(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                disks.push_back(entry.path().lexically_relative(root));
        }
    };
    add(root);
    const auto folder = root / L"vhd";
    const DWORD attributes = GetFileAttributesW(folder.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) add(folder);
    if (!selection.empty()) {
        for (const auto& disk : disks) if (same(disk, selection)) return root / disk;
        throw std::invalid_argument("Internal VHD not found: " + text(selection));
    }
    if (disks.empty()) return {};
    if (disks.size() == 1) return root / disks.front();
    const auto expected = L"internal_" + std::to_wstring(index);
    auto indexed = [&](const Path& path) { return same(path.stem(), expected); };
    if (std::ranges::count_if(disks, indexed) == 1) return root / *std::ranges::find_if(disks, indexed);
    throw ChoiceRequired("Multiple internal disks found. Choose one by relative name.", std::move(disks));
}

struct Mounts::Source {
    Path path;
    sgfscrypt::Metadata metadata;
    sgfscrypt::Disk disk;
    Source(Path input, std::shared_ptr<sgfscrypt::Image> image)
        : path(std::move(input)), metadata(image->metadata()), disk(std::move(image)) {}
};

static Path directory(Path path) {
    auto s = path.wstring();
    if (s.size() < 2 || !iswalpha(s[0]) || s[1] != L':' || (s.size() > 2 && s[2] != L'\\') || s.find(L':', 2) != std::wstring::npos)
        throw std::invalid_argument("Use a drive letter or an absolute local folder for the mount point");
    s[0] = static_cast<wchar_t>(towupper(s[0]));
    if (s.size() == 2) s += L'\\';
    const auto original = Path(s);
    if (std::ranges::find(original, Path(L"..")) != original.end()) throw std::invalid_argument("Mount point cannot include ..");
    auto result = original.lexically_normal();
    if (!result.has_filename() && result.has_relative_path()) result = result.parent_path();
    return result;
}

static std::wstring mount_name(const Path& path) {
    auto result = path.wstring();
    if (result.back() != L'\\') result += L'\\';
    return result;
}

static void verify_directory(const Path& path) {
    if (GetDriveTypeW(path.root_path().c_str()) != DRIVE_FIXED)
        throw std::invalid_argument("Choose a folder on a local NTFS drive");
    Path current = path.root_path();
    for (const auto& component : path.relative_path()) {
        current /= component;
        const auto attrs = GetFileAttributesW(current.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) break;
        if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) throw std::invalid_argument("Mount path crosses a link or another mount point");
    }
}

struct Mounts::Entry {
    std::wstring owner;
    std::vector<std::shared_ptr<Source>> sources;
    Handle chain;
    std::wstring volume;
    Path at;
    std::wstring link;
    bool created = false;
    bool assigned = false;
    Json row;

    explicit Entry(const User& user) : owner(user.sid) {}
    Entry(const Entry&) = delete;
    Entry& operator=(const Entry&) = delete;

    void attach(const Paths& layers, HANDLE token) {
        VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN, {}};
        OPEN_VIRTUAL_DISK_PARAMETERS open{};
        open.Version = OPEN_VIRTUAL_DISK_VERSION_2;
        open.Version2.ReadOnly = TRUE;
        {
            AsUser caller(token);
            HANDLE raw = nullptr;
            auto flags = layers.size() > 1 ? OPEN_VIRTUAL_DISK_FLAG_CUSTOM_DIFF_CHAIN : OPEN_VIRTUAL_DISK_FLAG_NONE;
            auto status = OpenVirtualDisk(&type, layers.back().c_str(), VIRTUAL_DISK_ACCESS_NONE, flags, &open, &raw);
            if (status) fail("Cannot open VHD", status);
            chain.reset(raw);
            for (auto it = layers.rbegin() + 1; it != layers.rend(); ++it) {
                status = AddVirtualDiskParent(raw, it->c_str());
                if (status) fail("Cannot add VHD parent", status);
            }
        }
        const auto permissions = L"O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FRFX;;;" + owner + L")";
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(permissions.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
            fail("Cannot prepare VHD access for the mounting user");
        std::unique_ptr<void, decltype(&LocalFree)> security(descriptor, LocalFree);
        ATTACH_VIRTUAL_DISK_PARAMETERS parameters{};
        parameters.Version = ATTACH_VIRTUAL_DISK_VERSION_1;
        const auto flags = static_cast<ATTACH_VIRTUAL_DISK_FLAG>(ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY | ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER);
        auto status = AttachVirtualDisk(chain.get(), security.get(), flags, 0, &parameters, nullptr);
        if (status) fail("Cannot attach VHD", status);
        volume = sgfscrypt::volume_for_disk(chain.get());
    }

    void publish(const Request& request, HANDLE token) {
        wchar_t filesystem[64]{};
        if (!GetVolumeInformationW(volume.c_str(), nullptr, 0, nullptr, nullptr, nullptr, filesystem, 64)) fail("Cannot read mounted filesystem");
        row["filesystem"] = text(filesystem);
        const bool automatic = request.at.empty();
        at = directory(automatic ? path_of(destination(request.image)) : request.at);
        Handle guard;
        if (at.has_relative_path()) {
            AsUser caller(token);
            const auto base = at;
            if (automatic) {
                for (unsigned n = 2; fs::exists(at); ++n) at = base.wstring() + L"_" + std::to_wstring(n);
            }
            verify_directory(at);
            created = fs::create_directories(at);
            if (automatic && !created) throw std::runtime_error("Mount folder was taken during mounting");
            guard = handle(CreateFileW(at.c_str(), FILE_ADD_FILE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr), "Cannot access mount folder");
            if (!fs::is_empty(at)) throw std::invalid_argument("The mount folder is not empty");
        }
        link = mount_name(at);
        row["at"] = text(at);
        if (!SetVolumeMountPointW(link.c_str(), volume.c_str())) fail("Cannot assign mount point");
        assigned = true;
    }

    DWORD unlink() noexcept {
        if (!assigned) return ERROR_SUCCESS;
        wchar_t current[MAX_PATH]{};
        if (GetVolumeNameForVolumeMountPointW(link.c_str(), current, MAX_PATH)) {
            if (!_wcsicmp(current, volume.c_str()) && !DeleteVolumeMountPointW(link.c_str())) return GetLastError();
        } else {
            const DWORD error = GetLastError();
            if (error != ERROR_PATH_NOT_FOUND && error != ERROR_FILE_NOT_FOUND && error != ERROR_NOT_A_REPARSE_POINT) return error;
        }
        assigned = false;
        return ERROR_SUCCESS;
    }

    ~Entry() {
        (void)unlink();
        if (created && !assigned) (void)RemoveDirectoryW(at.c_str());
        if (chain) (void)DetachVirtualDisk(chain.get(), DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    }
};

Mounts::Mounts() = default;
Mounts::~Mounts() = default;
bool Mounts::empty() const { return entries_.empty(); }

std::shared_ptr<Mounts::Source> Mounts::source(const Path& path, const User& user) {
    for (const auto& entry : entries_) {
        if (entry.owner != user.sid) continue;
        for (const auto& disk : entry.sources) if (same(disk->path, path)) return disk;
    }
    std::shared_ptr<sgfscrypt::Image> image;
    {
        AsUser caller(user.token.get());
        image = open_image(path, sgfscrypt::inspect(path.wstring()));
    }
    return std::make_shared<Source>(path, std::move(image));
}

Json Mounts::mount(Request request, const User& user) {
    std::list<Entry> pending;
    auto& entry = pending.emplace_back(user);
    auto type = kind(request.image);
    Path top = request.image;
    Path selected;
    if (!standalone(top)) {
        auto disk = source(top, user);
        entry.sources.push_back(disk);
        type = disk->metadata.type;
        const Path root = disk->disk.volume();
        AsUser caller(user.token.get());
        top = request.imageOnly ? Path{} : internal_disk(root, disk->metadata.index, request.vhd);
        if (top.empty()) {
            if (!request.parents.empty() || !request.child.empty()) throw std::invalid_argument("The image has no internal disk to chain");
            entry.volume = root.wstring();
        } else {
            selected = top.lexically_relative(root);
            auto resolved = resolve(request, disk->metadata);
            if (resolved.missing) {
                auto& missing = *resolved.missing;
                auto message = missing.choices.empty() ? "Missing base " : "Multiple images match base ";
                auto error = std::string(message) + missing.version + ". Supply the parent explicitly.";
                for (const auto& path : missing.choices) error += "\n" + text(path);
                throw std::runtime_error(error);
            }
            request.parents = std::move(resolved.parents);
        }
    }
    if (!top.empty()) {
        Paths layers;
        for (const auto& path : request.parents) {
            if (standalone(path)) {
                layers.push_back(path);
            } else {
                auto parent = source(path, user);
                AsUser caller(user.token.get());
                auto inner = internal_disk(parent->disk.volume(), parent->metadata.index, {});
                if (inner.empty()) throw std::invalid_argument("Parent has no internal VHD: " + text(path));
                layers.push_back(std::move(inner));
                entry.sources.push_back(std::move(parent));
            }
        }
        layers.push_back(std::move(top));
        if (!request.child.empty()) layers.push_back(request.child);
        entry.attach(layers, user.token.get());
    }
    entry.row = {{"image", text(request.image)}, {"mode", request.imageOnly ? "image" : "contents"},
        {"type", type}, {"vhd", text(selected)}, {"parents", names(request.parents)}, {"child", text(request.child)}};
    entry.publish(request, user.token.get());
    Json response{{"ok", true}, {"mounts", Json::array({entry.row})}};
    entries_.splice(entries_.end(), pending);
    return response;
}

Json Mounts::dispatch(const Json& request, const User& user) {
    const auto command = request.at("command").get<std::string>();
    if (command == "mount") return mount(parse_request(request), user);
    if (command == "list") {
        auto rows = Json::array();
        for (const auto& entry : entries_) if (entry.owner == user.sid) rows.push_back(entry.row);
        return Json{{"ok", true}, {"mounts", std::move(rows)}};
    }
    if (command != "unmount") throw std::invalid_argument("Unknown command");
    const bool all = request.value("all", false);
    const auto at = all ? Path{} : directory(path_of(request.at("at").get<std::string>()));
    bool found = false;
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->owner != user.sid || (!all && !same(it->at, at))) {
            ++it;
            continue;
        }
        if (auto status = it->unlink()) fail("Cannot remove mount point", status);
        it = entries_.erase(it);
        found = true;
    }
    if (!all && !found) throw std::invalid_argument("Mount point not found: " + text(at));
    return Json{{"ok", true}};
}
}
