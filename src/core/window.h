#pragma once

#include <cstdint>
#include <optional>

#include "core/format.h"

namespace sgfscrypt {

struct Window
{
    uint64_t offset = 0;
    uint32_t length = 0;
    uint32_t lead = 0;
};

inline std::optional<Window> window(uint64_t payload, uint64_t offset, uint64_t length) noexcept
{
    constexpr uint64_t max64 = ~uint64_t{0};
    constexpr uint64_t max32 = ~uint32_t{0};
    constexpr uint64_t block = format::block;
    if (length == 0 || offset > payload || length > payload - offset || length > max32)
        return std::nullopt;

    const uint64_t start = offset & ~(block - 1);
    const uint64_t lead = offset - start;
    if (length > max64 - lead) return std::nullopt;

    const uint64_t span = lead + length;
    if (span > max64 - (block - 1)) return std::nullopt;

    const uint64_t aligned = (span + block - 1) & ~(block - 1);
    if (aligned == 0 || aligned > max32 || start > payload || aligned > payload - start)
        return std::nullopt;

    return Window{start, static_cast<uint32_t>(aligned), static_cast<uint32_t>(lead)};
}

}
