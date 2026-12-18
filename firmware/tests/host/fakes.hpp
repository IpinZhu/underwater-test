#pragma once
#include "uw/ports.hpp"
#include <vector>
#include <algorithm>
struct FakeClock final : uw::Clock {
    std::uint32_t now{};
    std::uint32_t micros() const override { return now; }
    void delay_ms(std::uint32_t ms) override { now += ms * 1000; }
};
struct FakeNor final : uw::NorStorage {
    FakeClock &clock;
    std::vector<std::uint8_t> bytes;
    std::uint32_t busy_until{};
    bool corrupt_next{}, fail_next{}, never_ready{};
    explicit FakeNor(FakeClock &c, std::size_t n = 65536) : clock(c), bytes(n, 0xff) {}
    std::uint32_t capacity() const override { return static_cast<std::uint32_t>(bytes.size()); }
    uw::Status ready(bool &out) override {
        out = !never_ready && uw::due(clock.now, busy_until);
        return uw::Status::ok;
    }
    uw::Status read(std::uint32_t a, std::uint8_t *p, std::size_t n) override {
        bool idle{};
        ready(idle);
        if (!idle)
            return uw::Status::busy;
        if (a > bytes.size() || n > bytes.size() - a)
            return uw::Status::invalid;
        std::copy_n(bytes.data() + a, n, p);
        return uw::Status::ok;
    }
    uw::Status program(std::uint32_t a, const std::uint8_t *p, std::size_t n) override {
        bool idle{};
        ready(idle);
        if (!idle)
            return uw::Status::busy;
        if (fail_next) {
            fail_next = false;
            return uw::Status::io;
        }
        if (!n || a >= bytes.size() || n > bytes.size() - a || (a & 255) + n > 256)
            return uw::Status::invalid;
        for (std::size_t i = 0; i < n; ++i)
            if ((bytes[a + i] & p[i]) != p[i])
                return uw::Status::io;
        for (std::size_t i = 0; i < n; ++i)
            bytes[a + i] &= p[i];
        if (corrupt_next) {
            bytes[a + 40] ^= 1;
            corrupt_next = false;
        }
        busy_until = clock.now + 2000;
        return uw::Status::ok;
    }
    uw::Status erase_sector(std::uint32_t a) override {
        if ((a & 4095) || a >= bytes.size())
            return uw::Status::invalid;
        std::fill_n(bytes.data() + a, 4096, 0xff);
        busy_until = clock.now + 2000;
        return uw::Status::ok;
    }
    uw::Status erase_block(std::uint32_t a) override {
        if ((a & 65535u) || a >= bytes.size() || bytes.size() - a < 65536u)
            return uw::Status::invalid;
        std::fill_n(bytes.data() + a, 65536, 0xff);
        busy_until = clock.now + 4000;
        return uw::Status::ok;
    }
    uw::Status erase_all() override {
        std::fill(bytes.begin(), bytes.end(), 0xff);
        busy_until = clock.now + 2000;
        return uw::Status::ok;
    }
};
struct FakeSpi final : uw::SpiDevice {
    std::vector<std::vector<std::uint8_t>> transactions;
    bool busy{}, wel{}, fail{};
    uw::Status exchange(const std::uint8_t *tx, std::uint8_t *rx, std::size_t n) override {
        transactions.emplace_back(tx, tx + n);
        std::fill_n(rx, n, 0);
        if (fail)
            return uw::Status::io;
        if (tx[0] == 0x05 && n == 2)
            rx[1] = (busy ? 1 : 0) | (wel ? 2 : 0);
        else if (tx[0] == 0x06)
            wel = true;
        else if (tx[0] == 0x9f && n == 4) {
            rx[1] = 0xef;
            rx[2] = 0x40;
            rx[3] = 0x19;
        }
        return uw::Status::ok;
    }
};