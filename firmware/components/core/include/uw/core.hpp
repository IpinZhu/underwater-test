/**
 * @file core.hpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
namespace uw {
enum class Status : std::uint8_t { ok, busy, timeout, io, invalid, wrong_device, corrupt, full, not_ready };
constexpr bool good(Status s) { return s == Status::ok; }
constexpr bool due(std::uint32_t now, std::uint32_t deadline) {
    return static_cast<std::int32_t>(now - deadline) >= 0;
}
struct Vec3i {
    std::int16_t x{}, y{}, z{};
};
struct Vec3f {
    float x{}, y{}, z{};
};
inline std::int16_t le_i16(const std::uint8_t *p) {
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(p[0]) |
                                     (static_cast<std::uint16_t>(p[1]) << 8));
}
inline Vec3i decode_vec(const std::uint8_t *p) { return {le_i16(p), le_i16(p + 2), le_i16(p + 4)}; }
inline void put16(std::uint8_t *p, std::uint16_t v) {
    p[0] = v;
    p[1] = v >> 8;
}
inline void put32(std::uint8_t *p, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i)
        p[i] = v >> (8 * i);
}
inline std::uint16_t get16(const std::uint8_t *p) { return std::uint16_t(p[0]) | (std::uint16_t(p[1]) << 8); }
inline std::uint32_t get32(const std::uint8_t *p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
           (std::uint32_t(p[3]) << 24);
}
template <class T, std::size_t N> class Ring {
    static_assert(N > 0);

public:
    bool push(const T &v) {
        if (size_ == N)
            return false;
        data_[head_] = v;
        head_ = (head_ + 1) % N;
        ++size_;
        return true;
    }
    bool pop(T &v) {
        if (!size_)
            return false;
        v = data_[tail_];
        tail_ = (tail_ + 1) % N;
        --size_;
        return true;
    }
    std::size_t size() const { return size_; }
    void clear() { head_ = tail_ = size_ = 0; }

private:
    std::array<T, N> data_{};
    std::size_t head_{}, tail_{}, size_{};
};
std::uint32_t crc32(const std::uint8_t *data, std::size_t size);
// Native axes remain raw in the log. Set a verified mapping explicitly for future fusion.
struct AxisMap {
    std::array<std::int8_t, 3> axes{1, 2, 3};
    bool valid() const {
        unsigned mask = 0;
        for (auto a : axes) {
            const int n = a < 0 ? -a : a;
            if (n < 1 || n > 3 || (mask & (1u << n)))
                return false;
            mask |= 1u << n;
        }
        return true;
    }
    Vec3f apply(Vec3f v) const {
        if (!valid())
            return {};
        const float src[]{v.x, v.y, v.z};
        float out[3]{};
        for (unsigned i = 0; i < 3; ++i) {
            int a = axes[i];
            out[i] = (a < 0 ? -1.f : 1.f) * src[(a < 0 ? -a : a) - 1];
        }
        return {out[0], out[1], out[2]};
    }
};
} // namespace uw