/**
 * @file console.cpp
 * @brief 
 * @author IpinZhu (github.com/IpinZhu)
 * @version 0.1
 * @date 2026-10-27
 * @copyright Copyright (c) IpinZhu
 * Licensed under the MIT License.
 * See LICENSE file in the project root for full license information.
 */
#include "uw/console.hpp"
#include "uw/utc.hpp"
namespace uw {
namespace {
bool equal(const char *a, const char *b) { return std::strcmp(a, b) == 0; }
bool number(const char *&p, std::uint32_t &out) {
    while (*p == ' ')
        ++p;
    unsigned base = 10;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        base = 16;
        p += 2;
    }
    bool digit = false;
    out = 0;
    while (*p && *p != ' ') {
        unsigned n = *p >= '0' && *p <= '9'   ? unsigned(*p - '0')
                     : *p >= 'a' && *p <= 'f' ? unsigned(*p - 'a' + 10)
                     : *p >= 'A' && *p <= 'F' ? unsigned(*p - 'A' + 10)
                                              : 99;
        if (n >= base || out > (0xffffffffu - n) / base)
            return false;
        out = out * base + n;
        ++p;
        digit = true;
    }
    return digit;
}
} // namespace
Command parse_command(const char *line) {
    if (!line)
        return {};
    if (equal(line, "help"))
        return {CommandType::help};
    if (equal(line, "info"))
        return {CommandType::info};
    if (equal(line, "time"))
        return {CommandType::time};
    if (std::strncmp(line, "time set ", 9) == 0) {
        const auto *p = line + 9;
        Command out{CommandType::time_set};
        if (!*p)
            return {};
        while (*p) {
            if (*p < '0' || *p > '9' || out.utc_ms > (utc_max_ms - 1 - (*p - '0')) / 10)
                return {};
            out.utc_ms = out.utc_ms * 10 + static_cast<unsigned>(*p - '0');
            ++p;
        }
        return out.utc_ms >= utc_min_ms ? out : Command{};
    }
    if (equal(line, "config"))
        return {CommandType::config};
    if (equal(line, "config save"))
        return {CommandType::config_save};
    if (std::strncmp(line, "config set ", 11) == 0) {
        const char *p = line + 11;
        Command out{CommandType::config_set};
        if (!number(p, out.duration_s) || !number(p, out.autostart) || !number(p, out.surface_pa))
            return {};
        while (*p == ' ')
            ++p;
        if (*p || out.autostart > 1 || out.duration_s < 1 || out.duration_s > 600 ||
            out.surface_pa < 30000 || out.surface_pa > 200000)
            return {};
        return out;
    }
    if (equal(line, "status"))
        return {CommandType::status};
    if (equal(line, "sessions"))
        return {CommandType::sessions};
    if (equal(line, "start"))
        return {CommandType::start};
    if (equal(line, "stop"))
        return {CommandType::stop};
    if (equal(line, "clear YES"))
        return {CommandType::clear};
    if (equal(line, "erase YES"))
        return {CommandType::erase};
    if (equal(line, "zero"))
        return {CommandType::zero};
    if (equal(line, "sensors"))
        return {CommandType::sensors};
    if (equal(line, "flash_test YES"))
        return {CommandType::flash_test};
    if (std::strncmp(line, "dump ", 5) == 0) {
        const char *p = line + 5;
        Command out{CommandType::dump};
        if (!number(p, out.address) || !number(p, out.size))
            return {};
        while (*p == ' ')
            ++p;
        if (*p || !out.size)
            return {};
        return out;
    }
    return {};
}
void LineReader::discard_line() {
    discard_ = true;
    size_ = 0;
}
bool LineReader::feed(char c) {
    if (c == '\r' || c == '\n') {
        if (discard_) {
            discard_ = false;
            size_ = 0;
            return false;
        }
        if (!size_)
            return false;
        text_[size_] = 0;
        size_ = 0;
        return true;
    }
    if (discard_)
        return false;
    if (c == '\b' || c == 127) {
        if (size_)
            --size_;
        return false;
    }
    if (c < 32 || c > 126)
        return false;
    if (size_ + 1 >= text_.size()) {
        discard_line();
        return false;
    }
    text_[size_++] = c;
    return false;
}
} // namespace uw