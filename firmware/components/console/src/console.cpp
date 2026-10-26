#include "uw/console.hpp"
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
    if (equal(line, "status"))
        return {CommandType::status};
    if (equal(line, "start"))
        return {CommandType::start};
    if (equal(line, "stop"))
        return {CommandType::stop};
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
        discard_ = true;
        size_ = 0;
        return false;
    }
    text_[size_++] = c;
    return false;
}
} // namespace uw