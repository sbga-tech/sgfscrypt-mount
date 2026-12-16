#include <fixture/fixture.h>

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <stdexcept>
#include <system_error>
#include <vector>

#include "core/format.h"

namespace sgfscrypt::fixture {
namespace {

constexpr size_t payload_offset = 0x200000;

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

void put(std::vector<uint8_t>& bytes, size_t at, uint64_t value, size_t count)
{
    for (size_t n = 0; n < count; ++n) bytes[at + n] = static_cast<uint8_t>(value >> (8 * n));
}

BCRYPT_ALG_HANDLE open_algorithm(LPCWSTR id, ULONG flags)
{
    BCRYPT_ALG_HANDLE handle = nullptr;
    NTSTATUS status = BCryptOpenAlgorithmProvider(&handle, id, nullptr, flags);
    require(BCRYPT_SUCCESS(status), "fixture open algorithm provider");
    return handle;
}

void set_cbc(BCRYPT_ALG_HANDLE algorithm)
{
    NTSTATUS status = BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE,
        reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)),
        sizeof(BCRYPT_CHAIN_MODE_CBC), 0);
    require(BCRYPT_SUCCESS(status), "fixture set CBC mode");
}

std::vector<uint8_t> aes_cbc(const uint8_t* key, const uint8_t iv[16], bool encrypt, std::vector<uint8_t> bytes)
{
    BCRYPT_ALG_HANDLE alg = open_algorithm(BCRYPT_AES_ALGORITHM, 0);
    struct CleanupAlg
    {
        BCRYPT_ALG_HANDLE& alg;
        ~CleanupAlg() { if (alg) BCryptCloseAlgorithmProvider(alg, 0); }
    } cleanup_alg{alg};
    set_cbc(alg);

    DWORD object_size = 0;
    DWORD actual = 0;
    require(BCRYPT_SUCCESS(BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size), &actual, 0)) && object_size != 0,
        "fixture query AES object length");
    std::vector<uint8_t> object(object_size);
    BCRYPT_KEY_HANDLE handle = nullptr;
    struct CleanupKey
    {
        BCRYPT_KEY_HANDLE& handle;
        ~CleanupKey() { if (handle) BCryptDestroyKey(handle); }
    } cleanup_key{handle};
    NTSTATUS status = BCryptGenerateSymmetricKey(alg, &handle, object.data(), object_size,
        const_cast<PUCHAR>(key), 16, 0);
    require(BCRYPT_SUCCESS(status), "fixture generate AES key");

    std::array<uint8_t, 16> local_iv;
    memcpy(local_iv.data(), iv, 16);
    ULONG produced = 0;
    const ULONG size = static_cast<ULONG>(bytes.size());
    if (encrypt)
        status = BCryptEncrypt(handle, bytes.data(), size, nullptr, local_iv.data(), 16,
            bytes.data(), size, &produced, 0);
    else
        status = BCryptDecrypt(handle, bytes.data(), size, nullptr, local_iv.data(), 16,
            bytes.data(), size, &produced, 0);
    require(BCRYPT_SUCCESS(status) && produced == size, "fixture AES operation");
    return bytes;
}

std::array<uint8_t, 16> md5(const uint8_t* data, size_t size)
{
    BCRYPT_ALG_HANDLE alg = open_algorithm(BCRYPT_MD5_ALGORITHM, 0);
    struct CleanupAlg
    {
        BCRYPT_ALG_HANDLE& alg;
        ~CleanupAlg() { if (alg) BCryptCloseAlgorithmProvider(alg, 0); }
    } cleanup_alg{alg};

    DWORD object_size = 0;
    DWORD actual = 0;
    require(BCRYPT_SUCCESS(BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size), &actual, 0)) && object_size != 0,
        "fixture query MD5 object length");
    std::vector<uint8_t> object(object_size);
    BCRYPT_HASH_HANDLE hash = nullptr;
    struct CleanupHash
    {
        BCRYPT_HASH_HANDLE& hash;
        ~CleanupHash() { if (hash) BCryptDestroyHash(hash); }
    } cleanup_hash{hash};
    require(BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, object.data(), object_size, nullptr, 0, 0)), "fixture create MD5");
    require(BCRYPT_SUCCESS(BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0)), "fixture hash MD5");
    std::array<uint8_t, 16> out;
    require(BCRYPT_SUCCESS(BCryptFinishHash(hash, out.data(), static_cast<ULONG>(out.size()), 0)), "fixture finish MD5");
    return out;
}

