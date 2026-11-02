/**
 * @file settings.hpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#pragma once
#include "uw/ports.hpp"
namespace uw {
struct Settings {
    std::uint32_t duration_s{600};
    bool autostart{};
    std::uint32_t surface_pa{101325};
    bool valid() const {
        return duration_s >= 1 && duration_s <= 600 && surface_pa >= 30000 && surface_pa <= 200000;
    }
    std::uint32_t duration_us() const { return duration_s * 1000000u; }
    bool operator==(const Settings &) const = default;
};
class SettingsStore {
public:
    SettingsStore(NorStorage &storage, Clock &clock, std::uint32_t sector)
        : storage_(storage), clock_(clock), sector_(sector) {}
    Status recover(Settings &settings);
    Status save(const Settings &settings);
    bool has_saved() const { return have_saved_; }
    bool persisted(const Settings &settings) const { return loaded_ && have_saved_ && settings == saved_; }

private:
    Status wait(std::uint32_t timeout_us);
    NorStorage &storage_;
    Clock &clock_;
    std::uint32_t sector_;
    Settings saved_{};
    unsigned next_page_{};
    bool loaded_{}, have_saved_{};
};
} // namespace uw
