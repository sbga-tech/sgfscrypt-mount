#include "request.h"
#include "windows.h"
#include "disk/disk.h"
#include <ShlObj.h>
#include <algorithm>
#include <charconv>
#include <fstream>

namespace host {
namespace fs = std::filesystem;

std::string text(const Path& path) {
    auto utf8 = path.u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

Path path_of(const std::string& name) {
    if (name.find('\0') != std::string::npos) throw std::invalid_argument("Invalid path");
    return Path(std::u8string_view(reinterpret_cast<const char8_t*>(name.data()), name.size())).make_preferred();
}

Path executable() {
    std::wstring buffer(32768, L'\0');
    auto size = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!size || size == buffer.size()) fail("Cannot locate mount host");
    buffer.resize(size);
    return buffer;
}

Json names(const Paths& paths) {
    auto result = Json::array();
    for (const auto& path : paths) result.push_back(text(path));
    return result;
}

std::string kind(const Path& path) {
    const auto extension = path.extension().wstring();
    for (const auto* format : {L".app", L".opt", L".pack", L".vhd", L".vhdx"}) {
        if (!_wcsicmp(extension.c_str(), format)) return text(format + 1);
    }
    return {};
}

std::string destination(const Path& image) {
    auto name = image.stem().wstring();
    for (auto& c : name) {
        if (c <= L' ' || wcschr(L"<>:\"/\\|?*", c)) c = L'_';
    }
    while (!name.empty() && name.back() == L'.') name.pop_back();
    return text(Path(L"C:\\Mounts") / (name.empty() ? L"image" : name));
}

static Path absolute_path(const std::string& value, const char* field) {
    auto path = path_of(value);
    if (!path.is_absolute() || path.native().starts_with(L"\\\\.\\") || path.native().starts_with(L"\\\\?\\"))
        throw std::invalid_argument(std::string(field) + " requires an absolute file or folder path");
    return path.lexically_normal();
}

static Paths paths(const Json& json, const char* field) {
    Paths result;
    const auto it = json.find(field);
    if (it == json.end() || it->is_null()) return result;
    if (!it->is_array()) throw std::invalid_argument(std::string(field) + " must be an array");
    for (const auto& item : *it) result.push_back(absolute_path(item.get<std::string>(), field));
    return result;
}

static std::string field(const Json& json, const char* key) {
    const auto it = json.find(key);
    return it == json.end() || it->is_null() ? std::string{} : it->get<std::string>();
}

Request parse_request(const Json& json) {
    Request result{};
    result.image = absolute_path(field(json, "image"), "image");
    const auto type = kind(result.image);
    if (type.empty()) throw std::invalid_argument("Expected an .app, .opt, .pack, .vhd or .vhdx file");
    result.at = path_of(field(json, "at"));
    const auto mode = field(json, "mode");
    if (!mode.empty() && mode != "contents" && mode != "image") throw std::invalid_argument("Unknown mount mode");
    result.imageOnly = mode == "image";
    result.parents = paths(json, "parents");
    result.candidates = paths(json, "candidates");
    result.search = paths(json, "search");
    for (const auto& p : result.parents) {
        if (kind(p).empty()) throw std::invalid_argument("Unsupported parent: " + text(p));
    }
    if (const auto child = field(json, "child"); !child.empty()) {
        result.child = absolute_path(child, "child");
        if (!standalone(result.child)) throw std::invalid_argument("Expected a VHD or VHDX child");
    }
    result.vhd = path_of(field(json, "vhd"));
    if (result.imageOnly && (!result.parents.empty() || !result.child.empty() || !result.vhd.empty()))
        throw std::invalid_argument("Image mode does not take parents, a child or a VHD selection");
    if ((type == "vhd" || type == "vhdx") && (result.imageOnly || !result.vhd.empty()))
        throw std::invalid_argument("A VHD is already a disk; select Contents");
    return result;
}

bool standalone(const Path& path) {
    const auto format = kind(path);
    return format == "vhd" || format == "vhdx";
}

bool same(const Path& a, const Path& b) {
    return !_wcsicmp(a.c_str(), b.c_str());
}

static bool matches(const sgfscrypt::Metadata& parent, const sgfscrypt::Metadata& child) {
    return parent.type == child.type && parent.version == child.base && parent.index + 1 == child.index &&
        (child.type == "pack" ? parent.platform == child.platform : parent.game == child.game);
}

struct Candidate {
    Path path;
    sgfscrypt::Metadata metadata;
};

static std::vector<Candidate> find_parents(const Request& request, const Candidate& child) {
    std::vector<Candidate> found;
    auto consider = [&](const Path& path) {
        if (kind(path) != child.metadata.type || same(path, child.path) ||
            std::ranges::any_of(found, [&](const auto& item) { return same(item.path, path); })) return;
        try {
            auto meta = sgfscrypt::inspect(path.wstring());
            if (matches(meta, child.metadata)) found.push_back({path, std::move(meta)});
        } catch (const std::runtime_error&) {
            return;
        }
    };
    for (const auto& path : request.candidates) consider(path);
    if (found.empty()) {
        auto scan = [&](const Path& folder) {
            for (const auto& entry : fs::directory_iterator(folder)) consider(entry.path());
        };
        scan(child.path.parent_path());
        if (found.empty()) for (const auto& folder : request.search) scan(folder);
    }
    if (found.size() > 1 && !child.metadata.baseDate.empty()) {
        auto exact = [&](const auto& item) { return item.metadata.date == child.metadata.baseDate; };
        if (std::ranges::any_of(found, exact)) std::erase_if(found, [&](const auto& item) { return !exact(item); });
    }
    return found;
}

Resolution resolve(const Request& request, const sgfscrypt::Metadata& top) {
    Resolution result;
    if (request.imageOnly) return result;
    Candidate child{request.image, top};
    auto given = request.parents.rbegin();
    while (child.metadata.index > 0 && !child.metadata.base.empty() && child.metadata.type != "opt") {
        if (given != request.parents.rend()) {
            if (standalone(*given)) return {request.parents, {}};
            auto parent = sgfscrypt::inspect(given->wstring());
            if (!matches(parent, child.metadata)) throw std::invalid_argument("Expected base " + child.metadata.base + ", got " + text(*given));
            child = {*given++, std::move(parent)};
        } else {
            auto found = find_parents(request, child);
            if (found.size() != 1) {
                result.missing = MissingParent{child.metadata.base, {}};
                for (const auto& item : found) result.missing->choices.push_back(item.path);
                break;
            }
            child = std::move(found.front());
        }
        result.parents.push_back(child.path);
    }
    if (given != request.parents.rend()) return {request.parents, {}};
    std::ranges::reverse(result.parents);
    return result;
}

static Path system_keys() {
    PWSTR directory = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DONT_VERIFY, nullptr, &directory)))
        throw std::runtime_error("Cannot locate ProgramData");
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owned(directory, CoTaskMemFree);
    return Path(directory) / L"sgfscrypt" / L"keys.json";
}

