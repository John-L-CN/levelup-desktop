#include "utils/LinuxPowerSupplyGuard.hpp"

#if defined(__linux__) && !defined(__SWITCH__) && !defined(PLATFORM_ANDROID)

#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(LEVELUP_HOST_TEST)
#include <string>
#endif

namespace levelup::platform {
namespace {

std::atomic<bool> g_guard_enabled{false};
#if defined(LEVELUP_HOST_TEST)
std::string g_test_root;
#endif

bool endsWith(const char* str, const char* suffix) {
    const size_t strLen = std::strlen(str);
    const size_t suffixLen = std::strlen(suffix);
    return strLen >= suffixLen && std::memcmp(str + strLen - suffixLen, suffix, suffixLen) == 0;
}

// True for /sys/.../power_supply/<device>/uevent (device-scope batteries such
// as hid-*-battery included). This is the only file libudev reads that can
// block in the Bluetooth HID battery driver.
bool isBlockedPowerSupplyUevent(const char* path) {
    if (!path) {
        return false;
    }
    if (!endsWith(path, "/uevent") || std::strstr(path, "/power_supply/") == nullptr) {
        return false;
    }
#if defined(LEVELUP_HOST_TEST)
    if (!g_test_root.empty() && std::strncmp(path, g_test_root.c_str(), g_test_root.size()) == 0
        && std::strlen(path) > g_test_root.size()) {
        return true;
    }
#endif
    return std::strncmp(path, "/sys/", 5) == 0;
}

// openat()/openat64() may be called with a dirfd and a relative path. Resolve
// the owning directory through /proc/self/fd only when the path could match
// (ends in /uevent), so the common case pays a single suffix comparison.
bool isBlockedPowerSupplyUeventAt(int dirfd, const char* pathname) {
    if (!pathname) {
        return false;
    }
    const bool isUeventName = std::strcmp(pathname, "uevent") == 0 || endsWith(pathname, "/uevent");
    if (pathname[0] == '/' || !isUeventName || dirfd < 0) {
        return isBlockedPowerSupplyUevent(pathname);
    }
    char fdPath[64];
    std::snprintf(fdPath, sizeof(fdPath), "/proc/self/fd/%d", dirfd);
    char dirBuf[PATH_MAX];
    const ssize_t len = ::readlink(fdPath, dirBuf, sizeof(dirBuf) - 1);
    if (len <= 0 || len >= static_cast<ssize_t>(sizeof(dirBuf))) {
        return false;
    }
    dirBuf[len] = '\0';
    if (!endsWith(dirBuf, "/")) {
        if (len + 1 >= static_cast<ssize_t>(sizeof(dirBuf))) {
            return false;
        }
        dirBuf[len] = '/';
        dirBuf[len + 1] = '\0';
    }
    if (std::strlen(dirBuf) + std::strlen(pathname) >= sizeof(dirBuf)) {
        return false;
    }
    std::strcat(dirBuf, pathname);
    return isBlockedPowerSupplyUevent(dirBuf);
}

} // namespace

bool isBlockedPowerSupplyUeventPath(const char* path) {
    return isBlockedPowerSupplyUevent(path);
}

namespace {

// Resolve the real libc symbol once. RTLD_NEXT searches the global scope after
// the main executable, i.e. the C library (the private Ubuntu runtime under
// the AppImage loader is still the process's libc).
template <typename Fn>
Fn nextSymbol(const char* name) {
    return reinterpret_cast<Fn>(dlsym(RTLD_NEXT, name));
}

} // namespace

extern "C" FILE* fopen(const char* pathname, const char* mode) {
    static FILE* (*real)(const char*, const char*) = nullptr;
    if (g_guard_enabled.load(std::memory_order_relaxed) && isBlockedPowerSupplyUevent(pathname)) {
        errno = ENOENT;
        return nullptr;
    }
    if (!real) {
        real = nextSymbol<FILE* (*)(const char*, const char*)>("fopen");
    }
    return real ? real(pathname, mode) : nullptr;
}

extern "C" FILE* fopen64(const char* pathname, const char* mode) {
    static FILE* (*real)(const char*, const char*) = nullptr;
    if (g_guard_enabled.load(std::memory_order_relaxed) && isBlockedPowerSupplyUevent(pathname)) {
        errno = ENOENT;
        return nullptr;
    }
    if (!real) {
        real = nextSymbol<FILE* (*)(const char*, const char*)>("fopen64");
    }
    return real ? real(pathname, mode) : nullptr;
}

extern "C" int open(const char* pathname, int flags, ...) {
    static int (*real)(const char*, int, ...) = nullptr;
    mode_t mode = 0;
    const bool hasMode = (flags & O_CREAT) == O_CREAT || (flags & O_TMPFILE) == O_TMPFILE;
    if (hasMode) {
        va_list args;
        va_start(args, flags);
        mode = static_cast<mode_t>(va_arg(args, int));
        va_end(args);
    }
    if (g_guard_enabled.load(std::memory_order_relaxed) && isBlockedPowerSupplyUevent(pathname)) {
        errno = ENOENT;
        return -1;
    }
    if (!real) {
        real = nextSymbol<int (*)(const char*, int, ...)>("open");
    }
    if (!real) {
        errno = ENOSYS;
        return -1;
    }
    return hasMode ? real(pathname, flags, mode) : real(pathname, flags);
}

extern "C" int open64(const char* pathname, int flags, ...) {
    static int (*real)(const char*, int, ...) = nullptr;
    mode_t mode = 0;
    const bool hasMode = (flags & O_CREAT) == O_CREAT || (flags & O_TMPFILE) == O_TMPFILE;
    if (hasMode) {
        va_list args;
        va_start(args, flags);
        mode = static_cast<mode_t>(va_arg(args, int));
        va_end(args);
    }
    if (g_guard_enabled.load(std::memory_order_relaxed) && isBlockedPowerSupplyUevent(pathname)) {
        errno = ENOENT;
        return -1;
    }
    if (!real) {
        real = nextSymbol<int (*)(const char*, int, ...)>("open64");
    }
    if (!real) {
        errno = ENOSYS;
        return -1;
    }
    return hasMode ? real(pathname, flags, mode) : real(pathname, flags);
}

extern "C" int openat(int dirfd, const char* pathname, int flags, ...) {
    static int (*real)(int, const char*, int, ...) = nullptr;
    mode_t mode = 0;
    const bool hasMode = (flags & O_CREAT) == O_CREAT || (flags & O_TMPFILE) == O_TMPFILE;
    if (hasMode) {
        va_list args;
        va_start(args, flags);
        mode = static_cast<mode_t>(va_arg(args, int));
        va_end(args);
    }
    if (g_guard_enabled.load(std::memory_order_relaxed) && isBlockedPowerSupplyUeventAt(dirfd, pathname)) {
        errno = ENOENT;
        return -1;
    }
    if (!real) {
        real = nextSymbol<int (*)(int, const char*, int, ...)>("openat");
    }
    if (!real) {
        errno = ENOSYS;
        return -1;
    }
    return hasMode ? real(dirfd, pathname, flags, mode) : real(dirfd, pathname, flags);
}

extern "C" int openat64(int dirfd, const char* pathname, int flags, ...) {
    static int (*real)(int, const char*, int, ...) = nullptr;
    mode_t mode = 0;
    const bool hasMode = (flags & O_CREAT) == O_CREAT || (flags & O_TMPFILE) == O_TMPFILE;
    if (hasMode) {
        va_list args;
        va_start(args, flags);
        mode = static_cast<mode_t>(va_arg(args, int));
        va_end(args);
    }
    if (g_guard_enabled.load(std::memory_order_relaxed) && isBlockedPowerSupplyUeventAt(dirfd, pathname)) {
        errno = ENOENT;
        return -1;
    }
    if (!real) {
        real = nextSymbol<int (*)(int, const char*, int, ...)>("openat64");
    }
    if (!real) {
        errno = ENOSYS;
        return -1;
    }
    return hasMode ? real(dirfd, pathname, flags, mode) : real(dirfd, pathname, flags);
}

extern "C" int __open_2(const char* pathname, int flags) {
    static int (*real)(const char*, int) = nullptr;
    if (g_guard_enabled.load(std::memory_order_relaxed) && isBlockedPowerSupplyUevent(pathname)) {
        errno = ENOENT;
        return -1;
    }
    if (!real) {
        real = nextSymbol<int (*)(const char*, int)>("__open_2");
    }
    return real ? real(pathname, flags) : -1;
}

extern "C" int __openat_2(int dirfd, const char* pathname, int flags) {
    static int (*real)(int, const char*, int) = nullptr;
    if (g_guard_enabled.load(std::memory_order_relaxed) && isBlockedPowerSupplyUeventAt(dirfd, pathname)) {
        errno = ENOENT;
        return -1;
    }
    if (!real) {
        real = nextSymbol<int (*)(int, const char*, int)>("__openat_2");
    }
    return real ? real(dirfd, pathname, flags) : -1;
}

extern "C" int __open64_2(const char* pathname, int flags) {
    static int (*real)(const char*, int) = nullptr;
    if (g_guard_enabled.load(std::memory_order_relaxed) && isBlockedPowerSupplyUevent(pathname)) {
        errno = ENOENT;
        return -1;
    }
    if (!real) {
        real = nextSymbol<int (*)(const char*, int)>("__open64_2");
    }
    return real ? real(pathname, flags) : -1;
}

extern "C" int __openat64_2(int dirfd, const char* pathname, int flags) {
    static int (*real)(int, const char*, int) = nullptr;
    if (g_guard_enabled.load(std::memory_order_relaxed) && isBlockedPowerSupplyUeventAt(dirfd, pathname)) {
        errno = ENOENT;
        return -1;
    }
    if (!real) {
        real = nextSymbol<int (*)(int, const char*, int)>("__openat64_2");
    }
    return real ? real(dirfd, pathname, flags) : -1;
}

void installLinuxPowerSupplyUdevGuard() {
    g_guard_enabled.store(true, std::memory_order_relaxed);
}

#if defined(LEVELUP_HOST_TEST)
void setLinuxPowerSupplyGuardRootForTest(const char* root) {
    g_test_root = root ? root : "";
}
#endif

} // namespace levelup::platform

#else

namespace levelup::platform {

void installLinuxPowerSupplyUdevGuard() {}

bool isBlockedPowerSupplyUeventPath(const char*) {
    return false;
}

#if defined(LEVELUP_HOST_TEST)
void setLinuxPowerSupplyGuardRootForTest(const char*) {}
#endif

} // namespace levelup::platform

#endif
