#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace sgfscrypt {

struct Key
{
    std::array<uint8_t, 16> key{};
    std::array<uint8_t, 16> iv{};
};

struct Metadata
{
    std::string selector;
    std::string game;
    std::string platform;
    std::string version;
    std::string base;
    std::string baseDate;
    std::string date;
    std::string type;
    unsigned index = 0;
    uint64_t size = 0;
};

Metadata inspect(const std::wstring& path);

class Image
{
public:
    Image(const std::wstring& path, const Key& key);
    ~Image();
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;

    const Metadata& metadata() const noexcept;
    uint64_t size() const noexcept;
    bool read(uint64_t offset, void* data, size_t length) const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
