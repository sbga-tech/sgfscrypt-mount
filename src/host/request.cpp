#include "request.h"
#include "windows.h"
#include "disk/disk.h"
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

static Destinations destinations(const Path& path, bool imageOnly, const sgfscrypt::Metadata* metadata) {
    auto name = path.stem().wstring();
    std::wstring timestamp;
    if (metadata) {
        const bool pack = metadata->type == "pack";
        const auto& system = pack ? metadata->platform : metadata->game;
        if (!system.empty() && !metadata->version.empty()) {
            auto version = metadata->version;
            const auto major = version.find('.');
            if (pack && major < 4) version.insert(0, 4 - major, '0');
            name = path_of(system + "_" + version).wstring();
        }
        for (const char c : metadata->date) if (c >= '0' && c <= '9') timestamp += c;
    }
    for (auto& c : name) {
        if (c <= L' ' || wcschr(L"<>:\"/\\|?*", c)) c = L'_';
    }
    while (!name.empty() && name.back() == L'.') name.pop_back();
    if (name.empty()) name = L"image";
    if (imageOnly) name += L"_Image";
    const Path base = Path(L"C:\\Mounts") / name;
    const Path dated = timestamp.empty() ? base : Path(base.wstring() + L"_" + timestamp);
    auto available = [&](unsigned start) {
        for (unsigned n = start;; ++n) {
            auto candidate = n == 1 ? dated : Path(dated.wstring() + L"_" + std::to_wstring(n));
            if (!fs::exists(candidate)) return std::pair{std::move(candidate), n};
        }
    };
    if (!fs::exists(base)) return {base, available(timestamp.empty() ? 2 : 1).first};
    auto [preferred, number] = available(timestamp.empty() ? 2 : 1);
    return {std::move(preferred), available(number + 1).first};
}

Destinations destinations(const Request& request, const sgfscrypt::Metadata* metadata) {
    return destinations(request.image, request.imageOnly, metadata);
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

struct KeyError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

static void decode(const Json& item, const char* name, std::array<uint8_t, 16>& out) {
    const auto it = item.find(name);
    if (it == item.end() || !it->is_string() || it->get_ref<const std::string&>().size() != 32)
        throw KeyError(std::string(name) + " must be 32 hexadecimal digits");
    const auto& hex = it->get_ref<const std::string&>();
    for (size_t i = 0; i < out.size(); ++i) {
        const auto start = hex.data() + 2 * i;
        auto result = std::from_chars(start, start + 2, out[i], 16);
        if (result.ec != std::errc{} || result.ptr != start + 2) throw KeyError(std::string("Invalid hexadecimal ") + name);
    }
}

static sgfscrypt::Key decode_key(const Json& item) {
    sgfscrypt::Key key;
    decode(item, "key", key.key);
    decode(item, "iv", key.iv);
    return key;
}

static Json read_keys(const Path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw KeyError("Cannot open the selected key file.");
    auto keys = Json::parse(input, nullptr, false);
    if (!keys.is_object()) throw KeyError("Expected a JSON object containing image keys.");
    if (keys.contains("keys")) {
        auto entries = std::move(keys.at("keys"));
        if (!entries.is_object()) throw KeyError("Expected an object in the keys field.");
        return entries;
    }
    return keys;
}

void validate_keys(const Path& path) {
    const auto keys = read_keys(path);
    if (keys.empty()) throw KeyError("The selected file contains no keys.");
    for (const auto& [id, item] : keys.items()) {
        if (id.empty()) throw KeyError("A key identifier is empty.");
        (void)decode_key(item);
    }
}

std::shared_ptr<sgfscrypt::Image> open_image(const Path& image, const sgfscrypt::Metadata& header) {
    const auto path = executable().parent_path() / L"keys.json";
    if (!fs::exists(path)) throw KeyError("No key for " + header.selector + ". Put keys.json beside sgfscrypthost.exe.");
    const auto keys = read_keys(path);
    const auto it = keys.find(header.selector);
    if (it == keys.end()) throw KeyError("No key for " + header.selector + " in keys.json.");
    auto opened = std::make_shared<sgfscrypt::Image>(image.wstring(), decode_key(*it));
    if (opened->metadata().selector != header.selector) throw std::runtime_error("Image changed during opening");
    return opened;
}

Json info(const Request& request) {
    auto type = kind(request.image);
    Json result{{"image", text(request.image)}, {"type", type}};
    std::optional<sgfscrypt::Metadata> header;
    if (type == "vhd" || type == "vhdx") {
        result["size"] = fs::file_size(request.image);
        result["parents"] = names(request.parents);
    } else {
        const auto& metadata = header.emplace(sgfscrypt::inspect(request.image.wstring()));
        if (metadata.type != "pack" || metadata.game.find_first_not_of(" -") != std::string::npos)
            result["game"] = metadata.game;
        result.update(Json{{"type", metadata.type}, {"platform", metadata.platform},
            {"version", metadata.version}, {"base", metadata.base}, {"date", metadata.date}, {"size", metadata.size}});
        try {
            auto image = open_image(request.image, metadata);
            result["filesystem"] = sgfscrypt::Disk::filesystem(*image);
            sgfscrypt::Disk::require_runtime();
        } catch (const KeyError& error) {
            result["keyRequired"] = metadata.selector;
            result["warning"] = error.what();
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
    const auto paths = destinations(request, header ? &*header : nullptr);
    result["destination"] = text(paths.preferred);
    result["alternateDestination"] = text(paths.alternate);
    if (header && !request.imageOnly)
        result["imageDestination"] = text(destinations(request.image, true, &*header).preferred);
    return Json{{"ok", true}, {"info", std::move(result)}};
}

Json failure(const std::exception& error) {
    Json result{{"ok", false}, {"error", error.what()}};
    if (auto choice = dynamic_cast<const ChoiceRequired*>(&error)) result["choices"] = names(choice->choices);
    return result;
}
}
