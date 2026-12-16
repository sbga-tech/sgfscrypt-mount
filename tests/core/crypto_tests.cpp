#include <fixture/fixture.h>
#include <doctest/doctest.h>

#include "core/cipher.h"
#include "core/format.h"
#include "core/window.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <thread>
#include <vector>

namespace {

using namespace sgfscrypt;
using namespace sgfscrypt::fixture;

}

DOCTEST_TEST_SUITE("core.crypto")
{
DOCTEST_TEST_CASE("Cipher rejects invalid pointers, ranges and alignment")
{
    const Key key = default_key();
    Cipher cipher(key.key);
    std::vector<uint8_t> scratch(format::block, 1);
    const uint8_t* iv = key.iv.data();
    DOCTEST_REQUIRE_MESSAGE((cipher.decrypt(iv, 0, nullptr, 0), true), "empty decrypt succeeds");
    DOCTEST_REQUIRE_MESSAGE((
        [&] { try { cipher.decrypt(nullptr, 0, scratch.data(), format::block); } catch (const std::invalid_argument&) { return true; } return false; }() &&
        [&] { try { cipher.decrypt(iv, 1, scratch.data(), format::block); } catch (const std::invalid_argument&) { return true; } return false; }() &&
        [&] { try { cipher.decrypt(iv, 0, scratch.data(), format::block - 1); } catch (const std::invalid_argument&) { return true; } return false; }() &&
        [&] { try { cipher.decrypt(iv, UINT64_MAX - format::block + 1, scratch.data(), format::block); } catch (const std::invalid_argument&) { return true; } return false; }() &&
        [&] { try { cipher.decrypt(iv, 0, nullptr, format::block); } catch (const std::invalid_argument&) { return true; } return false; }()),
        "invalid pointers or ranges are rejected");
}

DOCTEST_TEST_CASE("CRC agrees with independent bitwise oracle under concurrent initialization")
{
    const auto input = plain(65537);
    const uint32_t expected = reference_crc(input.data(), input.size());
    std::atomic<bool> correct{true}, start{false};
    std::vector<std::thread> workers;
    for (unsigned worker = 0; worker < 24; ++worker)
    {
        workers.emplace_back([&]
        {
            while (!start.load()) std::this_thread::yield();
            for (unsigned iteration = 0; iteration < 40; ++iteration)
            {
                if (format::crc32(input.data(), input.size()) != expected) correct = false;
            }
        });
    }
    start = true;
    for (auto& worker : workers) worker.join();
    DOCTEST_REQUIRE_MESSAGE((correct), "CRC matches oracle from every worker");
}

DOCTEST_TEST_CASE("AES-128 CBC matches NIST SP 800-38A")
{
    const Key key = default_key();
    Cipher cipher(key.key);
    auto nist = hex("7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"
        "73bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7");
    const auto nist_plain = hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
        "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710");
    nist.resize(format::block, 0x5a);
    cipher.decrypt(key.iv.data(), 0, nist.data(), nist.size());
    DOCTEST_REQUIRE_MESSAGE((std::equal(nist_plain.begin(), nist_plain.end(), nist.begin())),
        "NIST AES128 CBC known answer");
}

