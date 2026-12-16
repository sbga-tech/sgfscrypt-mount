#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "core/image.h"

namespace sgfscrypt::format {

inline constexpr size_t block = 0x1000;
inline constexpr size_t header_size = 0x2800;
inline constexpr size_t signature_size = 0x14;
inline constexpr size_t signature_offset = header_size;
inline constexpr size_t region_offset = 0x2A00;
inline constexpr size_t region_size = 0x1FD600;

extern const std::array<uint8_t, 16> header_key;
extern const std::array<uint8_t, 16> header_iv;
extern const std::array<uint8_t, 64> hmac_key;

enum class Type : uint8_t
{
    pack = 0,
    app = 1,
    opt = 2,
};

struct Stamp
{
    uint16_t year = 0;
    uint8_t month = 0;
    uint8_t day = 0;
    uint8_t hour = 0;
    uint8_t minute = 0;
    uint8_t second = 0;
    uint8_t build = 0;
    uint8_t patch = 0;
    uint8_t minor = 0;
    uint8_t major = 0;
    uint8_t last = 0;
};

struct Header
{
    Type type = Type::app;
    uint8_t index = 0;
    bool dynamic = false;
    std::string game;
    std::string platform;
    Stamp version;
    Stamp base;
    uint64_t offset = 0;
    uint64_t size = 0;
};

uint32_t crc32(const void* data, size_t size) noexcept;
Header parse_header(const uint8_t* encrypted);
Metadata build_metadata(const Header& header);
std::array<uint8_t, 16> payload_iv(const Header& header, const std::array<uint8_t, 16>& iv);
std::array<uint8_t, 16> block_iv(uint64_t offset, const uint8_t* base) noexcept;
bool sparse(const uint8_t* block) noexcept;

class Hmac
{
public:
    Hmac();
    ~Hmac();
    Hmac(const Hmac&) = delete;
    Hmac& operator=(const Hmac&) = delete;

    void update(const uint8_t* data, size_t size);
    std::array<uint8_t, signature_size> finish();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
