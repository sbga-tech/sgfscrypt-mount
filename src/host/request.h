#pragma once

#include "core/image.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <optional>
#include <vector>

namespace host {
using Json = nlohmann::json;
using Path = std::filesystem::path;
using Paths = std::vector<Path>;

std::string text(const Path& path);
Path path_of(const std::string& name);
std::string kind(const Path& path);
bool same(const Path& a, const Path& b);
bool standalone(const Path& path);
Json names(const Paths& paths);
Path executable();

struct Request {
    Path image;
    Path at;
    Path child;
    Path vhd;
    Paths parents;
    Paths candidates;
    Paths search;
    bool imageOnly;
};

struct Destinations {
    Path preferred;
    Path alternate;
};

Destinations destinations(const Request& request, const sgfscrypt::Metadata* metadata);

struct MissingParent {
    std::string version;
    Paths choices;
};

struct Resolution {
    Paths parents;
    std::optional<MissingParent> missing;
};

struct ChoiceRequired : std::runtime_error {
    Paths choices;
    ChoiceRequired(const std::string& error, Paths items) : std::runtime_error(error), choices(std::move(items)) {}
};

Request parse_request(const Json& request);
Resolution resolve(const Request& request, const sgfscrypt::Metadata& top);
std::shared_ptr<sgfscrypt::Image> open_image(const Path& image, const sgfscrypt::Metadata& header);
void validate_keys(const Path& path);
Json info(const Request& request);
Json failure(const std::exception& error);
}
