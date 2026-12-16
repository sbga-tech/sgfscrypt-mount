#pragma once

#include <cstddef>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sgfscrypt {

class Image;

struct VhdxFormat {
    uint32_t sectorSize = 0;
    uint8_t partitionType = 0;
    std::string name;
};

std::string boot_format(const uint8_t* boot, size_t length, VhdxFormat& format);

class Vhdx {
public:
    explicit Vhdx(std::shared_ptr<Image> image);
    ~Vhdx();

    uint64_t size() const;
    bool read(uint64_t offset, void* data, size_t length) const;

private:
    std::shared_ptr<Image> image_;
    uint64_t payload_size_ = 0;
    uint32_t sector_size_ = 0;
    std::vector<uint8_t> prefix_;
    std::array<uint8_t, 512> mbr_{};
    uint64_t data_start_ = 0;
    uint64_t virtual_size_ = 0;
    uint64_t payload_start_ = 0;
};

}
