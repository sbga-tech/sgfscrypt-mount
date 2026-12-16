#include "vhdx.h"

#include "../core/image.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

namespace sgfscrypt {

namespace {

constexpr uint64_t kMiB = 1ull << 20;
constexpr uint64_t kPartitionOffset = kMiB;
constexpr uint32_t kBlockSize = 32u << 20;
constexpr uint64_t kLogOffset = 1 * kMiB;
constexpr uint64_t kMetadataOffset = 2 * kMiB;
constexpr uint64_t kBatOffset = 3 * kMiB;
constexpr uint32_t kHeaderSize = 4096;
constexpr uint32_t kTableSize = 64 * 1024;
constexpr uint64_t kPayloadBlockFullyPresent = 6;
constexpr uint32_t kMetadataRequired = 4;
constexpr uint32_t kMetadataVirtualDisk = 2;
constexpr uint32_t kLeaveBlocksAllocated = 1;
struct Guid {
    uint32_t data1;
    uint16_t data2;
    uint16_t data3;
    std::array<uint8_t, 8> data4;
};

constexpr Guid kBatRegionGuid = {
    0x2dc27766, 0xf623, 0x4200, {0x9d, 0x64, 0x11, 0x5e, 0x9b, 0xfd, 0x4a, 0x08}};
constexpr Guid kMetadataRegionGuid = {
    0x8b7ca206, 0x4790, 0x4b9a, {0xb8, 0xfe, 0x57, 0x5f, 0x05, 0x0f, 0x88, 0x6e}};
constexpr Guid kMetadataGuids[5] = {
    {0xcaa16737, 0xfa36, 0x4d43, {0xb3, 0xb6, 0x33, 0xf0, 0xaa, 0x44, 0xe7, 0x6b}},
    {0x2fa54224, 0xcd1b, 0x4876, {0xb2, 0x11, 0x5d, 0xbe, 0xd8, 0x3b, 0xf4, 0xb8}},
    {0xbeca12ab, 0xb2e6, 0x4523, {0x93, 0xef, 0xc3, 0x09, 0xe0, 0x00, 0xc7, 0x46}},
    {0x8141bf1d, 0xa96f, 0x4709, {0xba, 0x47, 0xf2, 0x33, 0xa8, 0xfa, 0xab, 0x5f}},
    {0xcda348c7, 0x445d, 0x4471, {0x9c, 0xc9, 0xe9, 0x88, 0x52, 0x51, 0xc5, 0x56}},
};

void put(uint8_t* target, uint64_t value, int bytes) {
    for (int index = 0; index < bytes; ++index) {
        target[index] = static_cast<uint8_t>(value >> (8 * index));
    }
}

void put_guid(uint8_t* target, const Guid& guid) {
    put(target, guid.data1, 4);
    put(target + 4, guid.data2, 2);
    put(target + 6, guid.data3, 2);
    std::memcpy(target + 8, guid.data4.data(), guid.data4.size());
}

void put_derived_guid(uint8_t* target, uint64_t seed) {
    for (int index = 0; index < 16; ++index) {
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        target[index] = static_cast<uint8_t>(seed >> 56);
    }
    target[7] = static_cast<uint8_t>((target[7] & 0x0f) | 0x40);
    target[8] = static_cast<uint8_t>((target[8] & 0x3f) | 0x80);
}

uint32_t crc32c(const uint8_t* data, size_t size) {
    static const auto table = [] {
        std::array<uint32_t, 256> values{};
        for (uint32_t index = 0; index < values.size(); ++index) {
            uint32_t value = index;
            for (int bit = 0; bit < 8; ++bit) {
                value = (value & 1) != 0 ? (value >> 1) ^ 0x82F63B78u : value >> 1;
            }
            values[index] = value;
        }
        return values;
    }();
    uint32_t crc = ~0u;
    for (size_t index = 0; index < size; ++index) {
        crc = table[(crc ^ data[index]) & 0xff] ^ (crc >> 8);
    }
    return ~crc;
}

uint64_t fnv1a(const uint8_t* data, size_t size, uint64_t hash) {
    for (size_t index = 0; index < size; ++index) {
        hash = (hash ^ data[index]) * 1099511628211ull;
    }
    return hash;
}

std::string detect_boot(const uint8_t* boot, VhdxFormat& format) {
    if (boot[510] != 0x55 || boot[511] != 0xaa) {
        return {};
    }
    if (std::memcmp(boot + 3, "NTFS    ", 8) == 0) {
        format.sectorSize = static_cast<uint32_t>(boot[11] | (boot[12] << 8));
        format.partitionType = 0x07;
        format.name = "NTFS";
    } else if (std::memcmp(boot + 3, "EXFAT   ", 8) == 0) {
        format.sectorSize = boot[108] < 32 ? 1u << boot[108] : 0u;
        format.partitionType = 0x07;
        format.name = "exFAT";
    } else if (std::memcmp(boot + 82, "FAT32   ", 8) == 0) {
        format.sectorSize = static_cast<uint32_t>(boot[11] | (boot[12] << 8));
        format.partitionType = 0x0c;
        format.name = "FAT32";
    } else if (std::memcmp(boot + 54, "FAT16   ", 8) == 0) {
        format.sectorSize = static_cast<uint32_t>(boot[11] | (boot[12] << 8));
        format.partitionType = 0x0e;
        format.name = "FAT16";
    } else if (std::memcmp(boot + 54, "FAT12   ", 8) == 0) {
        format.sectorSize = static_cast<uint32_t>(boot[11] | (boot[12] << 8));
        format.partitionType = 0x01;
        format.name = "FAT12";
    } else {
        return {};
    }
    if (format.sectorSize != 512 && format.sectorSize != 4096) {
        format = {};
        return {};
    }
    return format.name;
}

}

std::string boot_format(const uint8_t* boot, size_t length, VhdxFormat& format) {
    if (boot == nullptr || length < 512) {
        return {};
    }
    return detect_boot(boot, format);
}

Vhdx::Vhdx(std::shared_ptr<Image> image) : image_(std::move(image)) {
    if (!image_) {
        throw std::runtime_error("VHDX requires an image");
    }
    uint8_t boot[512] = {};
    if (!image_->read(0, boot, sizeof(boot))) {
        throw std::runtime_error("failed to read payload boot sector");
    }
    VhdxFormat format;
    if (boot_format(boot, sizeof(boot), format).empty()) {
        throw std::runtime_error("payload is not NTFS, exFAT or FAT with 512 or 4096-byte sectors");
    }
    sector_size_ = format.sectorSize;
    payload_size_ = image_->size();
    if (payload_size_ % sector_size_ != 0 || payload_size_ / sector_size_ > UINT32_MAX) {
        throw std::runtime_error("payload size cannot be described by an MBR partition");
    }

    const uint64_t identity = fnv1a(boot, sizeof(boot), 14695981039346656037ull ^ payload_size_);
    virtual_size_ = (kPartitionOffset + payload_size_ + kBlockSize - 1) / kBlockSize * kBlockSize;
    const uint64_t blocks = virtual_size_ / kBlockSize;
    const uint64_t chunk_ratio = (1ull << 23) * sector_size_ / kBlockSize;
    const uint64_t bat_entries = blocks + (blocks - 1) / chunk_ratio;
    const uint64_t bat_bytes = (bat_entries * 8 + kMiB - 1) / kMiB * kMiB;
    if (bat_bytes > UINT32_MAX || virtual_size_ < kPartitionOffset + payload_size_) {
        throw std::runtime_error("payload exceeds the generated VHDX layout");
    }
    data_start_ = kBatOffset + bat_bytes;
    payload_start_ = data_start_ + kPartitionOffset;
    prefix_.assign(static_cast<size_t>(data_start_), 0);
    uint8_t* file = prefix_.data();

    std::memcpy(file, "vhdxfile", 8);
    constexpr wchar_t creator[] = L"sgfscrypt-mount";
    std::memcpy(file + 8, creator, sizeof(creator));

    for (uint64_t copy = 0; copy < 2; ++copy) {
        uint8_t* header = file + (copy + 1) * kTableSize;
        std::memcpy(header, "head", 4);
        put(header + 8, copy + 1, 8);
        put_derived_guid(header + 16, identity ^ 0x1);
        put_derived_guid(header + 32, identity ^ 0x2);
        put(header + 66, 1, 2);
        put(header + 68, kMiB, 4);
        put(header + 72, kLogOffset, 8);
        put(header + 4, crc32c(header, kHeaderSize), 4);
    }

    for (uint64_t copy = 0; copy < 2; ++copy) {
        uint8_t* table = file + (copy + 3) * kTableSize;
        std::memcpy(table, "regi", 4);
        put(table + 8, 2, 4);
        uint8_t* entry = table + 16;
        put_guid(entry, kBatRegionGuid);
        put(entry + 16, kBatOffset, 8);
        put(entry + 24, bat_bytes, 4);
        put(entry + 28, 1, 4);
        entry += 32;
        put_guid(entry, kMetadataRegionGuid);
        put(entry + 16, kMetadataOffset, 8);
        put(entry + 24, kMiB, 4);
        put(entry + 28, 1, 4);
        put(table + 4, crc32c(table, kTableSize), 4);
    }

    uint8_t* metadata = file + kMetadataOffset;
    std::memcpy(metadata, "metadata", 8);
    put(metadata + 10, 5, 2);
    uint8_t* items = metadata + kTableSize;
    put(items + 0, kBlockSize, 4);
    put(items + 4, kLeaveBlocksAllocated, 4);
    put(items + 8, virtual_size_, 8);
    put_derived_guid(items + 16, identity ^ 0x3);
    put(items + 32, sector_size_, 4);
    put(items + 36, sector_size_, 4);

    struct Item {
        uint32_t offset;
        uint32_t length;
        uint32_t flags;
    };
    constexpr Item layout[] = {
        {0, 8, kMetadataRequired},
        {8, 8, kMetadataRequired | kMetadataVirtualDisk},
        {16, 16, kMetadataRequired | kMetadataVirtualDisk},
        {32, 4, kMetadataRequired | kMetadataVirtualDisk},
        {36, 4, kMetadataRequired | kMetadataVirtualDisk},
    };
    uint8_t* entries = metadata + 32;
    for (size_t index = 0; index < std::size(layout); ++index) {
        uint8_t* entry = entries + index * 32;
        put_guid(entry, kMetadataGuids[index]);
        put(entry + 16, kTableSize + layout[index].offset, 4);
        put(entry + 20, layout[index].length, 4);
        put(entry + 24, layout[index].flags, 4);
    }

    uint8_t* bat = file + kBatOffset;
    for (uint64_t block = 0; block < blocks; ++block) {
        const uint64_t index = block + block / chunk_ratio;
        if (index >= bat_entries) {
            throw std::runtime_error("invalid generated BAT layout");
        }
        put(bat + index * 8, (data_start_ + block * kBlockSize) | kPayloadBlockFullyPresent, 8);
    }

    uint8_t* partition = mbr_.data() + 446;
    partition[1] = 0xfe;
    partition[2] = 0xff;
    partition[3] = 0xff;
    partition[4] = format.partitionType;
    partition[5] = 0xfe;
    partition[6] = 0xff;
    partition[7] = 0xff;
    put(partition + 8, kPartitionOffset / sector_size_, 4);
    put(partition + 12, payload_size_ / sector_size_, 4);
    put(mbr_.data() + 440, static_cast<uint32_t>(identity) | 1u, 4);
    mbr_[510] = 0x55;
    mbr_[511] = 0xaa;
}

Vhdx::~Vhdx() = default;

uint64_t Vhdx::size() const {
    return data_start_ + virtual_size_;
}


bool Vhdx::read(uint64_t offset, void* data, size_t length) const {
    if (offset > size() || length > size() - offset) {
        return false;
    }
    auto* out = static_cast<uint8_t*>(data);
    const uint64_t end = offset + length;
    for (uint64_t position = offset; position < end;) {
        uint8_t* target = out + (position - offset);
        uint64_t next = end;
        if (position < data_start_) {
            next = std::min(end, data_start_);
            std::memcpy(target, prefix_.data() + position, static_cast<size_t>(next - position));
        } else if (position < payload_start_) {
            next = std::min(end, payload_start_);
            std::memset(target, 0, static_cast<size_t>(next - position));
            const uint64_t disk_offset = position - data_start_;
            if (disk_offset < mbr_.size()) {
                std::memcpy(target, mbr_.data() + disk_offset,
                    static_cast<size_t>(std::min<uint64_t>(next - position, mbr_.size() - disk_offset)));
            }
        } else if (position < payload_start_ + payload_size_) {
            next = std::min(end, payload_start_ + payload_size_);
            if (!image_->read(position - payload_start_, target, static_cast<size_t>(next - position))) {
                return false;
            }
        } else {
            next = std::min(end, size());
            std::memset(target, 0, static_cast<size_t>(next - position));
        }
        position = next;
    }
    return true;
}

}