std::array<uint8_t, sgfscrypt::format::signature_size> hmac_sha1(const uint8_t* data, size_t size)
{
    BCRYPT_ALG_HANDLE alg = open_algorithm(BCRYPT_SHA1_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    struct CleanupAlg
    {
        BCRYPT_ALG_HANDLE& alg;
        ~CleanupAlg() { if (alg) BCryptCloseAlgorithmProvider(alg, 0); }
    } cleanup_alg{alg};

    DWORD object_size = 0;
    DWORD actual = 0;
    require(BCRYPT_SUCCESS(BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size), &actual, 0)) && object_size != 0,
        "fixture query HMAC object length");
    std::vector<uint8_t> object(object_size);
    BCRYPT_HASH_HANDLE hash = nullptr;
    struct CleanupHash
    {
        BCRYPT_HASH_HANDLE& hash;
        ~CleanupHash() { if (hash) BCryptDestroyHash(hash); }
    } cleanup_hash{hash};
    require(BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, object.data(), object_size,
        const_cast<PUCHAR>(sgfscrypt::format::hmac_key.data()),
        static_cast<ULONG>(sgfscrypt::format::hmac_key.size()), 0)), "fixture create HMAC");
    require(BCRYPT_SUCCESS(BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0)), "fixture HMAC data");
    std::array<uint8_t, sgfscrypt::format::signature_size> out;
    require(BCRYPT_SUCCESS(BCryptFinishHash(hash, out.data(), static_cast<ULONG>(out.size()), 0)), "fixture finish HMAC");
    return out;
}

void write_stamp(std::vector<uint8_t>& header, size_t at, const Stamp& stamp)
{
    put(header, at, stamp.year, 2);
    header[at + 2] = stamp.month;
    header[at + 3] = stamp.day;
    header[at + 4] = stamp.hour;
    header[at + 5] = stamp.minute;
    header[at + 6] = stamp.second;
    header[at + 7] = 0;
    header[at + 8] = stamp.patch;
    header[at + 9] = stamp.minor;
    header[at + 10] = stamp.major;
    header[at + 11] = 0;
}

void put_text(std::vector<uint8_t>& header, size_t at, const std::string& text, const char* field)
{
    if (text.size() > 4) throw std::invalid_argument(std::string(field) + " must be at most 4 bytes");
    memcpy(header.data() + at, text.data(), text.size());
}

uint8_t type_code(const std::string& type)
{
    if (type == "pack") return 0;
    if (type == "app") return 1;
    if (type == "opt") return 2;
    throw std::invalid_argument("type must be app, opt or pack");
}

std::array<uint8_t, 16> effective_iv(const Stamp& version, const Key& key, bool dynamic)
{
    std::array<uint8_t, 16> iv = key.iv;
    if (!dynamic) return iv;
    char text[32] = {};
    snprintf(text, sizeof(text), "%04u%02u%02u%02u%02u%02u",
        static_cast<unsigned>(version.year), static_cast<unsigned>(version.month),
        static_cast<unsigned>(version.day), static_cast<unsigned>(version.hour),
        static_cast<unsigned>(version.minute), static_cast<unsigned>(version.second));
    wchar_t date[32] = {};
    for (size_t index = 0; index < sizeof(date) / sizeof(date[0]) && text[index]; ++index)
        date[index] = static_cast<wchar_t>(static_cast<unsigned char>(text[index]));
    std::array<uint8_t, 16> digest = md5(reinterpret_cast<const uint8_t*>(date), sizeof(date));
    for (size_t n = 0; n < iv.size(); ++n) iv[n] = static_cast<uint8_t>(iv[n] + digest[n]);
    return iv;
}

}

Key default_key()
{
    Key key;
    key.key = {0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
        0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c};
    key.iv = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
    return key;
}

std::vector<uint8_t> hex(const char* text)
{
    std::vector<uint8_t> result;
    while (*text)
    {
        char pair[] = {text[0], text[1], 0};
        result.push_back(static_cast<uint8_t>(strtoul(pair, nullptr, 16)));
        text += 2;
    }
    return result;
}

std::vector<uint8_t> plain(size_t size)
{
    std::vector<uint8_t> result(size);
    for (size_t n = 0; n < size; ++n)
        result[n] = static_cast<uint8_t>((n * 37 + n / 257 + 11) % 251);
    return result;
}

uint32_t reference_crc(const uint8_t* bytes, size_t length)
{
    uint32_t value = 0xFFFFFFFFu;
    for (size_t index = 0; index < length; ++index)
    {
        value ^= bytes[index];
        for (size_t bit = 0; bit < 8; ++bit)
            value = (value >> 1u) ^ ((value & 1u) ? 0xEDB88320u : 0u);
    }
    return value ^ 0xFFFFFFFFu;
}

std::array<uint8_t, 16> driver_iv(uint64_t offset, const uint8_t* base)
{
    std::array<uint8_t, 16> iv;
    for (size_t n = 0; n < iv.size(); ++n)
        iv[n] = static_cast<uint8_t>(base[n] ^ static_cast<uint8_t>(offset >> (8 * (n % 8))));
    return iv;
}

