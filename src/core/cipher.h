#pragma once

#include <cstddef>
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>

namespace sgfscrypt {

class Cipher
{
public:
    explicit Cipher(const std::array<uint8_t, 16>& key);
    Cipher(Cipher&&) noexcept;
    Cipher& operator=(Cipher&&) noexcept;
    ~Cipher();

    void decrypt(const uint8_t* base_iv, uint64_t logical, uint8_t* blocks, size_t size) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
