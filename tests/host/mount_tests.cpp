#include "host/mounts.h"
#include "host/server.h"
#include "disk/disk.h"
#include "disk/vhdx.h"
#include <doctest/doctest.h>
#include <fixture/fixture.h>
#include <testutil.h>
#include <virtdisk.h>
#include <fstream>

using namespace host;
using namespace sgfscrypt::fixture;
using sgfscrypt::test::TempDir;

TEST_CASE("On-demand exit counts only the time without mounts") {
    Lifetime host(HostMode::OnDemand, 1000);
    CHECK(host.wait_time(true, 30999) == 1);
    CHECK(host.wait_time(true, 31000) == 0);
    CHECK(host.wait_time(false, 60000) == INFINITE);
    host.last_unmounted(60000);
    CHECK(host.wait_time(true, 89999) == 1);
    CHECK(host.wait_time(true, 90000) == 0);
}

TEST_CASE("A manual start or promotion survives the last unmount without changing installed mode") {
    for (const auto mode : {HostMode::OnDemand, HostMode::Manual, HostMode::Installed}) {
        Lifetime host(mode, 0);
        if (mode != HostMode::OnDemand) CHECK(host.wait_time(true, 30000) == INFINITE);
        host.keep_running();
        host.keep_running();
        host.last_unmounted(50000);
        CHECK(host.wait_time(true, 80000) == INFINITE);
        CHECK(host.mode() == (mode == HostMode::Installed ? HostMode::Installed : HostMode::Manual));
    }
}

TEST_CASE("An update can be inspected as an image without its base") {
    TempDir dir;
    Spec base;
    base.version.major = 1;
    auto patch = base;
    patch.index = 1;
    patch.base = base.version;
    patch.version.minor = 2;
    const auto path = dir.path() / "update.app";
    const auto a = dir.path() / "a.app";
    const auto b = dir.path() / "b.app";
    write(path, build(patch));
    const auto header = sgfscrypt::inspect(path);
    auto request = parse_request({{"image", text(path)}});
    const auto absent = resolve(request, header);
    REQUIRE(absent.missing);
    CHECK(absent.missing->version == "1.00.00");
    CHECK(absent.missing->choices.empty());
    auto image = parse_request({{"image", text(path)}, {"mode", "image"}});
    CHECK_FALSE(resolve(image, header).missing);
    write(a, build(base));
    CHECK(resolve(request, header).parents == Paths{a});
    write(b, build(base));
    auto ambiguous = resolve(request, header);
    REQUIRE(ambiguous.missing);
    CHECK(ambiguous.missing->choices.size() == 2);
    request.candidates = {b};
    CHECK(resolve(request, header).parents == Paths{b});
    request.parents = {a};
    CHECK(resolve(request, header).parents == Paths{a});
    request.parents = {path};
    CHECK_THROWS_AS(resolve(request, header), std::invalid_argument);
}

TEST_CASE("Suggested folders reflect the image identity, build and mount mode") {
    TempDir dir;
    const auto path = dir.path() / "unrelated name.pack";
    auto request = parse_request({{"image", text(path)}});
    sgfscrypt::Metadata meta{};
    meta.type = "pack";
    meta.platform = "ZZ01";
    meta.version = "79.01.01";
    meta.date = "2025-02-03T04:05:06";
    auto paths = destinations(request, &meta);
    CHECK(paths.preferred.filename() == L"ZZ01_0079.01.01");
    CHECK(paths.alternate.filename() == L"ZZ01_0079.01.01_20250203040506");
    request.imageOnly = true;
    CHECK(destinations(request, &meta).preferred.filename() == L"ZZ01_0079.01.01_Image");
    request.imageOnly = false;
    meta.type = "app";
    meta.game = "ZZ02";
    CHECK(destinations(request, &meta).preferred.filename() == L"ZZ02_79.01.01");
    meta.type = "opt";
    meta.version = "A001";
    CHECK(destinations(request, &meta).preferred.filename() == L"ZZ02_A001");
    meta.version = "../X";
    CHECK(destinations(request, &meta).preferred.filename() == L"ZZ02_.._X");
}

TEST_CASE("Pack info reports the header platform without an empty game identifier") {
    TempDir dir;
    const auto path = dir.path() / "renamed.pack";
    Spec pack;
    pack.type = "pack";
    for (auto [platform, game] : {std::pair{"ACA", "----"}, std::pair{"AAV", "    "}}) {
        pack.platform = platform;
        pack.game = game;
        write(path, build(pack));
        const auto fields = info(parse_request({{"image", text(path)}})).at("info");
        CHECK(fields.at("platform") == platform);
        CHECK_FALSE(fields.contains("game"));
    }
}

