include("${CMAKE_CURRENT_LIST_DIR}/../../vcpkg/triplets/arm-neon-android.cmake")

# Pin the Android API used to build all dependencies to 21 (Android 5.0).
# The NDK only emits calls to the fortified `__*_chk` libc entry points when
# __ANDROID_API__ >= 24, so building against 21 keeps these static libraries
# linkable from an APK whose minSdk is 24 (Android 7) or lower.
set(VCPKG_CMAKE_SYSTEM_VERSION 21)


# The pinned Jansson port declares CMake 3.1 policies, which CMake 4 rejects.
list(APPEND VCPKG_CMAKE_CONFIGURE_OPTIONS
    "-DCMAKE_POLICY_VERSION_MINIMUM=3.5")
