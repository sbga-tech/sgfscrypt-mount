#include "core/cipher.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/format.h"

namespace sgfscrypt {
namespace {

struct KeyMaterial
{
    BCRYPT_KEY_HANDLE handle = nullptr;
    std::vector<uint8_t> object;
    ~KeyMaterial()
    {
        if (handle) BCryptDestroyKey(handle);
        if (!object.empty()) SecureZeroMemory(object.data(), object.size());
    }
};

}

struct Cipher::Impl
{
    std::array<uint8_t, 16> material;
    DWORD object_size = 0;
    mutable std::mutex lock;
    mutable std::array<std::unique_ptr<KeyMaterial>, 16> idle;
    mutable size_t idle_count = 0;

    explicit Impl(const std::array<uint8_t, 16>& key)
        : material(key)
    {
        DWORD actual = 0;
        const auto status = BCryptGetProperty(BCRYPT_AES_CBC_ALG_HANDLE, BCRYPT_OBJECT_LENGTH,
            reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size), &actual, 0);
        if (!BCRYPT_SUCCESS(status))
            throw std::system_error(static_cast<int>(status), std::system_category(), "query AES object length");
        auto first = make();
        idle[0] = std::move(first);
        idle_count = 1;
    }

    ~Impl()
    {
        SecureZeroMemory(material.data(), material.size());
    }

    std::unique_ptr<KeyMaterial> make() const
    {
        auto key = std::make_unique<KeyMaterial>();
        key->object.resize(object_size);
        NTSTATUS status = BCryptGenerateSymmetricKey(BCRYPT_AES_CBC_ALG_HANDLE, &key->handle,
            key->object.data(), object_size, const_cast<PUCHAR>(material.data()),
            static_cast<ULONG>(material.size()), 0);
        if (!BCRYPT_SUCCESS(status))
            throw std::system_error(static_cast<int>(status), std::system_category(), "generate AES key");
        return key;
    }

    std::unique_ptr<KeyMaterial> borrow() const
    {
        std::lock_guard<std::mutex> guard(lock);
        if (idle_count) return std::move(idle[--idle_count]);
        return nullptr;
    }

    void give(std::unique_ptr<KeyMaterial> key) const noexcept
    {
        std::lock_guard<std::mutex> guard(lock);
        if (idle_count < idle.size()) idle[idle_count++] = std::move(key);
    }

    void decrypt(const uint8_t* base_iv, uint64_t logical, uint8_t* blocks, size_t size) const
    {
        std::unique_ptr<KeyMaterial> leased;
        struct Lease
        {
            const Impl* owner;
            std::unique_ptr<KeyMaterial>& key;
            ~Lease() { if (key) owner->give(std::move(key)); }
        } lease{this, leased};

        for (size_t position = 0; position < size; position += format::block)
        {
            uint8_t* block = blocks + position;
            if (format::sparse(block)) continue;
            if (!leased) leased = borrow();
            if (!leased) leased = make();
            std::array<uint8_t, 16> iv = format::block_iv(logical + position, base_iv);
            ULONG produced = 0;
            NTSTATUS status = BCryptDecrypt(leased->handle, block, static_cast<ULONG>(format::block),
                nullptr, iv.data(), static_cast<ULONG>(iv.size()), block,
                static_cast<ULONG>(format::block), &produced, 0);
            if (!BCRYPT_SUCCESS(status) || produced != format::block)
                throw std::system_error(static_cast<int>(status), std::system_category(), "decrypt payload block");
        }
    }
};

Cipher::Cipher(const std::array<uint8_t, 16>& key) : impl_(std::make_unique<Impl>(key)) {}

Cipher::Cipher(Cipher&&) noexcept = default;
Cipher& Cipher::operator=(Cipher&&) noexcept = default;
Cipher::~Cipher() = default;

void Cipher::decrypt(const uint8_t* base_iv, uint64_t logical, uint8_t* blocks, size_t size) const
{
    if (size == 0) return;
    if (!base_iv || !blocks || logical % format::block != 0 || size % format::block != 0 ||
        size > (~uint64_t{0}) - logical)
        throw std::invalid_argument("invalid decrypt range");
    impl_->decrypt(base_iv, logical, blocks, size);
}

}