std::vector<uint8_t> encrypt_blocks(const std::vector<uint8_t>& plain_bytes, uint64_t start,
    const uint8_t* iv, const Key& key)
{
    require(plain_bytes.size() % sgfscrypt::format::block == 0, "payload must be block aligned");
    std::vector<uint8_t> result = plain_bytes;
    for (size_t n = 0; n < result.size(); n += sgfscrypt::format::block)
    {
        const auto transformed = driver_iv(start + n, iv);
        const std::vector<uint8_t> block(plain_bytes.begin() + n, plain_bytes.begin() + n + sgfscrypt::format::block);
        const auto encrypted = aes_cbc(key.key.data(), transformed.data(), true, block);
        std::copy(encrypted.begin(), encrypted.end(), result.begin() + n);
    }
    return result;
}

std::vector<uint8_t> build(const Spec& spec)
{
    require(spec.payload.size() % sgfscrypt::format::block == 0, "payload must be block aligned");
    const uint8_t type = type_code(spec.type);
    require(spec.payload.size() <= (~uint64_t{0}) - payload_offset, "payload too large");

    std::vector<uint8_t> header(sgfscrypt::format::header_size, 0);
    put(header, 0, 0, 4);
    put(header, 4, sgfscrypt::format::header_size, 4);
    memcpy(header.data() + 8, "BTID", 4);
    header[0x0c] = 0;
    header[0x0d] = type;
    header[0x0e] = spec.index;
    header[0x0f] = spec.dynamic ? 1 : 0;
    put_text(header, 0x10, spec.game, "game");
    write_stamp(header, 0x14, spec.version);
    const uint64_t sectors = (payload_offset + spec.payload.size()) / 512;
    put(header, 0x20, sectors, 8);
    put(header, 0x28, 512, 8);
    put(header, 0x30, payload_offset / 512, 8);
    put(header, 0x38, 0, 8);
    put_text(header, 0x40, spec.platform, "platform");
    write_stamp(header, 0x44, spec.base);
    put(header, 0, reference_crc(header.data() + 4, header.size() - 4) ^ (spec.badCrc ? 1u : 0u), 4);

    auto encrypted_header = aes_cbc(sgfscrypt::format::header_key.data(), sgfscrypt::format::header_iv.data(), true, header);
    const auto iv = effective_iv(spec.version, spec.key, spec.dynamic);

    std::vector<uint8_t> encrypted_payload(spec.payload.size(), 0);
    for (size_t n = 0; n < spec.payload.size(); n += sgfscrypt::format::block)
    {
        bool zero = true;
        for (size_t i = 0; i < sgfscrypt::format::block; ++i)
            if (spec.payload[n + i] != 0) { zero = false; break; }
        if (zero) continue;
        const auto transformed = driver_iv(n, iv.data());
        const std::vector<uint8_t> block(spec.payload.begin() + n, spec.payload.begin() + n + sgfscrypt::format::block);
        const auto encrypted = aes_cbc(spec.key.key.data(), transformed.data(), true, block);
        std::copy(encrypted.begin(), encrypted.end(), encrypted_payload.begin() + n);
    }

    std::vector<uint8_t> image(payload_offset + encrypted_payload.size(), 0);
    std::copy(encrypted_header.begin(), encrypted_header.end(), image.begin());
    std::copy(encrypted_payload.begin(), encrypted_payload.end(), image.begin() + payload_offset);
    const auto signature = hmac_sha1(image.data() + sgfscrypt::format::region_offset, sgfscrypt::format::region_size);
    std::copy(signature.begin(), signature.end(), image.begin() + sgfscrypt::format::signature_offset);
    return image;
}

std::vector<uint8_t> geometry_header(uint64_t sectors, uint64_t sector_size, uint64_t image_offset)
{
    std::vector<uint8_t> header(sgfscrypt::format::header_size, 0);
    put(header, 4, sgfscrypt::format::header_size, 4);
    memcpy(header.data() + 8, "BTID", 4);
    header[0x0d] = 1;
    memcpy(header.data() + 0x10, "TEST", 4);
    put(header, 0x20, sectors, 8);
    put(header, 0x28, sector_size, 8);
    put(header, 0x30, image_offset, 8);
    put(header, 0, reference_crc(header.data() + 4, header.size() - 4), 4);
    return aes_cbc(sgfscrypt::format::header_key.data(), sgfscrypt::format::header_iv.data(), true, header);
}

void write(const std::filesystem::path& path, const std::vector<uint8_t>& bytes)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "create fixture file");
    struct Cleanup
    {
        HANDLE file;
        ~Cleanup() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
    } cleanup{file};
    size_t written = 0;
    while (written < bytes.size())
    {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(bytes.size() - written, 0x40000000u));
        DWORD done = 0;
        if (!WriteFile(file, bytes.data() + written, chunk, &done, nullptr) || done == 0)
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "write fixture file");
        written += done;
    }
}

}
