#pragma once

namespace levelup::platform {

// Installs a Linux-only guard against blocking sysfs reads performed by the
// udev device scan that SDL2 runs during joystick initialization.
//
// SDL2 2.30.0 (Ubuntu 24.04's libsdl2-2.0-0 2.30.0+dfsg-1build3, bundled in
// AppImages built before 2025-01) calls udev_enumerate_scan_devices() from
// SDL_UDEV_GetProductInfo(). libudev reads every device's `uevent` sysattr
// while enumerating; on kernels where the Bluetooth HID battery driver's
// uevent handler issues a synchronous HID report (hidp_raw_request), reading
// /sys/class/power_supply/hid-*/uevent blocks forever. SDL runs that scan on
// the main thread, so the whole UI freezes before the first frame and the
// process must be killed with SIGKILL.
//
// Upstream SDL2 fixed this in 2.30.5 (commit f05490d0) by looking the device
// up by devnum instead of scanning everything. When the application is
// linked against an unfixed SDL2 (e.g. a prebuilt AppImage runtime), this
// guard keeps the process responsive by making reads of power_supply uevent
// files fail fast with ENOENT, which udev treats as "attribute not available"
// exactly like a kernel without the attribute. Joystick/input enumeration is
// unaffected: it uses the `input` subsystem, not `power_supply`.
void installLinuxPowerSupplyUdevGuard();

// True when `path` points at a power_supply device's `uevent` attribute, the
// file whose read can block in the Bluetooth HID battery driver. Exposed for
// host-side unit tests (tests/test_m15_linux_power_supply_guard.cpp).
bool isBlockedPowerSupplyUeventPath(const char* path);

#if defined(LEVELUP_HOST_TEST)
// Host unit tests cannot create files under sysfs, so they point the guard's
// path matcher at a temporary directory that mirrors the real sysfs layout.
void setLinuxPowerSupplyGuardRootForTest(const char* root);
#endif

} // namespace levelup::platform
