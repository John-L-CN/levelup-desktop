// Host-side unit tests for the Linux power_supply uevent guard used to keep
// SDL2 2.30.0's udev enumeration from blocking on a Bluetooth gamepad battery
// node (see app/src/utils/LinuxPowerSupplyGuard.cpp).
#include "utils/LinuxPowerSupplyGuard.hpp"

#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unistd.h>

int main() {
    using levelup::platform::installLinuxPowerSupplyUdevGuard;
    using levelup::platform::isBlockedPowerSupplyUeventPath;
    using levelup::platform::setLinuxPowerSupplyGuardRootForTest;

    // Point the guard's matcher at a temp directory used as a stand-in for the
    // read-only sysfs tree so the interposition can be exercised end to end.
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / "levelup-guard-test";
    std::filesystem::remove_all(root);
    setLinuxPowerSupplyGuardRootForTest(root.c_str());

    // 1. Path predicate: only power_supply uevent attributes are guarded.
    assert(isBlockedPowerSupplyUeventPath(
        "/sys/class/power_supply/hid-a0:5a:54:e2:04:59-battery/uevent"));
    assert(isBlockedPowerSupplyUeventPath(
        "/sys/devices/pci0000:00/0000:00:14.0/usb1/1-1/power_supply/hid-xx-battery/uevent"));
    assert(isBlockedPowerSupplyUeventPath("/sys/class/power_supply/BAT0/uevent"));
    assert(isBlockedPowerSupplyUeventPath(
        "/tmp/levelup-guard-test/power_supply/hid-fake-battery/uevent"));
    assert(!isBlockedPowerSupplyUeventPath(
        "/tmp/levelup-guard-test/not-power/uevent"));
    assert(!isBlockedPowerSupplyUeventPath("/sys/class/power_supply/BAT0/capacity"));
    assert(!isBlockedPowerSupplyUeventPath("/sys/class/power_supply/BAT0/type"));
    assert(!isBlockedPowerSupplyUeventPath("/sys/class/input/event17/uevent"));
    assert(!isBlockedPowerSupplyUeventPath("/dev/input/event17"));
    assert(!isBlockedPowerSupplyUeventPath("/tmp/uevent"));
    assert(!isBlockedPowerSupplyUeventPath("/home/user/power_supply/BAT0/uevent"));
    assert(!isBlockedPowerSupplyUeventPath("power_supply/BAT0/uevent"));
    assert(!isBlockedPowerSupplyUeventPath(nullptr));

    // 2. Interposition only activates after install and only for the guarded
    //    path: a real file elsewhere must still be readable.
    const auto guarded = root / "power_supply" / "hid-fake-battery" / "uevent";
    const auto allowed = root / "power_supply" / "hid-fake-battery" / "capacity";
    std::filesystem::create_directories(guarded.parent_path());
    {
        std::ofstream(guarded) << "POWER_SUPPLY_CAPACITY=88\n";
        std::ofstream(allowed) << "88\n";
    }

    // Before install: the guarded path is readable.
    {
        FILE* f = std::fopen(guarded.c_str(), "r");
        assert(f != nullptr);
        char buf[64] = {0};
        assert(std::fgets(buf, sizeof(buf), f) != nullptr);
        assert(std::strstr(buf, "POWER_SUPPLY_CAPACITY=88") != nullptr);
        std::fclose(f);
    }

    installLinuxPowerSupplyUdevGuard();

    // After install: the guarded path fails fast with ENOENT (a value udev
    // treats exactly like an absent attribute, without touching the kernel).
    errno = 0;
    assert(std::fopen(guarded.c_str(), "r") == nullptr);
    assert(errno == ENOENT);

    // After install: openat/openat64 with a dirfd resolving to the same
    // directory are guarded too (libudev reaches sysattrs through openat).
    {
        const int dirfd = ::open(guarded.parent_path().c_str(), O_RDONLY | O_DIRECTORY);
        assert(dirfd >= 0);
        errno = 0;
        assert(::openat(dirfd, "uevent", O_RDONLY) == -1);
        assert(errno == ENOENT);
        errno = 0;
        assert(::openat64(dirfd, "uevent", O_RDONLY) == -1);
        assert(errno == ENOENT);
        const int capfd = ::openat(dirfd, "capacity", O_RDONLY);
        assert(capfd >= 0);
        ::close(capfd);
        // A different directory's uevent remains reachable.
        const auto otherDir = root / "not-power";
        std::filesystem::create_directories(otherDir);
        const auto otherFile = otherDir / "uevent";
        { std::ofstream(otherFile) << "OTHER=1\n"; }
        const int otherDirfd = ::open(otherDir.c_str(), O_RDONLY | O_DIRECTORY);
        assert(otherDirfd >= 0);
        const int otherfd = ::openat(otherDirfd, "uevent", O_RDONLY);
        assert(otherfd >= 0);
        ::close(otherfd);
        ::close(otherDirfd);
        ::close(dirfd);
    }

    // After install: other attributes and paths remain readable.
    {
        FILE* f = std::fopen(allowed.c_str(), "r");
        assert(f != nullptr);
        char buf[16] = {0};
        assert(std::fgets(buf, sizeof(buf), f) != nullptr);
        assert(std::strcmp(buf, "88\n") == 0);
        std::fclose(f);
    }
    {
        FILE* f = std::fopen((root / "power_supply" / "hid-fake-battery" / "type").c_str(), "w");
        assert(f != nullptr);
        std::fputs("Battery\n", f);
        std::fclose(f);
        f = std::fopen((root / "power_supply" / "hid-fake-battery" / "type").c_str(), "r");
        assert(f != nullptr);
        std::fclose(f);
    }

    std::filesystem::remove_all(root);
    std::cout << "test_m15_linux_power_supply_guard: PASS\n";
    return 0;
}
