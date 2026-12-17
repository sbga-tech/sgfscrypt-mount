#pragma once

#include <windows.h>
#include <memory>
#include <string>

namespace sgfscrypt {

class Image;

std::wstring volume_for_disk(HANDLE attachedVhd);

class Disk {
public:
    explicit Disk(std::shared_ptr<Image> image);
    ~Disk();

    const std::wstring& volume() const;
    static void require_runtime();
    static std::string filesystem(Image& image);

private:
    struct State;
    std::unique_ptr<State> state_;
};

}
