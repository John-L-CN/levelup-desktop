#pragma once

#include <cstdio>
#include <string>

namespace levelup::rx {

// SD-card flags live in sdmc:/switch/levelup-nx/<name>. Empty file = enabled.
// Only Switch RX builds read the card; every other build/platform returns false.
inline bool flagExists(const char* name) {
#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
    if (!name || !*name) return false;
    std::string path = "sdmc:/switch/levelup-nx/";
    path += name;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
#else
    (void)name;
    return false;
#endif
}

} // namespace levelup::rx
