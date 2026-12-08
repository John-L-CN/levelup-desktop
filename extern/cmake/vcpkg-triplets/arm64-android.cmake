include("${CMAKE_CURRENT_LIST_DIR}/../../vcpkg/triplets/arm64-android.cmake")

# Keep the dependency API level in sync with arm-neon-android (see that triplet):
# NDK emits fortified `__*_chk` calls only for API >= 24, and the APK links
# against android-21 so 5.0..15 devices all resolve the same symbols.
set(VCPKG_CMAKE_SYSTEM_VERSION 21)


# The pinned Jansson port declares CMake 3.1 policies, which CMake 4 rejects.
list(APPEND VCPKG_CMAKE_CONFIGURE_OPTIONS
    "-DCMAKE_POLICY_VERSION_MINIMUM=3.5")
