/* Declarations for getifaddrs()/freeifaddrs() on Android < 24.
 *
 * Bionic only declares these in <ifaddrs.h> when __ANDROID_API__ >= 24, so
 * third-party libraries that enumerate local interfaces (libjuice for ICE,
 * usrsctp for SCTP interface discovery) fail to compile when the whole
 * dependency set is built against android-21. The symbols themselves are
 * provided by app/platforms/android/compat/getifaddrs_compat.c, which is linked
 * into libMoonlight.so.
 *
 * This header is injected into the vcpkg port builds with `-include`, and it is
 * harmless on API >= 24 (it declares nothing there).
 */
#pragma once

#include <ifaddrs.h>

#if defined(__ANDROID__) && (!defined(__ANDROID_API__) || __ANDROID_API__ < 24)

#ifdef __cplusplus
extern "C" {
#endif

int getifaddrs(struct ifaddrs** list_ptr);
void freeifaddrs(struct ifaddrs* ptr);

#ifdef __cplusplus
}
#endif

#endif /* __ANDROID__ && __ANDROID_API__ < 24 */
