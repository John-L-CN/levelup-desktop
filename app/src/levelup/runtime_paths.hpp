#pragma once

#include <string>
#include <utility>

namespace levelup {

inline std::string& launchPathStorage() {
    static std::string s;
    return s;
}

inline void setLaunchPath(std::string path) {
    launchPathStorage() = std::move(path);
}

inline const std::string& launchPath() {
    return launchPathStorage();
}

} // namespace levelup
