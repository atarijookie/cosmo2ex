// host shim - see pico_shim.h
#ifndef __ARDUINO_SHIM_H__
#define __ARDUINO_SHIM_H__

#include "pico_shim.h"

#include <string>

// minimal Arduino String - only what the firmware uses
class String {
public:
    String() {}
    String(const char* s) : s_(s ? s : "") {}
    String(const std::string& s) : s_(s) {}

    String& operator=(const char* s) { s_ = s ? s : ""; return *this; }
    bool operator==(const String& o) const { return s_ == o.s_; }
    bool operator!=(const String& o) const { return s_ != o.s_; }

    const char* c_str() const { return s_.c_str(); }
    unsigned int length() const { return (unsigned int) s_.length(); }

private:
    std::string s_;
};

class IPAddress {
public:
    IPAddress() { memset(b_, 0, 4); }
    IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) { b_[0] = a; b_[1] = b; b_[2] = c; b_[3] = d; }

    uint8_t operator[](int i) const { return b_[i & 3]; }
    uint8_t& operator[](int i) { return b_[i & 3]; }
    bool operator==(const IPAddress& o) const { return memcmp(b_, o.b_, 4) == 0; }
    bool operator!=(const IPAddress& o) const { return !(*this == o); }

    String toString() const {
        char tmp[16];
        snprintf(tmp, sizeof(tmp), "%u.%u.%u.%u", b_[0], b_[1], b_[2], b_[3]);
        return String(tmp);
    }

private:
    uint8_t b_[4];
};

#endif