TEST_CASE("Pack parents follow platform, timestamp and nearest-to-base dependencies") {
    TempDir dir;
    auto extra = dir.path() / "search";
    std::filesystem::create_directory(extra);
    Spec disk;
    disk.type = "pack";
    disk.version.major = 1;
    const auto base = extra / "base.pack";
    const auto update = dir.path() / "update.pack";
    const auto top = dir.path() / "latest.pack";
    write(base, build(disk));
    auto other = disk;
    other.version.day++;
    write(extra / "other.pack", build(other));
    other = disk;
    other.platform = "DIFF";
    write(extra / "different.pack", build(other));
    disk.index++;
    disk.base = disk.version;
    disk.version.minor++;
    write(update, build(disk));
    disk.index++;
    disk.base = disk.version;
    disk.version.minor++;
    write(top, build(disk));
    auto request = parse_request({{"image", text(top)}, {"search", {text(extra)}}});
    const auto resolved = resolve(request, sgfscrypt::inspect(top));
    const Paths expected{base, update};
    CHECK(resolved.parents == expected);
    CHECK_FALSE(resolved.missing);
}

TEST_CASE("Internal VHD discovery distinguishes ordinary files, indexed disks and ambiguity") {
    TempDir dir;
    auto root = dir.path();
    std::filesystem::create_directory(root / "vhd");
    write(root / "ordinary.txt", {1});
    CHECK(internal_disk(root, 0, {}).empty());
    auto inner = root / "vhd" / "internal_1.vhd";
    write(inner, {2});
    CHECK(internal_disk(root, 1, {}) == inner);
    auto second = root / "Data.VHDX";
    write(second, {3});
    CHECK(internal_disk(root, 1, {}) == inner);
    CHECK_THROWS_AS(internal_disk(root, 0, {}), ChoiceRequired);
    CHECK(internal_disk(root, 0, "data.vhdx") == second);
    CHECK_THROWS_AS(internal_disk(root, 0, "../outside.vhd"), std::invalid_argument);
}

TEST_CASE("Windows opens generated VHDX files with the detected sector size") {
    TempDir dir;
    struct Format { const char* name; const char* type; const char* signature; int offset; unsigned sector; };
    for (const auto& f : {Format{"NTFS", "app", "NTFS    ", 3, 4096}, Format{"NTFS", "pack", "NTFS    ", 3, 512},
        Format{"exFAT", "opt", "EXFAT   ", 3, 4096}, Format{"FAT12", "opt", "FAT12   ", 54, 512},
        Format{"FAT16", "opt", "FAT16   ", 54, 512}, Format{"FAT32", "opt", "FAT32   ", 82, 512}}) {
        CAPTURE(f.name);
        Spec spec;
        spec.type = f.type;
        auto& boot = spec.payload;
        memcpy(boot.data() + f.offset, f.signature, 8);
        boot[11] = 0;
        boot[12] = static_cast<uint8_t>(f.sector >> 8);
        boot[108] = 12;
        boot[510] = 0x55;
        boot[511] = 0xaa;
        const auto input = dir.path() / (std::string("test.") + f.type);
        write(input, build(spec));
        auto image = std::make_shared<sgfscrypt::Image>(input, spec.key);
        CHECK(sgfscrypt::Disk::filesystem(*image) == f.name);
        sgfscrypt::Vhdx disk(image);
        const auto file = dir.path() / "image.vhdx";
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        std::vector<uint8_t> buffer(1 << 20);
        for (uint64_t offset = 0; offset < disk.size(); offset += buffer.size()) {
            REQUIRE(disk.read(offset, buffer.data(), buffer.size()));
            out.write(reinterpret_cast<char*>(buffer.data()), buffer.size());
        }
        out.close();
        REQUIRE(out.good());
        CHECK_FALSE(disk.read(disk.size(), buffer.data(), 1));
        VIRTUAL_STORAGE_TYPE type{};
        OPEN_VIRTUAL_DISK_PARAMETERS open{};
        open.Version = OPEN_VIRTUAL_DISK_VERSION_2;
        open.Version2.ReadOnly = TRUE;
        HANDLE raw = nullptr;
        REQUIRE(OpenVirtualDisk(&type, file.c_str(), VIRTUAL_DISK_ACCESS_NONE, OPEN_VIRTUAL_DISK_FLAG_NONE, &open, &raw) == ERROR_SUCCESS);
        Handle attached(raw);
        GET_VIRTUAL_DISK_INFO info{};
        info.Version = GET_VIRTUAL_DISK_INFO_SIZE;
        ULONG size = sizeof(info);
        REQUIRE(GetVirtualDiskInformation(raw, &size, &info, nullptr) == ERROR_SUCCESS);
        CHECK(info.Size.SectorSize == f.sector);
        const auto start = disk.size() - info.Size.VirtualSize + (1u << 20);
        REQUIRE(disk.read(start - 1, buffer.data(), spec.payload.size() + 2));
        CHECK(buffer[0] == 0);
        CHECK(std::equal(boot.begin(), boot.end(), buffer.begin() + 1));
        CHECK(buffer[spec.payload.size() + 1] == 0);
    }
}
