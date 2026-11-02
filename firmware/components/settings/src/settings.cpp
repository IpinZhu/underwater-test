/**
 * @file settings.cpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#include "uw/settings.hpp"
namespace uw {
namespace {
constexpr std::uint32_t marker = 0x53455421u;
bool erased(const std::array<std::uint8_t, 256> &page) {
    for (auto byte : page)
        if (byte != 0xff)
            return false;
    return true;
}
bool decode(const std::array<std::uint8_t, 256> &page, Settings &settings) {
    if (std::memcmp(page.data(), "UWSET001", 8) != 0 || get32(page.data() + 252) != marker ||
        crc32(page.data(), 248) != get32(page.data() + 248) || get32(page.data() + 12) > 1)
        return false;
    settings = {get32(page.data() + 8), get32(page.data() + 12) != 0, get32(page.data() + 16)};
    return settings.valid();
}
} // namespace
Status SettingsStore::recover(Settings &settings) {
    loaded_ = have_saved_ = false;
    next_page_ = 0;
    if ((sector_ & 4095u) || sector_ > storage_.capacity() || storage_.capacity() - sector_ < 4096u)
        return Status::invalid;
    Settings latest{};
    bool found{};
    std::array<std::uint8_t, 256> page{};
    for (unsigned i = 0; i < 16; ++i) {
        const auto s = storage_.read(sector_ + i * 256u, page.data(), page.size());
        if (!good(s))
            return s;
        if (!erased(page))
            next_page_ = i + 1;
        Settings candidate{};
        if (decode(page, candidate)) {
            latest = candidate;
            found = true;
        }
    }
    loaded_ = true;
    have_saved_ = found;
    if (found)
        settings = saved_ = latest;
    return Status::ok;
}
Status SettingsStore::wait(std::uint32_t timeout_us) {
    const auto begin = clock_.micros();
    do {
        bool idle{};
        const auto s = storage_.ready(idle);
        if (!good(s))
            return s;
        if (idle)
            return Status::ok;
        clock_.delay_ms(1);
    } while (clock_.micros() - begin < timeout_us);
    return Status::timeout;
}
Status SettingsStore::save(const Settings &settings) {
    if (!settings.valid())
        return Status::invalid;
    Settings current{};
    auto s = recover(current);
    if (!good(s))
        return s;
    if (persisted(settings))
        return Status::ok;
    if (next_page_ == 16) {
        s = storage_.erase_sector(sector_);
        if (!good(s))
            return s;
        // A power cut during this single-sector rollover can restore defaults, never erase experiment data.
        loaded_ = have_saved_ = false;
        if (!good(s = wait(2000000u)))
            return s;
        next_page_ = 0;
    }
    std::array<std::uint8_t, 256> page{}, readback{};
    page.fill(0xff);
    std::memcpy(page.data(), "UWSET001", 8);
    put32(page.data() + 8, settings.duration_s);
    put32(page.data() + 12, settings.autostart ? 1u : 0u);
    put32(page.data() + 16, settings.surface_pa);
    put32(page.data() + 248, crc32(page.data(), 248));
    put32(page.data() + 252, marker);
    const auto address = sector_ + next_page_ * 256u;
    s = storage_.program(address, page.data(), page.size());
    if (!good(s))
        return s;
    ++next_page_;
    if (!good(s = wait(20000u)))
        return s;
    s = storage_.read(address, readback.data(), readback.size());
    if (!good(s))
        return s;
    Settings verified{};
    if (page != readback || !decode(readback, verified))
        return Status::corrupt;
    saved_ = verified;
    loaded_ = have_saved_ = true;
    return Status::ok;
}
} // namespace uw
