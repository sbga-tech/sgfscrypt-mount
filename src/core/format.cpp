#include "core/format.h"
#include <algorithm>

#include <windows.h>
#include <bcrypt.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <stdexcept>
#include <system_error>
#include <vector>

namespace sgfscrypt::format {

const std::array<uint8_t, 16> header_key = {
    0x09, 0xCA, 0x5E, 0xFD, 0x30, 0xC9, 0xAA, 0xEF,
    0x38, 0x04, 0xD0, 0xA7, 0xE3, 0xFA, 0x71, 0x20};

const std::array<uint8_t, 16> header_iv = {
    0xB1, 0x55, 0xC2, 0x2C, 0x2E, 0x7F, 0x04, 0x91,
    0xFA, 0x7F, 0x0F, 0xDC, 0x21, 0x7A, 0xFF, 0x90};

const std::array<uint8_t, 64> hmac_key = {
    0xE1, 0xBD, 0xCB, 0x2D, 0x5E, 0x9E, 0xD3, 0xB5,
    0xDE, 0x23, 0x43, 0x64, 0xDF, 0xA4, 0xD1, 0x26,
    0x84, 0x9E, 0xDF, 0xF7, 0x69, 0xFC, 0x6C, 0x28,
    0xFB, 0xA5, 0xF4, 0x3B, 0xC4, 0x82, 0xBD, 0x74,
    0x79, 0xD6, 0x76, 0xAF, 0xCE, 0x81, 0x88, 0xE1,
    0xD3, 0xA6, 0x85, 0x2F, 0x4E, 0xBC, 0xE4, 0x5C,
    0xDE, 0x46, 0xBD, 0x15, 0xE8, 0xEE, 0x5F, 0xE8,
    0x4D, 0x19, 0x7F, 0x94, 0x5A, 0x54, 0x51, 0x8F};

namespace {

std::runtime_error invalid(const char* message)
{
    return std::runtime_error(message);
}

std::system_error crypto_error(NTSTATUS status, const char* what)
{
    return std::system_error(static_cast<int>(status), std::system_category(), what);
}

void decrypt_header(uint8_t* buffer)
{
    DWORD object_size = 0;
    DWORD actual = 0;
    NTSTATUS status = BCryptGetProperty(BCRYPT_AES_CBC_ALG_HANDLE, BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size), &actual, 0);
    if (!BCRYPT_SUCCESS(status) || object_size == 0)
        throw crypto_error(status, "query header AES object length");

    std::vector<uint8_t> object(object_size);
    BCRYPT_KEY_HANDLE key = nullptr;
    struct Destroy
    {
        BCRYPT_KEY_HANDLE& key;
        ~Destroy() { if (key) BCryptDestroyKey(key); }
    } destroy{key};

    status = BCryptGenerateSymmetricKey(BCRYPT_AES_CBC_ALG_HANDLE, &key, object.data(), object_size,
        const_cast<PUCHAR>(header_key.data()), static_cast<ULONG>(header_key.size()), 0);
    if (!BCRYPT_SUCCESS(status))
        throw crypto_error(status, "generate header key");

