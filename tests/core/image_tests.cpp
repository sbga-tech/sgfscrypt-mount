#include <fixture/fixture.h>
#include <doctest/doctest.h>

#include "core/format.h"
#include "core/image.h"
#include "core/window.h"
#include "testutil.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

namespace {

using namespace sgfscrypt;
using namespace sgfscrypt::fixture;
using sgfscrypt::test::TempDir;

std::vector<uint8_t> sparse_plain()
{
    auto expected = plain(format::block * 4);
    std::fill(expected.begin() + format::block, expected.begin() + format::block * 2, uint8_t{0});
    return expected;
}

}

DOCTEST_TEST_SUITE("core.image")
{
DOCTEST_TEST_CASE("Read windows align and crop ranges without overflow")
{
    const auto first = window(0x2000, 1, 17);
    DOCTEST_REQUIRE_MESSAGE((first && first->offset == 0 && first->length == format::block && first->lead == 1),
        "aligned read window matches driver crop geometry");
    const auto second = window(0x2000, 4090, 29);
    DOCTEST_REQUIRE_MESSAGE((second && second->offset == 0 && second->length == format::block * 2 && second->lead == 4090),
        "cross-block read window rounds to both logical blocks");
    DOCTEST_REQUIRE_MESSAGE((!window(0x2000, 0x2000, 1) && !window(0x2000, UINT64_MAX, 1) &&
        !window(0x2000, 0, UINT64_MAX) && !window(0x2001, 0x2000, 1) && !window(0x2000, 0, 0)),
        "read window rejects EOF, overflow, zero length and unrepresentable length");
}

DOCTEST_TEST_CASE("Metadata and wire headers preserve fixed and timestamp-derived IVs")
{
    const Key key = default_key();
    const auto expected = sparse_plain();
    TempDir directory;
    for (bool dynamic : {false, true})
    {
        DOCTEST_CAPTURE(dynamic);
        Spec spec;
        spec.dynamic = dynamic;
        spec.version.major = 1;
        spec.version.minor = 2;
        spec.version.patch = 3;
        spec.payload = expected;
        auto image = build(spec);
        const auto path = directory.path() / (dynamic ? L"dynamic.app" : L"fixed.app");
        write(path, image);

        const auto metadata = inspect(path);
        DOCTEST_CHECK(metadata.type == "app");
        DOCTEST_CHECK(metadata.selector == "TEST");
        DOCTEST_CHECK(metadata.game == "TEST");
        DOCTEST_CHECK(metadata.platform == "TEST");
        DOCTEST_CHECK(metadata.version == "1.02.03");
        DOCTEST_CHECK(metadata.date == "2026-09-22T12:34:56");
        DOCTEST_CHECK(metadata.base.empty());
        DOCTEST_CHECK(metadata.baseDate.empty());
        DOCTEST_CHECK(metadata.index == 0);
        DOCTEST_CHECK(metadata.size == expected.size());

        const auto header = format::parse_header(image.data());
        DOCTEST_CHECK(header.offset == 0x200000);
        DOCTEST_CHECK(header.size == expected.size());
        auto effective_iv = key.iv;
        if (dynamic)
        {
            const auto hash = hex("de36fd354e21d4723c217fb3840ed13d");
            for (size_t n = 0; n < 16; ++n)
                effective_iv[n] = static_cast<uint8_t>(effective_iv[n] + hash[n]);
        }
        DOCTEST_CHECK(format::payload_iv(header, key.iv) == effective_iv);

        Image reader(path, key);
        std::vector<uint8_t> actual(expected.size());
        REQUIRE(reader.read(0, actual.data(), actual.size()));
        DOCTEST_CHECK(actual == expected);
    }
}

DOCTEST_TEST_CASE("Authenticated fixed and dynamic images support exact concurrent range reads")
{
    const Key key = default_key();
    const auto expected = sparse_plain();
    TempDir directory;
    for (bool dynamic : {false, true})
    {
        DOCTEST_CAPTURE(dynamic);
        Spec spec;
        spec.dynamic = dynamic;
        spec.payload = expected;
        auto image = build(spec);
        const auto path = directory.path() / (dynamic ? L"dynamic.app" : L"fixed.app");
        write(path, image);

        Image reader(path, key);
        DOCTEST_REQUIRE_MESSAGE((reader.metadata().selector == "TEST" && reader.size() == expected.size()),
            "open authenticated synthetic image");
        std::vector<uint8_t> actual(expected.size());
        DOCTEST_REQUIRE_MESSAGE((reader.read(0, actual.data(), actual.size()) && actual == expected),
            "integrated full payload read");
        for (const auto range : {std::pair<size_t, size_t>{1, 17}, {4090, 29}, {8190, 37}, {16383, 1}, {4001, 11000}})
        {
            actual.assign(range.second, 0xff);
            DOCTEST_REQUIRE_MESSAGE((reader.read(range.first, actual.data(), actual.size()) &&
                std::equal(actual.begin(), actual.end(), expected.begin() + range.first)),
                "unaligned/cross-block/EOF read");
        }
        DOCTEST_REQUIRE_MESSAGE((!reader.read(expected.size(), actual.data(), 1) &&
            !reader.read(UINT64_MAX, actual.data(), 1) &&
            !reader.read(0, nullptr, 1) && reader.read(UINT64_MAX, nullptr, 0)),
            "integrated boundary rejection / empty read unchanged");
        std::atomic<bool> ok{true};
        std::vector<std::thread> threads;
        for (int n = 0; n < 8; ++n)
        {
            threads.emplace_back([&]
            {
                std::vector<uint8_t> data(expected.size());
                for (int iteration = 0; iteration < 30; ++iteration)
                    if (!reader.read(0, data.data(), data.size()) || data != expected) ok = false;
            });
        }
        for (auto& thread : threads) thread.join();
        DOCTEST_REQUIRE_MESSAGE((ok), "concurrent integrated image reads");

        std::vector<uint8_t> reopened_data(expected.size());
        Image reopened(path, key);
        DOCTEST_REQUIRE_MESSAGE((reopened.size() == expected.size() &&
            reopened.read(0, reopened_data.data(), reopened_data.size()) && reopened_data == expected),
            "reopened image reads the payload");

        image[format::region_offset] ^= 1;
        const auto bad_hmac = directory.path() / (dynamic ? L"dynamic-bad-hmac.app" : L"fixed-bad-hmac.app");
        write(bad_hmac, image);
        DOCTEST_CHECK_THROWS_AS(Image(bad_hmac, key), std::runtime_error);
        DOCTEST_CHECK(inspect(bad_hmac).size == expected.size());
    }
}

DOCTEST_TEST_CASE("CRC failure rejects the image")
{
    TempDir directory;
    Spec spec;
    spec.badCrc = true;
    spec.payload = sparse_plain();
    const auto path = directory.path() / L"bad-crc.app";
    write(path, build(spec));
    DOCTEST_CHECK_THROWS_AS(inspect(path), std::runtime_error);
    DOCTEST_CHECK_THROWS_AS(Image(path, default_key()), std::runtime_error);
}

DOCTEST_TEST_CASE("Path replacement cannot mix an opened header with another payload")
{
    TempDir directory;
    const auto expected = sparse_plain();
    Spec original;
    original.payload = expected;
    Spec replacement;
    replacement.dynamic = true;
    replacement.payload = expected;
    replacement.payload[0] ^= 0x7f;
    const auto original_path = directory.path() / L"identity.app";
    const auto replacement_path = directory.path() / L"identity-replacement.app";
    const auto retained_path = directory.path() / L"identity-retained.app";
    write(original_path, build(original));
    write(replacement_path, build(replacement));

    Image reader(original_path, default_key());
    REQUIRE(MoveFileExW(original_path.c_str(), retained_path.c_str(), 0) != FALSE);
    REQUIRE(MoveFileExW(replacement_path.c_str(), original_path.c_str(), 0) != FALSE);
    std::vector<uint8_t> bytes(expected.size());
    DOCTEST_REQUIRE_MESSAGE((reader.read(0, bytes.data(), bytes.size()) && bytes == expected),
        "header and payload stay bound to the same opened file after pathname replacement");

    Image replaced(original_path, default_key());
    std::vector<uint8_t> replacement_bytes(replacement.payload.size());
    DOCTEST_REQUIRE_MESSAGE((replaced.read(0, replacement_bytes.data(), replacement_bytes.size()) &&
        replacement_bytes == replacement.payload), "new open sees the replacement file");
}

DOCTEST_TEST_CASE("Malformed sector geometry rejects underflow and multiplication overflow")
{
    TempDir directory;
    const auto expected = sparse_plain();
    Spec spec;
    spec.payload = expected;
    const auto valid_image = build(spec);

    struct InvalidGeometry { uint64_t sectors, size, offset; const char* name; };
    const uint64_t wrap = uint64_t{1} << 55;
    const InvalidGeometry invalid[] = {
        {4128, 0, 4096, "zero-sector"},
        {4128, 512, wrap + 4096, "subtraction-underflow"},
        {wrap + 4128, 512, wrap + 4096, "offset-overflow"},
        {wrap + 4128, 512, 4096, "length-overflow"},
        {UINT64_MAX, 2, UINT64_MAX / 2, "total-overflow"},
    };
    for (const auto& geometry : invalid)
    {
        DOCTEST_CAPTURE(geometry.name);
        const auto header = geometry_header(geometry.sectors, geometry.size, geometry.offset);
        DOCTEST_CHECK_THROWS_AS(format::parse_header(header.data()), std::runtime_error);
        auto malformed = valid_image;
        std::copy(header.begin(), header.end(), malformed.begin());
        const auto path = directory.path() / (std::string(geometry.name) + ".app");
        write(path, malformed);
        DOCTEST_CHECK_THROWS_AS(inspect(path), std::runtime_error);
        DOCTEST_CHECK_THROWS_AS(Image(path, default_key()), std::runtime_error);
    }
}

DOCTEST_TEST_CASE("Empty and largest nonoverflowing header geometries remain representable")
{
    TempDir directory;
    unsigned index = 0;
    for (const auto valid : {std::array<uint64_t, 3>{4128, 512, 4096},
        {516, 4096, 512}, {4096, 512, 4096}, {UINT64_MAX / 512, 512, 0}})
    {
        DOCTEST_CAPTURE(index);
        const auto header = geometry_header(valid[0], valid[1], valid[2]);
        const auto parsed = format::parse_header(header.data());
        DOCTEST_CHECK(parsed.offset == valid[2] * valid[1]);
        DOCTEST_CHECK(parsed.size == (valid[0] - valid[2]) * valid[1]);

        const auto path = directory.path() / (L"geometry-" + std::to_wstring(index++) + L".app");
        write(path, header);
        const auto metadata = inspect(path);
        DOCTEST_CHECK(metadata.size == (valid[0] - valid[2]) * valid[1]);
    }

    Spec empty;
    empty.payload.clear();
    const auto empty_path = directory.path() / L"empty.app";
    write(empty_path, build(empty));
    Image reader(empty_path, default_key());
    const uint8_t byte = 0x11;
    DOCTEST_CHECK(reader.size() == 0);
    DOCTEST_CHECK(reader.metadata().size == 0);
    DOCTEST_CHECK(reader.read(0, nullptr, 0));
    DOCTEST_CHECK_FALSE(reader.read(0, const_cast<uint8_t*>(&byte), 1));
}

DOCTEST_TEST_CASE("Metadata reports pack, option, index and base timestamps")
{
    TempDir directory;
    const Key key = default_key();
    const auto payload = plain(format::block * 2);

    Spec pack;
    pack.type = "pack";
    pack.game = "GAME";
    pack.platform = "WIN";
    pack.index = 7;
    pack.version.year = 2025;
    pack.version.month = 1;
    pack.version.day = 2;
    pack.version.hour = 3;
    pack.version.minute = 4;
    pack.version.second = 5;
    pack.version.major = 7;
    pack.version.minor = 8;
    pack.version.patch = 9;
    pack.base.year = 2024;
    pack.base.month = 12;
    pack.base.day = 31;
    pack.base.hour = 23;
    pack.base.minute = 59;
    pack.base.second = 58;
    pack.base.major = 2;
    pack.base.minor = 1;
    pack.base.patch = 0;
    pack.payload = payload;
    const auto pack_path = directory.path() / L"pack.pack";
    write(pack_path, build(pack));
    const auto pack_meta = inspect(pack_path);
    DOCTEST_CHECK(pack_meta.type == "pack");
    DOCTEST_CHECK(pack_meta.selector == "PACK");
    DOCTEST_CHECK(pack_meta.game == "GAME");
    DOCTEST_CHECK(pack_meta.platform == "WIN");
    DOCTEST_CHECK(pack_meta.version == "7.08.09");
    DOCTEST_CHECK(pack_meta.date == "2025-01-02T03:04:05");
    DOCTEST_CHECK(pack_meta.base == "2.01.00");
    DOCTEST_CHECK(pack_meta.baseDate == "2024-12-31T23:59:58");
    DOCTEST_CHECK(pack_meta.index == 7);
    DOCTEST_CHECK(pack_meta.size == payload.size());
    Image pack_reader(pack_path, key);
    std::vector<uint8_t> actual(payload.size());
    REQUIRE(pack_reader.read(0, actual.data(), actual.size()));
    DOCTEST_CHECK(actual == payload);

    Spec opt;
    opt.type = "opt";
    opt.game = "AB";
    opt.platform = "PC";
    opt.index = 3;
    opt.payload = payload;
    const auto opt_path = directory.path() / L"opt.opt";
    write(opt_path, build(opt));
    const auto opt_meta = inspect(opt_path);
    DOCTEST_CHECK(opt_meta.type == "opt");
    DOCTEST_CHECK(opt_meta.selector == "OPT");
    DOCTEST_CHECK(opt_meta.game == "AB");
    DOCTEST_CHECK(opt_meta.platform == "PC");
    DOCTEST_CHECK(opt_meta.base.empty());
    DOCTEST_CHECK(opt_meta.baseDate.empty());
    DOCTEST_CHECK(opt_meta.index == 3);
    Image opt_reader(opt_path, key);
    REQUIRE(opt_reader.read(0, actual.data(), actual.size()));
    DOCTEST_CHECK(actual == payload);

    Spec app;
    app.game = "AB";
    app.platform = "PC";
    app.payload = payload;
    const auto app_path = directory.path() / L"short.app";
    write(app_path, build(app));
    const auto app_meta = inspect(app_path);
    DOCTEST_CHECK(app_meta.type == "app");
    DOCTEST_CHECK(app_meta.selector == "AB");
    DOCTEST_CHECK(app_meta.game == "AB");
    DOCTEST_CHECK(app_meta.platform == "PC");

    Spec pack_no_base;
    pack_no_base.type = "pack";
    pack_no_base.payload = payload;
    const auto pack_no_base_path = directory.path() / L"pack-no-base.pack";
    write(pack_no_base_path, build(pack_no_base));
    const auto pack_no_base_meta = inspect(pack_no_base_path);
    DOCTEST_CHECK(pack_no_base_meta.base.empty());
    DOCTEST_CHECK(pack_no_base_meta.baseDate.empty());
}

DOCTEST_TEST_CASE("Inspect validates headers without a key")
{
    TempDir directory;
    const Key key = default_key();
    Spec spec;
    spec.payload = sparse_plain();
    const auto image = build(spec);

    const auto tiny = directory.path() / L"tiny.app";
    write(tiny, std::vector<uint8_t>(100, 0));
    DOCTEST_CHECK_THROWS_AS(inspect(tiny), std::runtime_error);
    DOCTEST_CHECK_THROWS_AS(Image(tiny, key), std::runtime_error);

    const auto missing = directory.path() / L"missing.app";
    DOCTEST_CHECK_THROWS_AS(inspect(missing), std::system_error);
    DOCTEST_CHECK_THROWS_AS(Image(missing, key), std::system_error);

    auto corrupt = image;
    corrupt[100] ^= 1;
    const auto corrupt_path = directory.path() / L"corrupt.app";
    write(corrupt_path, corrupt);
    DOCTEST_CHECK_THROWS_AS(inspect(corrupt_path), std::runtime_error);
    DOCTEST_CHECK_THROWS_AS(Image(corrupt_path, key), std::runtime_error);

    auto truncated = image;
    truncated.resize(truncated.size() - 1);
    const auto short_path = directory.path() / L"short-payload.app";
    write(short_path, truncated);
    const auto metadata = inspect(short_path);
    DOCTEST_CHECK(metadata.size == spec.payload.size());
    DOCTEST_CHECK_THROWS_AS(Image(short_path, key), std::runtime_error);
}

DOCTEST_TEST_CASE("Random concurrent image reads return the requested byte ranges")
{
    TempDir directory;
    const Key key = default_key();
    const auto expected = sparse_plain();
    Spec spec;
    spec.payload = expected;
    const auto path = directory.path() / L"fixed.app";
    write(path, build(spec));
    Image reader(path, key);

    for (int workers : {1, 8})
    {
        std::atomic<bool> correct{true}, start{false};
        std::vector<std::thread> threads;
        for (int worker = 0; worker < workers; ++worker)
        {
            threads.emplace_back([&, worker]
            {
                while (!start.load()) std::this_thread::yield();
                std::vector<uint8_t> data(257);
                for (unsigned iteration = 0; iteration < 2000; ++iteration)
                {
                    const auto offset = (iteration * 817 + worker * 997) % (expected.size() - data.size());
                    if (!reader.read(offset, data.data(), data.size()) ||
                        !std::equal(data.begin(), data.end(), expected.begin() + offset))
                        correct = false;
                }
            });
        }
        start = true;
        for (auto& thread : threads) thread.join();
        DOCTEST_REQUIRE_MESSAGE((correct), "random concurrent image reads return the requested ranges");
    }
}

DOCTEST_TEST_CASE("Short backing reads preserve output and allow retry")
{
    TempDir directory;
    const Key key = default_key();
    const auto expected = sparse_plain();
    Spec spec;
    spec.payload = expected;
    const auto image = build(spec);
    const auto path = directory.path() / L"short-read.app";
    write(path, image);
    Image reader(path, key);

    HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    DOCTEST_REQUIRE(handle != INVALID_HANDLE_VALUE);
    LARGE_INTEGER position{};
    position.QuadPart = 0x200000 + 100;
    const bool truncated = SetFilePointerEx(handle, position, nullptr, FILE_BEGIN) && SetEndOfFile(handle);

    std::vector<uint8_t> small(257, 0xcc);
    std::vector<uint8_t> crossing(5000, 0xdd);
    const bool small_failed = !reader.read(0, small.data(), small.size()) &&
        std::all_of(small.begin(), small.end(), [](uint8_t byte) { return byte == 0xcc; });
    const bool crossing_failed = !reader.read(4000, crossing.data(), crossing.size()) &&
        std::all_of(crossing.begin(), crossing.end(), [](uint8_t byte) { return byte == 0xdd; });

    position.QuadPart = 0;
    DWORD written = 0;
    const bool restored = SetFilePointerEx(handle, position, nullptr, FILE_BEGIN) &&
        WriteFile(handle, image.data(), static_cast<DWORD>(image.size()), &written, nullptr) &&
        written == image.size();
    CloseHandle(handle);

    DOCTEST_REQUIRE_MESSAGE((truncated && small_failed && crossing_failed && restored),
        "short backing read and EOF leave caller output unchanged");
    DOCTEST_REQUIRE_MESSAGE((reader.read(0, small.data(), small.size()) &&
        std::equal(small.begin(), small.end(), expected.begin())), "retry after failure succeeds");
}

}
