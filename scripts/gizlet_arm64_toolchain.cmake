# Cross-compile Gizlet ARM64 packages on an x86_64 Linux host.
#
# Required:
#   GIZLET_ARM64_SYSROOT      extracted Ubuntu 24.04 arm64 root filesystem
# Optional:
#   GIZLET_ARM64_DEPS_PREFIX  prefix for dependencies such as libdatachannel
#                             (defaults to $HOME/levelup-r36s-deps)

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
set(CMAKE_AR aarch64-linux-gnu-ar)
set(CMAKE_RANLIB aarch64-linux-gnu-ranlib)
set(CMAKE_LINKER aarch64-linux-gnu-ld)
set(CMAKE_STRIP aarch64-linux-gnu-strip)
set(CMAKE_READELF aarch64-linux-gnu-readelf)

if(NOT DEFINED ENV{GIZLET_ARM64_SYSROOT} OR "$ENV{GIZLET_ARM64_SYSROOT}" STREQUAL "")
    message(FATAL_ERROR "GIZLET_ARM64_SYSROOT must point to an ARM64 sysroot")
endif()
set(CMAKE_SYSROOT "$ENV{GIZLET_ARM64_SYSROOT}")

# Debian's cross GCC searches its own older glibc before the sysroot's libc.
# Put the sysroot CRT objects and libraries first so libs built against
# Ubuntu 24.04 (GLIBC_2.38 symbols) resolve against the sysroot glibc.
set(_GIZLET_SYSROOT_LINK_FLAGS
    "-B${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu -B${CMAKE_SYSROOT}/lib/aarch64-linux-gnu -L${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu -L${CMAKE_SYSROOT}/lib/aarch64-linux-gnu"
)
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_GIZLET_SYSROOT_LINK_FLAGS}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_GIZLET_SYSROOT_LINK_FLAGS}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_GIZLET_SYSROOT_LINK_FLAGS}")

if(DEFINED ENV{GIZLET_ARM64_DEPS_PREFIX} AND NOT "$ENV{GIZLET_ARM64_DEPS_PREFIX}" STREQUAL "")
    set(GIZLET_ARM64_DEPS_PREFIX "$ENV{GIZLET_ARM64_DEPS_PREFIX}")
else()
    set(GIZLET_ARM64_DEPS_PREFIX "$ENV{HOME}/levelup-r36s-deps")
endif()

set(CMAKE_FIND_ROOT_PATH
    "${CMAKE_SYSROOT}"
    "${GIZLET_ARM64_DEPS_PREFIX}"
)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Do not let host pkg-config select x86_64 .pc files.
set(ENV{PKG_CONFIG_LIBDIR} "${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu/pkgconfig:${CMAKE_SYSROOT}/usr/share/pkgconfig")
set(ENV{PKG_CONFIG_SYSROOT_DIR} "${CMAKE_SYSROOT}")