    std::array<uint8_t, 16> iv = header_iv;
    ULONG produced = 0;
    status = BCryptDecrypt(key, buffer, static_cast<ULONG>(header_size), nullptr,
        iv.data(), static_cast<ULONG>(iv.size()), buffer, static_cast<ULONG>(header_size),
        &produced, 0);
    if (!BCRYPT_SUCCESS(status) || produced != header_size)
        throw crypto_error(status, "decrypt header");
}

void md5(const uint8_t* data, size_t size, uint8_t out[16])
{
    auto status = BCryptHash(BCRYPT_MD5_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(data), static_cast<ULONG>(size), out, 16);
    if (!BCRYPT_SUCCESS(status)) throw crypto_error(status, "hash MD5 data");
}

uint16_t read16(const uint8_t* p)
{
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t read32(const uint8_t* p)
{
    uint32_t value = 0;
    for (size_t i = 0; i < 4; ++i) value |= static_cast<uint32_t>(p[i]) << (8 * i);
    return value;
}

uint64_t read64(const uint8_t* p)
{
    uint64_t value = 0;
    for (size_t i = 0; i < 8; ++i) value |= static_cast<uint64_t>(p[i]) << (8 * i);
    return value;
}

Stamp read_stamp(const uint8_t* p)
{
    Stamp stamp;
    stamp.year = read16(p);
    stamp.month = p[2];
    stamp.day = p[3];
    stamp.hour = p[4];
    stamp.minute = p[5];
    stamp.second = p[6];
    stamp.build = p[7];
    stamp.patch = p[8];
    stamp.minor = p[9];
    stamp.major = p[10];
    stamp.last = p[11];
    return stamp;
}

std::string fixed_text(const uint8_t* p, size_t length)
{
    std::string text(reinterpret_cast<const char*>(p), length);
    while (!text.empty() && text.back() == '\0') text.pop_back();
    return text;
}

bool has_base(const Stamp& stamp)
{
    return stamp.major || stamp.minor || stamp.patch;
}

std::string format_version(const Stamp& stamp)
{
    char buffer[32] = {};
    snprintf(buffer, sizeof(buffer), "%u.%02u.%02u",
        static_cast<unsigned>(stamp.major), static_cast<unsigned>(stamp.minor),
        static_cast<unsigned>(stamp.patch));
    return buffer;
}

std::string format_date(const Stamp& stamp)
{
    char buffer[32] = {};
    snprintf(buffer, sizeof(buffer), "%04u-%02u-%02uT%02u:%02u:%02u",
        static_cast<unsigned>(stamp.year), static_cast<unsigned>(stamp.month),
        static_cast<unsigned>(stamp.day), static_cast<unsigned>(stamp.hour),
        static_cast<unsigned>(stamp.minute), static_cast<unsigned>(stamp.second));
    return buffer;
}


}

uint32_t crc32(const void* data, size_t size) noexcept
{
    const auto* bytes = static_cast<const uint8_t*>(data);
    uint32_t value = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i)
    {
        value ^= bytes[i];
        for (int bit = 0; bit < 8; ++bit)
            value = (value & 1u) ? ((value >> 1u) ^ 0xEDB88320u) : (value >> 1u);
    }
    return value ^ 0xFFFFFFFFu;
}

Header parse_header(const uint8_t* encrypted)
{
    std::array<uint8_t, header_size> buffer;
    memcpy(buffer.data(), encrypted, buffer.size());
    decrypt_header(buffer.data());

    const uint8_t* raw = buffer.data();
    if (memcmp(raw + 8, "BTID", 4) != 0)
        throw invalid("image does not contain a valid BTID header");
    if (read32(raw + 4) != header_size)
        throw invalid("invalid BTID header size");
    const uint32_t stored_crc = read32(raw);
    if (crc32(raw + 4, header_size - 4) != stored_crc)
        throw invalid("BTID header checksum mismatch");

    const uint8_t raw_type = raw[0x0D];
    Header header;
    switch (raw_type)
    {
    case 0: header.type = Type::pack; break;
    case 1: header.type = Type::app; break;
    case 2: header.type = Type::opt; break;
    default: throw invalid("unsupported BTID image type");
    }
    header.index = raw[0x0E];
    header.dynamic = raw[0x0F] != 0;
    header.game = fixed_text(raw + 0x10, 4);
    header.platform = fixed_text(raw + 0x40, 4);
    header.version = read_stamp(raw + 0x14);
    header.base = read_stamp(raw + 0x44);

    const uint64_t sectors = read64(raw + 0x20);
    const uint64_t sector_size = read64(raw + 0x28);
    const uint64_t image_offset = read64(raw + 0x30);
    constexpr uint64_t maximum = ~uint64_t{0};
    if (sector_size == 0 || image_offset > sectors || sectors > maximum / sector_size)
        throw invalid("invalid BTID sector geometry");

    header.offset = image_offset * sector_size;
    header.size = (sectors - image_offset) * sector_size;
    return header;
}