DOCTEST_TEST_CASE("Per-block IVs, high offsets and sparse ciphertext match independent encryption")
{
    const Key key = default_key();
    Cipher cipher(key.key);
    for (uint64_t offset : {0ull, 4096ull, 0x100003000ull, 0x123456789abcd000ull})
    {
        auto expected = plain(format::block * 9);
        auto encrypted = encrypt_blocks(expected, offset, key.iv.data(), key);
        std::fill(encrypted.begin() + format::block * 3, encrypted.begin() + format::block * 4, uint8_t{0});
        std::fill(expected.begin() + format::block * 3, expected.begin() + format::block * 4, uint8_t{0});
        cipher.decrypt(key.iv.data(), offset, encrypted.data(), encrypted.size());
        DOCTEST_REQUIRE_MESSAGE((encrypted == expected), "independent encryption round trip / sparse block / offset");
        const auto actual = format::block_iv(offset, key.iv.data());
        const auto driver = driver_iv(offset, key.iv.data());
        DOCTEST_REQUIRE_MESSAGE((actual == driver), "driver IV byte mapping");
    }
    for (size_t position : {size_t(0), size_t(7), size_t(8), size_t(4095)})
    {
        std::vector<uint8_t> original(format::block, 0);
        original[position] = 1;
        auto current = original;
        cipher.decrypt(key.iv.data(), 4096, current.data(), current.size());
        const auto reencrypted = encrypt_blocks(current, 4096, key.iv.data(), key);
        DOCTEST_REQUIRE_MESSAGE((current != original && reencrypted == original),
            "almost-zero ciphertext is not skipped and decrypts correctly");
    }
    std::vector<uint8_t> zero(format::block * 5, 0);
    cipher.decrypt(key.iv.data(), 4096, zero.data(), zero.size());
    DOCTEST_REQUIRE_MESSAGE((std::all_of(zero.begin(), zero.end(), [](uint8_t c) { return !c; })),
        "all-zero blocks unchanged");
}

DOCTEST_TEST_CASE("Concurrent readers exceed the idle cipher lease cap")
{
    const Key key = default_key();
    Cipher cipher(key.key);
    const auto source = plain(format::block * 16);
    const auto encrypted = encrypt_blocks(source, 0, key.iv.data(), key);
    std::atomic<bool> correct{true}, start{false};
    std::vector<std::thread> workers;
    for (int n = 0; n < 24; ++n)
    {
        workers.emplace_back([&]
        {
            while (!start.load()) std::this_thread::yield();
            for (int iteration = 0; iteration < 60; ++iteration)
            {
                auto data = encrypted;
                try
                {
                    cipher.decrypt(key.iv.data(), 0, data.data(), data.size());
                }
                catch (...)
                {
                    correct = false;
                    continue;
                }
                if (data != source) correct = false;
            }
        });
    }
    start = true;
    for (auto& worker : workers) worker.join();
    DOCTEST_REQUIRE_MESSAGE((correct), "24 concurrent readers, repeated leases, over idle cap");
}

DOCTEST_TEST_CASE("Independent keys never lend stale cipher state")
{
    const Key key = default_key();
    Key other = key;
    other.key[0] ^= 0x80;
    const auto source = plain(format::block * 16);
    const auto encrypted = encrypt_blocks(source, 0, key.iv.data(), key);
    const auto encrypted_other = encrypt_blocks(source, 0, other.iv.data(), other);

    Cipher other_cipher(other.key);
    auto other_result = encrypted_other;
    other_cipher.decrypt(other.iv.data(), 0, other_result.data(), other_result.size());
    DOCTEST_REQUIRE_MESSAGE((other_result == source), "rekey decrypts its own ciphertext");
    auto wrong = encrypted;
    Cipher wrong_cipher(other.key);
    wrong_cipher.decrypt(key.iv.data(), 0, wrong.data(), wrong.size());
    DOCTEST_REQUIRE_MESSAGE((wrong != source), "a different key cannot borrow old key state");

    Cipher cipher(key.key);
    std::atomic<bool> correct{true}, start{false};
    std::vector<std::thread> workers;
    for (int n = 0; n < 8; ++n)
    {
        workers.emplace_back([&]
        {
            while (!start.load()) std::this_thread::yield();
            for (int iteration = 0; iteration < 100; ++iteration)
            {
                auto data = encrypted;
                try
                {
                    cipher.decrypt(key.iv.data(), 0, data.data(), data.size());
                }
                catch (...)
                {
                    correct = false;
                    continue;
                }
                if (data != source) correct = false;
            }
        });
    }
    start = true;
    for (int n = 0; n < 100; ++n)
    {
        Cipher transient(key.key);
        auto data = encrypted;
        transient.decrypt(key.iv.data(), 0, data.data(), data.size());
        if (data != source) correct = false;
    }
    for (auto& worker : workers) worker.join();
    DOCTEST_REQUIRE_MESSAGE((correct), "cipher construction/destruction runs while leased reads finish");
}

}
