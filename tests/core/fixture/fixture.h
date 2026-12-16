#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "core/image.h"

namespace sgfscrypt::fixture {

struct Stamp
{
    uint16_t year = 2026;
    uint8_t month = 9;
    uint8_t day = 22;
    uint8_t hour = 12;
    uint8_t minute = 34;
    uint8_t second = 56;
    uint8_t patch = 0;
    uint8_t minor = 0;
    uint8_t major = 0;
};

Key default_key();

std::vector<uint8_t> hex(const char* text);
std::vector<uint8_t> plain(size_t size);
uint32_t reference_crc(const uint8_t* data, size_t size);
std::array<uint8_t, 16> driver_iv(uint64_t offset, const uint8_t* base);

std::vector<uint8_t> encrypt_blocks(const std::vector<uint8_t>& plain, uint64_t start,
    const uint8_t* iv, const Key& key);

struct Spec
{
    std::string type = "app";
    std::string game = "TEST";
    std::string platform = "TEST";
    uint8_t index = 0;
    bool dynamic = false;
    Stamp version;
    Stamp base;
    Key key = default_key();
    std::vector<uint8_t> payload = plain(0x1000 * 4);
    bool badCrc = false;
};

std::vector<uint8_t> build(const Spec& spec);
std::vector<uint8_t> geometry_header(uint64_t sectors, uint64_t sector_size, uint64_t image_offset);
void write(const std::filesystem::path& path, const std::vector<uint8_t>& bytes);

}
