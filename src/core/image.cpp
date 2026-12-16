#include "core/image.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <vector>

#include "core/cipher.h"
#include "core/format.h"
#include "core/window.h"

namespace sgfscrypt {
namespace {

class File
{
public:
    explicit File(const std::wstring& path)
    {
        handle_ = CreateFileW(path.c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE)
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "failed to open image");
        LARGE_INTEGER size = {};
        if (!GetFileSizeEx(handle_, &size)) {
            const auto status = GetLastError();
            CloseHandle(handle_);
            throw std::system_error(static_cast<int>(status), std::system_category(), "failed to query image size");
        }
        size_ = static_cast<uint64_t>(size.QuadPart);
    }

    ~File()
    {
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
    }

    File(const File&) = delete;
    File& operator=(const File&) = delete;

    uint64_t size() const noexcept { return size_; }

    void read_at(uint64_t offset, void* buffer, size_t length) const
    {
        static thread_local std::unique_ptr<void, decltype(&CloseHandle)> event(CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandle);
        if (!event) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "create read event");

        auto* out = static_cast<uint8_t*>(buffer);
        size_t remaining = length;
        while (remaining != 0)
        {
            const DWORD requested = static_cast<DWORD>(std::min<size_t>(remaining, 0x40000000u));
            OVERLAPPED request{};
            request.Offset = static_cast<DWORD>(offset);
            request.OffsetHigh = static_cast<DWORD>(offset >> 32);
            request.hEvent = event.get();
            if (!ReadFile(handle_, out, requested, nullptr, &request))
            {
                const DWORD error = GetLastError();
                if (error != ERROR_IO_PENDING)
                    throw std::system_error(static_cast<int>(error), std::system_category(), "failed to read image");
            }
            DWORD done = 0;
            if (!GetOverlappedResult(handle_, &request, &done, TRUE))
                throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "failed to read image");
            if (done == 0 || done > requested)
                throw std::runtime_error("unexpected end of image");
            out += done;
            offset += done;
            remaining -= done;
        }
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    uint64_t size_ = 0;
};

void read_header(const File& file, std::array<uint8_t, format::header_size>& header)
{
    if (file.size() < format::header_size)
        throw std::runtime_error("invalid image size");
    file.read_at(0, header.data(), header.size());
}

void scratch(size_t length, std::vector<uint8_t>& local, uint8_t*& data)
{
    constexpr size_t retained_limit = 1u << 20;
    static thread_local std::vector<uint8_t> retained;
    if (length > retained_limit)
    {
        local.resize(length);
        data = local.data();
        return;
    }
    if (retained.size() < length) retained.resize(length);
    data = retained.data();
}

}

struct Image::Impl
{
    File file;
    format::Header header;
    Metadata meta;
    std::array<uint8_t, 16> iv;
    std::unique_ptr<Cipher> cipher;

    Impl(const std::wstring& path, const Key& key)
        : file(path)
    {
        std::array<uint8_t, format::header_size> encrypted;
        read_header(file, encrypted);
        header = format::parse_header(encrypted.data());
        if (header.offset > file.size() || header.size > file.size() - header.offset)
            throw std::runtime_error("payload range is outside the image");

        std::array<uint8_t, format::signature_size> signature;
        file.read_at(format::signature_offset, signature.data(), signature.size());
        std::vector<uint8_t> region(format::region_size);
        file.read_at(format::region_offset, region.data(), region.size());
        format::Hmac hmac;
        hmac.update(region.data(), region.size());
        if (hmac.finish() != signature)
            throw std::runtime_error("image HMAC validation failed");

        meta = format::build_metadata(header);
        iv = format::payload_iv(header, key.iv);
        cipher = std::make_unique<Cipher>(key.key);
    }
};

Image::Image(const std::wstring& path, const Key& key)
    : impl_(std::make_unique<Impl>(path, key))
{
}

Image::~Image() = default;

const Metadata& Image::metadata() const noexcept
{
    return impl_->meta;
}

uint64_t Image::size() const noexcept
{
    return impl_->header.size;
}

bool Image::read(uint64_t offset, void* data, size_t length) const noexcept
{
    if (length == 0) return true;
    if (data == nullptr) return false;

    try
    {
        const auto window = sgfscrypt::window(impl_->header.size, offset, length);
        if (!window) return false;

        std::vector<uint8_t> local;
        uint8_t* blocks = nullptr;
        scratch(window->length, local, blocks);
        impl_->file.read_at(impl_->header.offset + window->offset, blocks, window->length);
        impl_->cipher->decrypt(impl_->iv.data(), window->offset, blocks, window->length);
        memcpy(data, blocks + window->lead, length);
        return true;
    }
    catch (const std::exception&)
    {
        return false;
    }
}

Metadata inspect(const std::wstring& path)
{
    File file(path);
    std::array<uint8_t, format::header_size> encrypted;
    read_header(file, encrypted);
    const format::Header header = format::parse_header(encrypted.data());
    return format::build_metadata(header);
}

}