Metadata build_metadata(const Header& header)
{
    Metadata metadata;
    metadata.game = header.game;
    metadata.platform = header.platform;
    metadata.version = format_version(header.version);
    metadata.date = format_date(header.version);
    const bool base = has_base(header.base);
    metadata.base = base ? format_version(header.base) : std::string();
    metadata.baseDate = base ? format_date(header.base) : std::string();
    metadata.index = header.index;
    metadata.size = header.size;
    switch (header.type)
    {
    case Type::pack:
        metadata.type = "pack";
        metadata.selector = "PACK";
        break;
    case Type::app:
        metadata.type = "app";
        metadata.selector = header.game;
        break;
    case Type::opt:
        metadata.type = "opt";
        metadata.selector = "OPT";
        const char name[] = {static_cast<char>(header.version.patch), static_cast<char>(header.version.minor),
            static_cast<char>(header.version.major), static_cast<char>(header.version.last)};
        if (std::all_of(std::begin(name), std::end(name), [](char c) { return c >= '!' && c <= '~'; }))
            metadata.version.assign(name, sizeof(name));
        break;
    }
    return metadata;
}

std::array<uint8_t, 16> payload_iv(const Header& header, const std::array<uint8_t, 16>& base)
{
    std::array<uint8_t, 16> iv = base;
    if (!header.dynamic) return iv;

    const Stamp& stamp = header.version;
    char text[32] = {};
    snprintf(text, sizeof(text), "%04u%02u%02u%02u%02u%02u",
        static_cast<unsigned>(stamp.year), static_cast<unsigned>(stamp.month),
        static_cast<unsigned>(stamp.day), static_cast<unsigned>(stamp.hour),
        static_cast<unsigned>(stamp.minute), static_cast<unsigned>(stamp.second));
    wchar_t date[32] = {};
    for (size_t index = 0; index < sizeof(date) / sizeof(date[0]) && text[index]; ++index)
        date[index] = static_cast<wchar_t>(static_cast<unsigned char>(text[index]));
    uint8_t digest[16] = {};
    md5(reinterpret_cast<const uint8_t*>(date), sizeof(date), digest);
    for (size_t i = 0; i < iv.size(); ++i) iv[i] = static_cast<uint8_t>(iv[i] + digest[i]);
    return iv;
}

std::array<uint8_t, 16> block_iv(uint64_t offset, const uint8_t* base) noexcept
{
    std::array<uint8_t, 16> iv;
    for (size_t index = 0; index < iv.size(); ++index)
        iv[index] = static_cast<uint8_t>(base[index] ^ static_cast<uint8_t>(offset >> (8 * (index % 8))));
    return iv;
}

bool sparse(const uint8_t* bytes) noexcept
{
    for (size_t index = 0; index < format::block; ++index)
        if (bytes[index] != 0) return false;
    return true;
}

struct Hmac::Impl
{
    BCRYPT_HASH_HANDLE hash = nullptr;

    Impl()
    {
        auto status = BCryptCreateHash(BCRYPT_HMAC_SHA1_ALG_HANDLE, &hash, nullptr, 0,
            const_cast<PUCHAR>(hmac_key.data()), static_cast<ULONG>(hmac_key.size()), 0);
        if (!BCRYPT_SUCCESS(status))
            throw crypto_error(status, "create HMAC hash");
    }

    ~Impl()
    {
        if (hash) BCryptDestroyHash(hash);
    }
};

Hmac::Hmac()
    : impl_(std::make_unique<Impl>())
{
}

Hmac::~Hmac() = default;

void Hmac::update(const uint8_t* data, size_t size)
{
    while (size != 0)
    {
        const ULONG chunk = static_cast<ULONG>(size > 0x40000000u ? 0x40000000u : size);
        NTSTATUS status = BCryptHashData(impl_->hash, const_cast<PUCHAR>(data), chunk, 0);
        if (!BCRYPT_SUCCESS(status))
            throw crypto_error(status, "update HMAC");
        data += chunk;
        size -= chunk;
    }
}

std::array<uint8_t, signature_size> Hmac::finish()
{
    std::array<uint8_t, signature_size> out = {};
    NTSTATUS status = BCryptFinishHash(impl_->hash, out.data(), static_cast<ULONG>(out.size()), 0);
    if (!BCRYPT_SUCCESS(status))
        throw crypto_error(status, "finish HMAC");
    return out;
}

}
