/**
 * @file recording.cpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#include "uw/recording.hpp"
namespace uw {
Record Record::vector(RecordType type, std::uint32_t time, Vec3i v, std::uint8_t flags) {
    Record r;
    r.bytes[0] = static_cast<std::uint8_t>(type);
    r.bytes[1] = flags;
    put32(r.bytes.data() + 2, time);
    put16(r.bytes.data() + 6, v.x);
    put16(r.bytes.data() + 8, v.y);
    put16(r.bytes.data() + 10, v.z);
    return r;
}
Record Record::pressure(std::uint32_t time, std::uint32_t d1, std::uint32_t d2) {
    Record r;
    r.bytes[0] = static_cast<std::uint8_t>(RecordType::pressure_raw);
    r.bytes[1] = estimated_time;
    put32(r.bytes.data() + 2, time);
    for (unsigned i = 0; i < 3; ++i) {
        r.bytes[6 + i] = d1 >> (8 * i);
        r.bytes[9 + i] = d2 >> (8 * i);
    }
    return r;
}
void Page::initialize(std::uint8_t type, std::uint32_t seq, std::uint32_t session) {
    bytes.fill(0xff);
    put32(bytes.data(), magic);
    bytes[4] = 1;
    bytes[5] = type;
    put32(bytes.data() + 8, seq);
    put32(bytes.data() + 12, session);
    put16(bytes.data() + 18, 0);
}
void Page::seal(std::uint16_t count, std::uint16_t size) {
    put16(bytes.data() + 6, count);
    put16(bytes.data() + 16, size);
    put32(bytes.data() + 248, crc32(bytes.data(), 248));
    put32(bytes.data() + 252, marker);
}
bool Page::valid() const {
    if (get32(bytes.data()) != magic || bytes[4] != 1 || bytes[5] > 2 || get32(bytes.data() + 252) != marker)
        return false;
    const auto count = get16(bytes.data() + 6), size = get16(bytes.data() + 16);
    if (size > 228 || count > records_per_page || (bytes[5] == 1 && size != count * 12))
        return false;
    return get32(bytes.data() + 248) == crc32(bytes.data(), 248);
}
bool Page::erased() const {
    for (auto b : bytes)
        if (b != 0xff)
            return false;
    return true;
}
Status Recorder::fail(Status s) {
    error_ = s;
    active_ = writing_ = false;
    return s;
}
Status Recorder::recover() {
    if (busy() || !limit_ || (limit_ & 4095) || limit_ > storage_.capacity())
        return Status::invalid;
    address_ = sequence_ = session_ = committed_ = dropped_ = 0;
    error_ = Status::ok;
    queue_.clear();
    // Ordered append only. A dirty page invalidates the rest of its erase sector.
    // Recovery never erases data. Readback time grows with the amount already recorded.
    while (address_ < limit_) {
        auto s = storage_.read(address_, page_.bytes.data(), 256);
        if (!good(s))
            return fail(s);
        if (page_.erased())
            return Status::ok;
        if (!page_.valid()) {
            address_ = (address_ + 4096) & ~4095u;
            continue;
        }
        const auto session = get32(page_.bytes.data() + 12), sequence = get32(page_.bytes.data() + 8);
        if (session > session_)
            session_ = session;
        if (sequence >= sequence_)
            sequence_ = sequence + 1;
        address_ += 256;
    }
    return Status::full;
}
Status Recorder::launch() {
    if (address_ >= limit_ || limit_ - address_ < 256)
        return fail(Status::full);
    const auto s = storage_.program(address_, page_.bytes.data(), 256);
    if (!good(s))
        return fail(s);
    writing_ = true;
    deadline_ = clock_.micros() + 20000;
    return Status::ok;
}
Status Recorder::start(const std::uint8_t *metadata, std::size_t n) {
    if (busy())
        return Status::busy;
    if (!good(error_) || n > 228 || (n && !metadata))
        return Status::invalid;
    queue_.clear();
    ++session_;
    committed_ = dropped_ = 0;
    stopping_ = false;
    active_ = true;
    page_.initialize(0, sequence_, session_);
    if (n)
        std::memcpy(page_.bytes.data() + 20, metadata, n);
    page_.seal(0, static_cast<std::uint16_t>(n));
    pending_count_ = 0;
    last_flush_ = clock_.micros();
    return launch();
}
bool Recorder::append(const Record &r) {
    if (!active_ || stopping_)
        return false;
    if (!queue_.push(r)) {
        ++dropped_;
        return false;
    }
    return true;
}
Status Recorder::poll() {
    if (!good(error_))
        return error_;
    if (writing_) {
        bool idle{};
        auto s = storage_.ready(idle);
        if (!good(s))
            return fail(s);
        if (!idle)
            return due(clock_.micros(), deadline_) ? fail(Status::timeout) : Status::ok;
        // Compare actual NOR contents before counting a page as committed.
        Page verify;
        s = storage_.read(address_, verify.bytes.data(), 256);
        if (!good(s))
            return fail(s);
        if (verify.bytes != page_.bytes || !verify.valid())
            return fail(Status::corrupt);
        const bool footer = page_.bytes[5] == 2;
        address_ += 256;
        ++sequence_;
        committed_ += pending_count_;
        pending_count_ = 0;
        writing_ = false;
        if (footer) {
            active_ = stopping_ = false;
            return Status::ok;
        }
    }
    if (!active_)
        return Status::ok;
    if (queue_.size() &&
        (queue_.size() >= Page::records_per_page || stopping_ || clock_.micros() - last_flush_ >= 100000)) {
        page_.initialize(1, sequence_, session_);
        Record r;
        unsigned count = 0;
        while (count < Page::records_per_page && queue_.pop(r)) {
            std::memcpy(page_.bytes.data() + 20 + count * 12, r.bytes.data(), 12);
            ++count;
        }
        pending_count_ = count;
        page_.seal(count, count * 12);
        last_flush_ = clock_.micros();
        return launch();
    }
    if (stopping_ && !queue_.size()) {
        page_.initialize(2, sequence_, session_);
        put32(page_.bytes.data() + 20, committed_);
        put32(page_.bytes.data() + 24, dropped_);
        page_.seal(0, 8);
        pending_count_ = 0;
        return launch();
    }
    return Status::ok;
}
} // namespace uw