static void decode(const Json& item, const char* name, std::array<uint8_t, 16>& out) {
    const auto hex = field(item, name);
    if (hex.size() != 32) throw std::runtime_error(std::string(name) + " must be 32 hexadecimal digits");
    for (size_t i = 0; i < out.size(); ++i) {
        const auto start = hex.data() + 2 * i;
        auto result = std::from_chars(start, start + 2, out[i], 16);
        if (result.ec != std::errc{} || result.ptr != start + 2) throw std::runtime_error(std::string("Invalid hexadecimal ") + name);
    }
}

std::shared_ptr<sgfscrypt::Image> open_image(const Path& image, const sgfscrypt::Metadata& header) {
    for (const auto& path : {executable().parent_path() / L"keys.json", system_keys()}) {
        std::ifstream input(path, std::ios::binary);
        if (!input) continue;
        const auto keys = Json::parse(input, nullptr, false);
        if (!keys.is_object()) throw std::runtime_error("Invalid key file: " + text(path));
        const auto& entries = keys.contains("keys") ? keys.at("keys") : keys;
        const auto it = entries.find(header.selector);
        if (it == entries.end()) continue;
        sgfscrypt::Key key;
        decode(*it, "key", key.key);
        decode(*it, "iv", key.iv);
        auto opened = std::make_shared<sgfscrypt::Image>(image.wstring(), key);
        if (opened->metadata().selector != header.selector) throw std::runtime_error("Image changed during opening");
        return opened;
    }
    throw std::runtime_error("No key for " + header.selector + " in keys.json");
}

Json info(const Request& request) {
    auto type = kind(request.image);
    Json result{{"image", text(request.image)}, {"destination", destination(request.image)}, {"type", type}};
    if (type == "vhd" || type == "vhdx") {
        result["size"] = fs::file_size(request.image);
        result["parents"] = names(request.parents);
    } else {
        auto metadata = sgfscrypt::inspect(request.image.wstring());
        if (metadata.type != "pack" || metadata.game.find_first_not_of(" -") != std::string::npos)
            result["game"] = metadata.game;
        result.update(Json{{"type", metadata.type}, {"platform", metadata.platform},
            {"version", metadata.version}, {"base", metadata.base}, {"date", metadata.date}, {"size", metadata.size}});
        try {
            auto image = open_image(request.image, metadata);
            result["filesystem"] = sgfscrypt::Disk::filesystem(*image);
        } catch (const std::runtime_error& error) {
            result["warning"] = error.what();
        }
        auto chain = resolve(request, metadata);
        result["parents"] = names(chain.parents);
        if (chain.missing) {
            result["missing"] = chain.missing->version;
            result["choices"] = names(chain.missing->choices);
        }
    }
    return Json{{"ok", true}, {"info", std::move(result)}};
}

Json failure(const std::exception& error) {
    Json result{{"ok", false}, {"error", error.what()}};
    if (auto choice = dynamic_cast<const ChoiceRequired*>(&error)) result["choices"] = names(choice->choices);
    return result;
}
}
