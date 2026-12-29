cmake_minimum_required(VERSION 3.10)

set(EXTERN_PATH ${CMAKE_CURRENT_SOURCE_DIR}/extern)
set(BOREALIS_LIBRARY ${EXTERN_PATH}/borealis/library)

# CMake only loads the toolchain file when the first project() runs. Evaluate
# the target system now so WIN32-dependent options (USE_D3D11, WIN32_TERMINAL)
# below see the real target; otherwise a Windows cross build silently falls
# back to OpenGL + software decoding.
project(Moonlight LANGUAGES NONE)

# build options
include(${EXTERN_PATH}/cmake/commonOption.cmake)

# Dependencies
option(USE_SHARED_LIB "Whether to use shared libs provided by system" OFF)
cmake_dependent_option(USE_SYSTEM_FMT "" OFF "NOT USE_SHARED_LIB" ON)
cmake_dependent_option(USE_SYSTEM_TINYXML2 "" OFF "NOT USE_SHARED_LIB" ON)
option(LEVELUP_ENABLE_WEBRTC "Build with LevelUp libdatachannel WebRTC stack" ON)
set(LEVELUP_SWITCH_DEPS_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/build/deps/switch"
    CACHE PATH "Prefix containing cross-compiled Switch 1 MbedTLS 3 + libdatachannel")
set(LEVELUP_SWITCH_FFMPEG_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/build/deps/switch-ffmpeg-min"
    CACHE PATH "Prefix containing minimal H.264 NVDEC-only FFmpeg static libs for Switch 1")

set(LEVELUP_USE_MIN_FFMPEG OFF)
if (PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2 AND LEVELUP_ENABLE_WEBRTC AND
    EXISTS "${LEVELUP_SWITCH_FFMPEG_PREFIX}/lib/libavcodec.a" AND
    EXISTS "${LEVELUP_SWITCH_FFMPEG_PREFIX}/lib/libavutil.a")
    set(LEVELUP_USE_MIN_FFMPEG ON)
    message(STATUS "Using minimal Switch 1 FFmpeg NVDEC libs from ${LEVELUP_SWITCH_FFMPEG_PREFIX}")
endif ()

if (APPLE AND PLATFORM_DESKTOP)
    option(BUNDLE_MACOS_APP "Bundle a app for macOS" ON)
    set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "" FORCE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "" FORCE)
    set(CMAKE_XCODE_ATTRIBUTE_MACOSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "" FORCE)
    message(STATUS "CMAKE_OSX_ARCHITECTURES: ${CMAKE_OSX_ARCHITECTURES}")
endif ()

if (PLATFORM_IOS OR PLATFORM_TVOS OR PLATFORM_VISIONOS)
    # set(ENABLE_ARC OFF)
endif ()

# toolchain
include(${EXTERN_PATH}/cmake/toolchain.cmake)

# Renderers
if (PLATFORM_SWITCH2)
    set(USE_VULKAN_RENDERER ON)
    set(USE_GL_RENDERER OFF)
elseif (PLATFORM_APPLE)
    set(USE_METAL_RENDERER ON)
elseif (PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2)
    set(USE_DEKO3D_RENDERER ON)
elseif (WIN32 AND USE_D3D11)
    set(USE_D3D11_RENDERER ON)
else ()
    set(USE_GL_RENDERER ON)
endif ()

set(SUPPORT_UPSCALING OFF)
if (ENABLE_UPSCALING AND NOT LEVELUP_ENABLE_WEBRTC)
    message(STATUS "Use ENABLE_UPSCALING")
    if (PLATFORM_SWITCH AND USE_DEKO3D_RENDERER)
        set(SUPPORT_UPSCALING ON)
    elseif (PLATFORM_APPLE AND USE_METAL_RENDERER)
        set(SUPPORT_UPSCALING ON)
    else ()
        message(FATAL_ERROR "ENABLE_UPSCALING=ON is only supported with the Switch deko3d renderer or Apple Metal renderer")
    endif ()
endif ()

set(CMAKE_PREFIX_PATH ${CMAKE_PREFIX_PATH} "${EXTERN_PATH}/cmake")
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${EXTERN_PATH}/cmake")
#find_package(PkgConfig REQUIRED)

# project info
project(Moonlight)
include(GNUInstallDirs)
if (APPLE AND USE_SDL3)
    enable_language(OBJC)
endif ()
if (PLATFORM_IOS OR PLATFORM_VISIONOS)
    enable_language(Swift)
    set(CMAKE_Swift_LANGUAGE_VERSION 5)
endif ()

if (PLATFORM_IOS OR PLATFORM_TVOS OR PLATFORM_VISIONOS)
    moonlight_prepare_apple_mobile_vcpkg()
endif ()

set(VERSION_MAJOR "1")
set(VERSION_MINOR "6")
set(VERSION_ALTER "0")
set(VERSION_BUILD "1")
# 版本默认值；各平台壳仓在 configure 时用 -DLEVELUP_VERSION=<壳仓版本> 覆盖。
if (NOT DEFINED LEVELUP_VERSION)
    set(LEVELUP_VERSION "0.5.6")
endif ()

option(LEVELUP_RX_PROFILE "Instrument the Switch 1 receive and heartbeat path" OFF)
if (LEVELUP_RX_PROFILE AND PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2 AND LEVELUP_ENABLE_WEBRTC)
    execute_process(COMMAND git describe --tags --exact-match --match "v[0-9]*"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE _rx_tag
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if (NOT _rx_tag MATCHES "^v([0-9]+[.][0-9]+[.][0-9]+)$")
        message(FATAL_ERROR "RX profile requires a local vX.Y.Z tag at HEAD")
    endif ()
    set(LEVELUP_VERSION "${CMAKE_MATCH_1}")
    set(LEVELUP_RX_ACTIVE ON)
endif ()


if (LEVELUP_ENABLE_WEBRTC)
    set(MOONLIGHT_APP_VERSION "${LEVELUP_VERSION}")
else ()
    set(MOONLIGHT_APP_VERSION "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_ALTER}")
endif ()
set(PACKAGE_NAME "ru.xitrix.Moonlight")
set(PSN_TITLE_ID  "MNTL00000")
set(PSN_VERSION  "01.06")
set(PROJECT_AUTHOR "XITRIX")
set(PROJECT_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/img/levelup_icon.jpg)
set(PROJECT_RESOURCES ${CMAKE_CURRENT_SOURCE_DIR}/resources)

if (PLATFORM_DESKTOP AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT USE_LIBROMFS)
    # Resources are resolved at runtime by brls::getResourcesPath() (patched via
    # scripts/patch_borealis_resource_path.py): LEVELUP_RESOURCE_DIR, the
    # working directory, or paths relative to the executable. Keep this
    # relative so no build-machine prefix such as /usr/local/share is embedded.
    set(BRLS_RESOURCES_DIR "." CACHE STRING "Installed Borealis resource prefix" FORCE)
endif ()

function(moonlight_define_multi_sdk_mbedtls_targets)
    if (TARGET MbedTLS::mbedcrypto)
        return()
    endif ()

    set(_moonlight_mbedtls_include_dir "${MOONLIGHT_APPLE_MOBILE_VCPKG_INCLUDE_DIR}")

    add_library(MbedTLS::mbedcrypto INTERFACE IMPORTED GLOBAL)
    set_target_properties(MbedTLS::mbedcrypto PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${_moonlight_mbedtls_include_dir}"
        INTERFACE_LINK_LIBRARIES "mbedcrypto")

    add_library(MbedTLS::mbedx509 INTERFACE IMPORTED GLOBAL)
    set_target_properties(MbedTLS::mbedx509 PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${_moonlight_mbedtls_include_dir}"
        INTERFACE_LINK_LIBRARIES "mbedx509;MbedTLS::mbedcrypto")

    add_library(MbedTLS::mbedtls INTERFACE IMPORTED GLOBAL)
    set_target_properties(MbedTLS::mbedtls PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${_moonlight_mbedtls_include_dir}"
        INTERFACE_LINK_LIBRARIES "mbedtls;MbedTLS::mbedx509;MbedTLS::mbedcrypto")

    if (NOT TARGET mbed::crypto)
        add_library(mbed::crypto INTERFACE IMPORTED GLOBAL)
        set_target_properties(mbed::crypto PROPERTIES
            INTERFACE_LINK_LIBRARIES "MbedTLS::mbedcrypto")
    endif ()

    if (NOT TARGET mbed::x509)
        add_library(mbed::x509 INTERFACE IMPORTED GLOBAL)
        set_target_properties(mbed::x509 PROPERTIES
            INTERFACE_LINK_LIBRARIES "MbedTLS::mbedx509")
    endif ()

    if (NOT TARGET mbed::tls)
        add_library(mbed::tls INTERFACE IMPORTED GLOBAL)
        set_target_properties(mbed::tls PROPERTIES
            INTERFACE_LINK_LIBRARIES "MbedTLS::mbedtls")
    endif ()
endfunction()

if (DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
    set(_moonlight_vcpkg_triplet_dir "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
    if (EXISTS "${_moonlight_vcpkg_triplet_dir}")
        list(PREPEND CMAKE_PREFIX_PATH "${_moonlight_vcpkg_triplet_dir}")
        list(APPEND CMAKE_FIND_ROOT_PATH "${_moonlight_vcpkg_triplet_dir}")
    endif ()
endif ()

add_definitions(
        -DAPP_VERSION="${MOONLIGHT_APP_VERSION}"
        -Dcimg_display=0
        -Dcimg_use_png
        -Dcimg_no_system_calls
        -DBRLS_I18N_PREFIX=\"main/\")

if (PLATFORM_PSV OR PLATFORM_ANDROID)
    set(USE_OPENSSL_CRYPTO ON)
else ()
    set(USE_MBEDTLS_CRYPTO ON)
endif ()

if (PLATFORM_PSV)
    set(MULTICAST_DISABLED ON)
endif ()

if (USE_LIBROMFS)
    add_libromfs(${PROJECT_NAME} ${PROJECT_RESOURCES})
endif ()

if (USE_MBEDTLS_CRYPTO)
    if (MOONLIGHT_APPLE_MOBILE_USE_MULTI_SDK)
        set(MBEDTLS_INCLUDE_DIRS "${MOONLIGHT_APPLE_MOBILE_VCPKG_INCLUDE_DIR}")
        moonlight_define_multi_sdk_mbedtls_targets()
    elseif (PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2 AND LEVELUP_ENABLE_WEBRTC)
        find_package(MbedTLS CONFIG REQUIRED
            PATHS "${LEVELUP_SWITCH_DEPS_PREFIX}/lib/cmake/MbedTLS"
            NO_DEFAULT_PATH)
        set(MBEDTLS_INCLUDE_DIRS "${LEVELUP_SWITCH_DEPS_PREFIX}/include")
        set(CMAKE_NO_SYSTEM_FROM_IMPORTED ON)
        set(CMAKE_C_FLAGS "-I${LEVELUP_SWITCH_DEPS_PREFIX}/include ${CMAKE_C_FLAGS}")
        set(CMAKE_CXX_FLAGS "-I${LEVELUP_SWITCH_DEPS_PREFIX}/include ${CMAKE_CXX_FLAGS}")
    else ()
        find_package(MbedTLS REQUIRED COMPONENTS crypto tls x509)
    endif ()
    add_compile_definitions(USE_MBEDTLS_CRYPTO)
elseif (USE_OPENSSL_CRYPTO)
    find_package(OpenSSL REQUIRED)
    add_definitions(-DUSE_OPENSSL_CRYPTO)
endif ()

unset(_moonlight_vcpkg_triplet_dir)

# --- 本地 borealis 补丁：通知胶囊贴右上角 -------------------------------------
# extern/borealis 的上游实现用硬编码 Application::ORIGINAL_WINDOW_WIDTH(1280) 算通知的
# X 偏移，只有 contentWidth 正好 1280（Switch 掌机/底座）时才真的贴边；PC 放大窗口、4K、
# 高 DPI 平板上通知会浮到屏幕中间。这里在配置阶段幂等地打补丁，保证 CI / NAS / 本机任何
# 构建路径都带上修复（没装 python3 就跳过，可手动执行 scripts/patch_borealis_notification_anchor.py）。
set(LEVELUP_BOREALIS_PATCH_LOG "")
foreach (_patch_script
        patch_borealis_notification_anchor.py)
    if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/${_patch_script}")
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if (Python3_Interpreter_FOUND)
            execute_process(
                COMMAND "${Python3_EXECUTABLE}"
                        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/${_patch_script}"
                        "${CMAKE_CURRENT_SOURCE_DIR}/extern/borealis"
                OUTPUT_VARIABLE _patch_out
                ERROR_VARIABLE _patch_err
                RESULT_VARIABLE _patch_rc)
            string(STRIP "${_patch_out}" _patch_out)
            if (NOT _patch_rc EQUAL 0)
                message(WARNING "borealis patch ${_patch_script} failed: ${_patch_err}")
            else ()
                string(APPEND LEVELUP_BOREALIS_PATCH_LOG "${_patch_script}: ${_patch_out}; ")
            endif ()
        else ()
            string(APPEND LEVELUP_BOREALIS_PATCH_LOG "${_patch_script}: skipped (no python3); ")
        endif ()
    endif ()
endforeach ()
if (NOT "${LEVELUP_BOREALIS_PATCH_LOG}" STREQUAL "")
    message(STATUS "borealis patches -> ${LEVELUP_BOREALIS_PATCH_LOG}")
endif ()

set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
add_subdirectory(extern)
if ((PLATFORM_IOS OR PLATFORM_VISIONOS) AND TARGET borealis)
    get_target_property(_borealis_interface_options borealis INTERFACE_COMPILE_OPTIONS)
    if (_borealis_interface_options)
        set(_moonlight_borealis_interface_options)
        foreach (_option IN LISTS _borealis_interface_options)
            if (_option MATCHES "^-DBRLS_RESOURCES=" OR
                    _option STREQUAL "-DYG_ENABLE_EVENTS" OR
                    _option STREQUAL "-ffunction-sections" OR
                    _option STREQUAL "-fdata-sections")
                list(APPEND _moonlight_borealis_interface_options
                        "$<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:${_option}>")
            else ()
                list(APPEND _moonlight_borealis_interface_options "${_option}")
            endif ()
        endforeach ()
        set_target_properties(borealis PROPERTIES
                INTERFACE_COMPILE_OPTIONS "${_moonlight_borealis_interface_options}")
    endif ()
    unset(_moonlight_borealis_interface_options)
    unset(_borealis_interface_options)
endif ()

# setting src and include
if (LEVELUP_ENABLE_WEBRTC AND PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2)
    set(MAIN_SRC
        app/src/main.cpp
        app/src/forwarder_maker.cpp
        app/src/streaming/AVFrameHolder.cpp)
    file(GLOB LEVELUP_SRC CONFIGURE_DEPENDS
        app/src/levelup/*.cpp
        app/src/levelup/ui/*.cpp)
    list(APPEND MAIN_SRC ${LEVELUP_SRC})
else ()
    #file(GLOB_RECURSE MAIN_SRC app/src/*.cpp )
    file(GLOB MAIN_SRC CONFIGURE_DEPENDS
        app/src/*.cpp
        app/src/crypto/*.cpp
        app/src/gestures/*.cpp
        app/src/keyboards/*.cpp
        app/src/libgamestream/*.cpp
        app/src/streaming/*.cpp
        app/src/streaming/audio/*.cpp
        app/src/streaming/ffmpeg/*.cpp
        app/src/streaming/switch/*.cpp
        app/src/views/*.cpp
        app/src/utils/*.cpp)

    if (LEVELUP_ENABLE_WEBRTC)
        file(GLOB LEVELUP_SRC CONFIGURE_DEPENDS
            app/src/levelup/*.cpp
            app/src/levelup/ui/*.cpp)
        list(APPEND MAIN_SRC ${LEVELUP_SRC})
    endif ()
endif ()

if (MOONLIGHT_APPLE_MOBILE_USE_MULTI_SDK)
    list(APPEND APP_PLATFORM_INCLUDE "${MOONLIGHT_APPLE_MOBILE_VCPKG_INCLUDE_DIR}")
endif ()

if (PLATFORM_SWITCH)
    list(REMOVE_ITEM MAIN_SRC ${CMAKE_CURRENT_SOURCE_DIR}/app/src/streaming/audio/SDLAudioRenderer.cpp)
endif ()

set(PLATFORM_OPTION)
if (PLATFORM_DESKTOP)
    if (WIN32)
        configure_file("${CMAKE_SOURCE_DIR}/app/platforms/windows/windows.manifest.in" "${CMAKE_BINARY_DIR}/app.manifest")
        configure_file("${CMAKE_SOURCE_DIR}/app/platforms/windows/resource.rc.in" "${CMAKE_BINARY_DIR}/resource.rc")
        set_source_files_properties(${CMAKE_BINARY_DIR}/resource.rc PROPERTIES
            OBJECT_DEPENDS "${CMAKE_BINARY_DIR}/app.manifest")
        list(APPEND MAIN_SRC ${CMAKE_BINARY_DIR}/resource.rc)
    elseif (BUNDLE_MACOS_APP)
        # list(APPEND MAIN_SRC ${CMAKE_SOURCE_DIR}/app/borealis.icns)
    endif ()
elseif (PLATFORM_SWITCH)
    set(PLATFORM_LIBS
        # base lib
        nx m
    )
    list(APPEND MAIN_SRC
            ${BOREALIS_LIBRARY}/lib/platforms/switch/switch_wrapper.c
            app/src/switch/wrapper.c
            )
elseif (PLATFORM_PSV)
    # VitaSDK itself uses __psp2__, Borealis uses __PSV__, and
    # moonlight-common-c uses __vita__ for its Vita socket implementation.
    add_definitions(-D__psp2__ -D__PSV__ -D__vita__)
elseif (PLATFORM_ANDROID)
    list(APPEND MAIN_SRC app/src/streaming/video/Android/AndroidMediaCodecVideoRenderer.cpp)
    # bionic only exports getifaddrs()/freeifaddrs() from API 24, but ICE (libjuice)
    # and SCTP (usrsctp) need them while the APK targets android-21.
    list(APPEND MAIN_SRC app/platforms/android/compat/getifaddrs_compat.c)
elseif (PLATFORM_IOS OR PLATFORM_TVOS OR PLATFORM_VISIONOS)
    list(APPEND MAIN_SRC app/platforms/ios/apple_mdns.mm)
    list(APPEND MAIN_SRC app/platforms/ios/apple_display.mm)
    if (PLATFORM_IOS OR PLATFORM_VISIONOS)
        list(APPEND MAIN_SRC app/platforms/ios/MoonlightShortcuts.swift)
    endif ()
endif ()

if (USE_METAL_RENDERER)
    list(APPEND MAIN_SRC app/src/streaming/video/Metal/MetalVideoRenderer.mm)
    list(APPEND MAIN_SRC app/src/streaming/video/Metal/streamutils.cpp)
    if (SUPPORT_UPSCALING AND PLATFORM_APPLE)
        list(APPEND MAIN_SRC app/src/streaming/video/Metal/AppleMetalFxUpscalingSupport.mm)
    endif ()
elseif (USE_D3D11_RENDERER)
    list(APPEND MAIN_SRC app/src/streaming/video/D3D11/D3D11VideoRenderer.cpp)
elseif (USE_DEKO3D_RENDERER)
    list(APPEND MAIN_SRC app/src/streaming/video/deko3d/DKVideoRenderer.cpp)
elseif (USE_VULKAN_RENDERER)
    list(APPEND MAIN_SRC app/src/streaming/video/Vulkan/VulkanVideoRenderer.cpp)
elseif (USE_GL_RENDERER)
    list(APPEND MAIN_SRC app/src/streaming/video/OpenGL/GLVideoRenderer.cpp)
endif ()

# building target
program_target(${PROJECT_NAME} "${MAIN_SRC}")
set_target_properties(${PROJECT_NAME} PROPERTIES CXX_STANDARD 20)
if (PLATFORM_SWITCH2)
    target_compile_definitions(${PROJECT_NAME} PRIVATE USE_VULKAN_RENDERER VK_USE_PLATFORM_VI_NN)
    target_include_directories(${PROJECT_NAME} PRIVATE app/src/streaming/video/Vulkan ${CMAKE_CURRENT_SOURCE_DIR}/build/switch2-generated)
    target_link_options(${PROJECT_NAME} PRIVATE "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/Moonlight.map")
    foreach (symbol viddecInitialize gsvRegisterFrame gsvGpuRegisterMemory gsvCreateNativeMemory
                    viddecImagePoolCreate viddecImagePoolClose viddecOpenDecoder
                    viddecDecoderInitialize viddecDecoderRegisterImage viddecDecoderStart)
        target_link_options(${PROJECT_NAME} PRIVATE "-Wl,--wrap=${symbol}")
    endforeach ()
endif ()
if (USE_SDL3)
    target_compile_definitions(${PROJECT_NAME} PRIVATE SDL_ENABLE_OLD_NAMES)
endif ()
if (MOONLIGHT_APPLE_MOBILE_USE_MULTI_SDK)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        XCODE_ATTRIBUTE_LIBRARY_SEARCH_PATHS[sdk=${MOONLIGHT_APPLE_MOBILE_XCODE_DEVICE_SDK}*] "$(inherited) ${MOONLIGHT_APPLE_MOBILE_VCPKG_STAGING_ROOT}/${MOONLIGHT_APPLE_MOBILE_XCODE_DEVICE_SDK}/$(CONFIGURATION)"
        XCODE_ATTRIBUTE_LIBRARY_SEARCH_PATHS[sdk=${MOONLIGHT_APPLE_MOBILE_XCODE_SIMULATOR_SDK}*] "$(inherited) ${MOONLIGHT_APPLE_MOBILE_VCPKG_STAGING_ROOT}/${MOONLIGHT_APPLE_MOBILE_XCODE_SIMULATOR_SDK}/$(CONFIGURATION)")
    target_compile_definitions(${PROJECT_NAME} PRIVATE CURL_STATICLIB)
endif ()

function(moonlight_add_apple_shortcut_resources target)
    file(GLOB MOONLIGHT_APPLE_SHORTCUT_STRING_CATALOGS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/ios/*.xcstrings")
    file(GLOB MOONLIGHT_APPLE_SHORTCUT_STRINGS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/ios/*.lproj/AppShortcuts.strings")

    set(MOONLIGHT_APPLE_SHORTCUT_RESOURCES ${MOONLIGHT_APPLE_SHORTCUT_STRING_CATALOGS})
    set_source_files_properties(${MOONLIGHT_APPLE_SHORTCUT_STRING_CATALOGS} PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources")

    set(MOONLIGHT_APPLE_SHORTCUT_STAGING_DIR "${CMAKE_CURRENT_BINARY_DIR}/apple-shortcut-resources")
    foreach (_shortcut_strings_file IN LISTS MOONLIGHT_APPLE_SHORTCUT_STRINGS)
        get_filename_component(_shortcut_lproj_dir "${_shortcut_strings_file}" DIRECTORY)
        get_filename_component(_shortcut_lproj_name "${_shortcut_lproj_dir}" NAME)
        string(REGEX REPLACE "\\.lproj$" "" _shortcut_locale "${_shortcut_lproj_name}")

        set(_staged_shortcut_strings "${MOONLIGHT_APPLE_SHORTCUT_STAGING_DIR}/${_shortcut_locale}/AppShortcuts.strings")
        file(MAKE_DIRECTORY "${MOONLIGHT_APPLE_SHORTCUT_STAGING_DIR}/${_shortcut_locale}")
        configure_file("${_shortcut_strings_file}" "${_staged_shortcut_strings}" COPYONLY)
        set_source_files_properties("${_staged_shortcut_strings}" PROPERTIES
            MACOSX_PACKAGE_LOCATION "Resources/${_shortcut_lproj_name}")
        list(APPEND MOONLIGHT_APPLE_SHORTCUT_RESOURCES "${_staged_shortcut_strings}")
    endforeach ()

    target_sources(${target} PRIVATE ${MOONLIGHT_APPLE_SHORTCUT_RESOURCES})
endfunction()


# building release file
if (PLATFORM_DESKTOP)
    if (BUNDLE_MACOS_APP)
        set(IOS_ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/mac/Images.xcassets)
        set_target_properties(${PROJECT_NAME} PROPERTIES
            MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_BUNDLE_NAME ${PROJECT_NAME}
            # MACOSX_BUNDLE_ICON_FILE "borealis.icns"
            MACOSX_BUNDLE_COPYRIGHT "Copyright 2026 ${PROJECT_AUTHOR}"
            # RESOURCE "${CMAKE_SOURCE_DIR}/app/borealis.icns"
            XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIcon"
            MACOSX_BUNDLE_GUI_IDENTIFIER "${PACKAGE_NAME}"
            MACOSX_BUNDLE_BUNDLE_VERSION "${VERSION_BUILD}"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_ALTER}"
            MACOSX_BUNDLE_LONG_VERSION_STRING "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_ALTER}"
            XCODE_ATTRIBUTE_INFOPLIST_KEY_LSApplicationCategoryType "public.app-category.games" # Not work
            XCODE_ATTRIBUTE_INSTALL_PATH $(LOCAL_APPS_DIR)
            XCODE_EMBED_RESOURCES_CODE_SIGN_ON_COPY ON # Not work
            XCODE_EMBED_FRAMEWORKS_CODE_SIGN_ON_COPY ON # Not work
        )

        set_property(
            SOURCE ${IOS_ASSETS}
            PROPERTY MACOSX_PACKAGE_LOCATION "Resources"
        )

        target_sources(${PROJECT_NAME} PRIVATE
            ${IOS_ASSETS}
        )

        add_custom_target(${PROJECT_NAME}.data
                COMMAND "${CMAKE_COMMAND}" -E copy_directory ${PROJECT_RESOURCES} ${PROJECT_NAME}.app/Contents/Resources/resources
        )
    else ()
        add_custom_target(${PROJECT_NAME}.data
                COMMAND "${CMAKE_COMMAND}" -E copy_directory ${PROJECT_RESOURCES} ${CMAKE_CURRENT_BINARY_DIR}/resources
        )
    endif ()

    if (APPLE)
        set_target_properties(${PROJECT_NAME} PROPERTIES
            INSTALL_RPATH "@executable_path/../Frameworks"
            XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@executable_path/../Frameworks")
    elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # linuxdeploy and the portable tarball put private dependencies in
        # ../lib relative to the executable. Native packages can leave that
        # directory empty and continue using system libraries.
        set_target_properties(${PROJECT_NAME} PROPERTIES
            INSTALL_RPATH "\$ORIGIN/../lib"
            BUILD_WITH_INSTALL_RPATH OFF)
    endif ()

    if (NOT USE_LIBROMFS)
        add_dependencies(${PROJECT_NAME} ${PROJECT_NAME}.data)
    endif ()
elseif (PLATFORM_PSV)
    set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12") # max heap size mode
    # PVR_PSP2 user modules expect the executable layout used by working Vita
    # Borealis applications such as wiliwili.
    vita_create_self(${PROJECT_NAME}.self ${PROJECT_NAME} UNSAFE NOASLR)
    if (USE_LIBROMFS)
        vita_create_vpk(${PROJECT_NAME}.vpk ${PSN_TITLE_ID} ${PROJECT_NAME}.self
            VERSION ${PSN_VERSION}
            NAME ${PROJECT_NAME}
            FILE ${CMAKE_SOURCE_DIR}/app/platforms/psv/sce_sys sce_sys
            FILE ${CMAKE_SOURCE_DIR}/app/platforms/psv/module/ module
            FILE ${CMAKE_SOURCE_DIR}/extern/borealis/psv/module/libpvrPSP2_WSEGL.suprx module/libpvrPSP2_WSEGL.suprx
        )
    else()
        vita_create_vpk(${PROJECT_NAME}.vpk ${PSN_TITLE_ID} ${PROJECT_NAME}.self
            VERSION ${PSN_VERSION}
            NAME ${PROJECT_NAME}
            FILE ${CMAKE_SOURCE_DIR}/resources resources
            FILE ${CMAKE_SOURCE_DIR}/app/platforms/psv/sce_sys sce_sys
            FILE ${CMAKE_SOURCE_DIR}/app/platforms/psv/module/ module
            FILE ${CMAKE_SOURCE_DIR}/extern/borealis/psv/module/libpvrPSP2_WSEGL.suprx module/libpvrPSP2_WSEGL.suprx
        )
    endif()
elseif (PLATFORM_SWITCH)
    if (USE_DEKO3D)
        gen_dksh("${PROJECT_RESOURCES}/shaders")
    endif ()
    set(MOONLIGHT_NRO_NAME "${PROJECT_NAME}")
    set(MOONLIGHT_NACP_NAME "${PROJECT_NAME}")
    set(MOONLIGHT_NACP_AUTHOR "${PROJECT_AUTHOR}")
    set(MOONLIGHT_NACP_VERSION "${MOONLIGHT_APP_VERSION}")
    set(_moonlight_nro_deps ${PROJECT_NAME})
    set(_moonlight_copy_launcher_cmd)
    if (PLATFORM_SWITCH2)
        set(MOONLIGHT_NRO_NAME "Moonlight-Switch")
    elseif (LEVELUP_ENABLE_WEBRTC)
        set(MOONLIGHT_NRO_NAME "LevelUp-NX")
        set(MOONLIGHT_NACP_NAME "LevelUp-NX")
        set(MOONLIGHT_NACP_AUTHOR "LevelUp-Switch")
        set(MOONLIGHT_NACP_VERSION "${LEVELUP_VERSION}") # 必须与对外发布的 git tag（vX.Y.Z）一致

        add_executable(levelup-launcher
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/launcher/main.c
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/launcher/nro_picker.c
        )
        target_link_libraries(levelup-launcher PRIVATE nx)
        set(_levelup_launcher_nacp "${CMAKE_CURRENT_BINARY_DIR}/levelup-launcher.nacp")
        set(_levelup_launcher_nro "${CMAKE_CURRENT_BINARY_DIR}/levelup-launcher.nro")
        add_custom_command(
            OUTPUT "${_levelup_launcher_nro}"
            DEPENDS levelup-launcher "${PROJECT_ICON}"
            COMMAND ${NX_NACPTOOL_EXE} --create "LevelUp-NX Launcher" "LevelUp-Switch" "${LEVELUP_VERSION}" "${_levelup_launcher_nacp}"
            COMMAND ${NX_ELF2NRO_EXE} "$<TARGET_FILE:levelup-launcher>" "${_levelup_launcher_nro}" --icon=${PROJECT_ICON} --nacp=${_levelup_launcher_nacp}
        )
        add_custom_target(levelup-launcher.nro DEPENDS "${_levelup_launcher_nro}")
        list(APPEND _moonlight_nro_deps levelup-launcher.nro)
        set(_moonlight_copy_launcher_cmd
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/resources/levelup
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_levelup_launcher_nro}" "${CMAKE_BINARY_DIR}/resources/levelup/launcher.nro"
        )
    endif ()
    if (LEVELUP_ENABLE_WEBRTC AND NOT PLATFORM_SWITCH2)
        add_custom_target(${MOONLIGHT_NRO_NAME}.nro DEPENDS ${_moonlight_nro_deps}
            COMMAND ${NX_NACPTOOL_EXE} --create "${MOONLIGHT_NACP_NAME}" "${MOONLIGHT_NACP_AUTHOR}" "${MOONLIGHT_NACP_VERSION}" ${PROJECT_NAME}.nacp --titleid=${PROJECT_TITLEID}
            COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_BINARY_DIR}/resources
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/resources/levelup
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/resources/forwarder/control
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/resources/forwarder/exefs
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/resources/img/sys
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/resources/material
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/resources/shaders
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/resources/i18n/zh-Hans
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/resources/i18n/en-US
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/levelup/games_library.json ${CMAKE_BINARY_DIR}/resources/levelup/games_library.json
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/forwarder/control/icon_AmericanEnglish.dat ${CMAKE_BINARY_DIR}/resources/forwarder/control/icon_AmericanEnglish.dat
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/forwarder/exefs/main ${CMAKE_BINARY_DIR}/resources/forwarder/exefs/main
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/forwarder/exefs/main.npdm ${CMAKE_BINARY_DIR}/resources/forwarder/exefs/main.npdm
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/img/levelup_96.png ${CMAKE_BINARY_DIR}/resources/img/levelup_96.png
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/img/levelup_icon.jpg ${CMAKE_BINARY_DIR}/resources/img/levelup_icon.jpg
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/img/sys/cursor.png ${CMAKE_BINARY_DIR}/resources/img/sys/cursor.png
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/material/MaterialIcons-Regular.ttf ${CMAKE_BINARY_DIR}/resources/material/MaterialIcons-Regular.ttf
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/shaders/basic_vsh.dksh ${CMAKE_BINARY_DIR}/resources/shaders/basic_vsh.dksh
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/shaders/texture_fsh.dksh ${CMAKE_BINARY_DIR}/resources/shaders/texture_fsh.dksh
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/shaders/color_fsh.dksh ${CMAKE_BINARY_DIR}/resources/shaders/color_fsh.dksh
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/shaders/fill_vsh.dksh ${CMAKE_BINARY_DIR}/resources/shaders/fill_vsh.dksh
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/shaders/fill_fsh.dksh ${CMAKE_BINARY_DIR}/resources/shaders/fill_fsh.dksh
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/shaders/fill_aa_fsh.dksh ${CMAKE_BINARY_DIR}/resources/shaders/fill_aa_fsh.dksh
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/i18n/zh-Hans/main.json ${CMAKE_BINARY_DIR}/resources/i18n/zh-Hans/main.json
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PROJECT_RESOURCES}/i18n/en-US/main.json ${CMAKE_BINARY_DIR}/resources/i18n/en-US/main.json
            ${_moonlight_copy_launcher_cmd}
            COMMAND ${NX_ELF2NRO_EXE} ${PROJECT_NAME}.elf ${MOONLIGHT_NRO_NAME}.nro --icon=${PROJECT_ICON} --nacp=${PROJECT_NAME}.nacp --romfsdir=${CMAKE_BINARY_DIR}/resources
        )
    else ()
        add_custom_target(${MOONLIGHT_NRO_NAME}.nro DEPENDS ${_moonlight_nro_deps}
            COMMAND ${NX_NACPTOOL_EXE} --create "${MOONLIGHT_NACP_NAME}" "${MOONLIGHT_NACP_AUTHOR}" "${MOONLIGHT_NACP_VERSION}" ${PROJECT_NAME}.nacp --titleid=${PROJECT_TITLEID}
            COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_BINARY_DIR}/resources
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_RESOURCES} ${CMAKE_BINARY_DIR}/resources
            COMMAND ${CMAKE_COMMAND} -E remove_directory ${CMAKE_BINARY_DIR}/resources/font
            ${_moonlight_copy_launcher_cmd}
            COMMAND ${NX_ELF2NRO_EXE} ${PROJECT_NAME}.elf ${MOONLIGHT_NRO_NAME}.nro --icon=${PROJECT_ICON} --nacp=${PROJECT_NAME}.nacp --romfsdir=${CMAKE_BINARY_DIR}/resources
        )
    endif ()
    if (PLATFORM_SWITCH2)
        list(APPEND APP_PLATFORM_LIB ZLIB::ZLIB)
    elseif (LEVELUP_USE_MIN_FFMPEG)
        list(APPEND APP_PLATFORM_LIB z)
    else ()
        list(APPEND APP_PLATFORM_LIB dav1d z)
    endif ()
elseif (PLATFORM_ANDROID)
    list(APPEND APP_PLATFORM_LIB android)
    target_link_libraries(${PROJECT_NAME} PRIVATE 
    # ${CMAKE_CURRENT_SOURCE_DIR}/extern/borealis/library/lib/extern/angle/android/arm64-v8a/libEGL_angle.so
    # ${CMAKE_CURRENT_SOURCE_DIR}/extern/borealis/library/lib/extern/angle/android/arm64-v8a/libGLESv2_angle.so
    )
elseif (PLATFORM_IOS)
    ios_bundle(
            "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/ios/iphoneos/Splash.storyboard"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/ios/Images.xcassets"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/ios/iOSBundleInfo.plist.in"
            ${PROJECT_NAME}
            "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_ALTER}"
            "${VERSION_BUILD}")

    set_target_properties(${PROJECT_NAME} PROPERTIES 
        INSTALL_RPATH @executable_path/Frameworks
        XCODE_EMBED_FRAMEWORKS_CODE_SIGN_ON_COPY ON
        MACOSX_BUNDLE_COPYRIGHT "Copyright 2026 ${PROJECT_AUTHOR}"
        XCODE_ATTRIBUTE_ALWAYS_EMBED_SWIFT_STANDARD_LIBRARIES YES
        XCODE_ATTRIBUTE_CURRENT_PROJECT_VERSION "${VERSION_BUILD}"
        XCODE_ATTRIBUTE_INFOPLIST_KEY_GCSupportsGameMode YES
        XCODE_ATTRIBUTE_INFOPLIST_KEY_GCSupportsControllerUserInteraction YES
        XCODE_ATTRIBUTE_INFOPLIST_KEY_LSSupportsGameMode YES
        XCODE_ATTRIBUTE_INFOPLIST_KEY_LSApplicationCategoryType "public.app-category.games"
        XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@executable_path/Frameworks"
        XCODE_ATTRIBUTE_FRAMEWORK_SEARCH_PATHS "${CMAKE_CURRENT_SOURCE_DIR}/extern/borealis/library/lib/extern/angle/ios/"
        XCODE_ATTRIBUTE_INSTALL_PATH $(LOCAL_APPS_DIR))

    moonlight_add_apple_shortcut_resources(${PROJECT_NAME})
elseif (PLATFORM_VISIONOS)
    ios_bundle(
            "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/ios/iphoneos/Splash.storyboard"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/ios/Images.xcassets"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/ios/iOSBundleInfo.plist.in"
            ${PROJECT_NAME}
            "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_ALTER}"
            "${VERSION_BUILD}")

    set_target_properties(${PROJECT_NAME} PROPERTIES
        INSTALL_RPATH @executable_path/Frameworks
        XCODE_EMBED_FRAMEWORKS_CODE_SIGN_ON_COPY ON
        MACOSX_BUNDLE_COPYRIGHT "Copyright 2026 ${PROJECT_AUTHOR}"
        XCODE_ATTRIBUTE_ALWAYS_EMBED_SWIFT_STANDARD_LIBRARIES YES
        XCODE_ATTRIBUTE_CURRENT_PROJECT_VERSION "${VERSION_BUILD}"
        XCODE_ATTRIBUTE_INFOPLIST_KEY_GCSupportsGameMode YES
        XCODE_ATTRIBUTE_INFOPLIST_KEY_GCSupportsControllerUserInteraction YES
        XCODE_ATTRIBUTE_INFOPLIST_KEY_LSSupportsGameMode YES
        XCODE_ATTRIBUTE_INFOPLIST_KEY_LSApplicationCategoryType "public.app-category.games"
        XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@executable_path/Frameworks"
        XCODE_ATTRIBUTE_FRAMEWORK_SEARCH_PATHS "${CMAKE_CURRENT_SOURCE_DIR}/extern/borealis/library/lib/extern/angle/vision/"
        XCODE_ATTRIBUTE_INSTALL_PATH $(LOCAL_APPS_DIR)
        XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIconVisionOS")

    moonlight_add_apple_shortcut_resources(${PROJECT_NAME})
elseif (PLATFORM_TVOS)
    ios_bundle(
            "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/ios/tvos/Splash.storyboard"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/ios/Images.xcassets"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/ios/iOSBundleInfo.plist.in"
            ${PROJECT_NAME}
            "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_ALTER}"
            "${VERSION_BUILD}")
    set_target_properties(${PROJECT_NAME} PROPERTIES 
        INSTALL_RPATH @executable_path/Frameworks
        XCODE_EMBED_FRAMEWORKS_CODE_SIGN_ON_COPY ON
        MACOSX_BUNDLE_COPYRIGHT "Copyright 2026 ${PROJECT_AUTHOR}"
        XCODE_ATTRIBUTE_CURRENT_PROJECT_VERSION "${VERSION_BUILD}"
        XCODE_ATTRIBUTE_INFOPLIST_KEY_GCSupportsGameMode YES
        XCODE_ATTRIBUTE_INFOPLIST_KEY_GCSupportsControllerUserInteraction YES
        XCODE_ATTRIBUTE_INFOPLIST_KEY_LSSupportsGameMode YES
        XCODE_ATTRIBUTE_INFOPLIST_KEY_LSApplicationCategoryType "public.app-category.games"
        XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@executable_path/Frameworks"
        XCODE_ATTRIBUTE_FRAMEWORK_SEARCH_PATHS "${CMAKE_CURRENT_SOURCE_DIR}/extern/borealis/library/lib/extern/angle/tvos/"
        XCODE_ATTRIBUTE_INSTALL_PATH $(LOCAL_APPS_DIR)
        XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIconTvOS")
endif ()

target_include_directories(${PROJECT_NAME} PUBLIC
        app/include
        app/include/gestures
        app/src/crypto
        app/src/gestures
        app/src/keyboards
        app/src/libgamestream
        app/src/streaming
        app/src/streaming/audio
        app/src/streaming/ffmpeg
        app/src/streaming/switch
        app/src/streaming/video
        app/src/streaming/video/Android
        app/src/streaming/video/D3D11
        app/src/streaming/video/deko3d
        app/src/streaming/video/OpenGL
        app/src/streaming/video/Metal
        app/src/utils
        extern/CImg
        ${MBEDTLS_INCLUDE_DIRS}
        ${APP_PLATFORM_INCLUDE})
target_compile_options(${PROJECT_NAME} PRIVATE
        $<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-ffunction-sections>
        $<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-fdata-sections>
        ${APP_PLATFORM_OPTION})

if(PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2)
    if (LEVELUP_ENABLE_WEBRTC)
        set(_levelup_ffmpeg_inc "${CMAKE_CURRENT_BINARY_DIR}/switch-ffmpeg-include")
        if (LEVELUP_USE_MIN_FFMPEG)
            set(_levelup_ffmpeg_src_inc "${LEVELUP_SWITCH_FFMPEG_PREFIX}/include")
            set(_levelup_ffmpeg_inc_dirs libavcodec libavutil)
            # Clean stale include directory to avoid header/ABI mismatch when switching to minimal FFmpeg
            file(REMOVE_RECURSE "${_levelup_ffmpeg_inc}")
        else ()
            set(_levelup_ffmpeg_src_inc "${CMAKE_CURRENT_SOURCE_DIR}/lib/switch/include")
            set(_levelup_ffmpeg_inc_dirs libavcodec libavformat libavutil libswresample)
        endif ()
        file(MAKE_DIRECTORY "${_levelup_ffmpeg_inc}")
        foreach (_ffmpeg_dir IN LISTS _levelup_ffmpeg_inc_dirs)
            if (NOT EXISTS "${_levelup_ffmpeg_inc}/${_ffmpeg_dir}")
                file(CREATE_LINK
                    "${_levelup_ffmpeg_src_inc}/${_ffmpeg_dir}"
                    "${_levelup_ffmpeg_inc}/${_ffmpeg_dir}"
                    SYMBOLIC
                    RESULT _ffmpeg_link_res)
                if (NOT _ffmpeg_link_res EQUAL 0)
                    file(COPY "${_levelup_ffmpeg_src_inc}/${_ffmpeg_dir}"
                        DESTINATION "${_levelup_ffmpeg_inc}")
                endif ()
            endif ()
        endforeach ()
        target_include_directories(${PROJECT_NAME} BEFORE PRIVATE
            "${LEVELUP_SWITCH_DEPS_PREFIX}/include"
            "${_levelup_ffmpeg_inc}"
        )
    else ()
        target_include_directories(${PROJECT_NAME} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/lib/switch/include
        )
    endif ()
endif ()

if (PLATFORM_DESKTOP AND LEVELUP_ENABLE_WEBRTC)
    set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME "LevelUP")
endif ()
if (LEVELUP_ENABLE_WEBRTC)
    target_compile_definitions(${PROJECT_NAME} PRIVATE LEVELUP_ENABLE_WEBRTC=1 LEVELUP_USE_BRLS_LOG=1)
    if (PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2)
        target_compile_definitions(${PROJECT_NAME} PRIVATE LEVELUP_SRTP_RECOVERY=1)
        target_link_options(${PROJECT_NAME} PRIVATE
            "-Wl,--wrap=srtp_unprotect"
            "-Wl,--wrap=srtp_unprotect_rtcp")
    endif()
    if (LEVELUP_RX_ACTIVE)
        target_compile_definitions(${PROJECT_NAME} PRIVATE LEVELUP_RX_PROFILE=1)
        target_link_options(${PROJECT_NAME} PRIVATE "-Wl,--wrap=recvfrom")
    endif()
    target_include_directories(${PROJECT_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/app/src
        ${CMAKE_CURRENT_SOURCE_DIR}/app/src/levelup
    )
endif ()

set(MOONLIGHT_APP_SDL_LIBS)
if (USE_SDL3)
    list(APPEND MOONLIGHT_APP_SDL_LIBS SDL3::SDL3)
elseif (USE_SDL2 AND NOT PLATFORM_ANDROID)
    if (TARGET SDL2::SDL2)
        list(APPEND MOONLIGHT_APP_SDL_LIBS SDL2::SDL2)
        if (WIN32 AND TARGET SDL2::SDL2main)
            list(APPEND MOONLIGHT_APP_SDL_LIBS SDL2::SDL2main)
        endif ()
    elseif (TARGET SDL2::SDL2-static)
        list(APPEND MOONLIGHT_APP_SDL_LIBS SDL2::SDL2-static)
    else ()
        find_package(SDL2 REQUIRED)
        if (TARGET SDL2::SDL2)
            list(APPEND MOONLIGHT_APP_SDL_LIBS SDL2::SDL2)
        elseif (TARGET SDL2::SDL2-static)
            list(APPEND MOONLIGHT_APP_SDL_LIBS SDL2::SDL2-static)
        elseif (SDL2_LIBRARIES)
            list(APPEND MOONLIGHT_APP_SDL_LIBS ${SDL2_LIBRARIES})
        else ()
            message(FATAL_ERROR "SDL2 requested but no SDL2 target was found")
        endif ()
    endif ()
endif ()

set(MOONLIGHT_APP_FFMPEG_LIBS)
set(MOONLIGHT_APP_MISC_LIBS)
if (MOONLIGHT_APPLE_MOBILE_USE_MULTI_SDK)
    list(APPEND MOONLIGHT_APP_FFMPEG_LIBS avcodec avformat avutil swresample)
    list(APPEND MOONLIGHT_APP_MISC_LIBS jansson expat zstd opus png16 z)
else ()
        find_package(CURL REQUIRED)
    if (PLATFORM_SWITCH2)
        find_package(Jansson MODULE REQUIRED)
        find_package(EXPAT MODULE REQUIRED)
        find_package(PNG MODULE REQUIRED)
    elseif (NOT (PLATFORM_SWITCH AND LEVELUP_ENABLE_WEBRTC))
        find_package(Jansson REQUIRED)
        find_package(EXPAT REQUIRED)
        find_package(PNG REQUIRED)
    endif ()

    find_library(OPUS_LIBRARY opus)
    message("opus: ${OPUS_LIBRARY}")

    if(PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2)
        if (LEVELUP_USE_MIN_FFMPEG)
            list(APPEND MOONLIGHT_APP_FFMPEG_LIBS
                ${LEVELUP_SWITCH_FFMPEG_PREFIX}/lib/libavcodec.a
                ${LEVELUP_SWITCH_FFMPEG_PREFIX}/lib/libavutil.a)
        elseif (LEVELUP_ENABLE_WEBRTC)
            list(APPEND MOONLIGHT_APP_FFMPEG_LIBS
                ${CMAKE_CURRENT_SOURCE_DIR}/lib/switch/libavcodec.a
                ${CMAKE_CURRENT_SOURCE_DIR}/lib/switch/libavutil.a
                ${CMAKE_CURRENT_SOURCE_DIR}/lib/switch/libswresample.a)
        else ()
            list(APPEND MOONLIGHT_APP_FFMPEG_LIBS
                ${CMAKE_CURRENT_SOURCE_DIR}/lib/switch/libavcodec.a
                ${CMAKE_CURRENT_SOURCE_DIR}/lib/switch/libavformat.a
                ${CMAKE_CURRENT_SOURCE_DIR}/lib/switch/libavutil.a
                ${CMAKE_CURRENT_SOURCE_DIR}/lib/switch/libswresample.a)
        endif ()
    else()
        find_library(AVCODEC_LIBRARY avcodec)
        message("avcodec: ${AVCODEC_LIBRARY}")

        find_library(AVFORMAT_LIBRARY avformat)
        message("avformat: ${AVFORMAT_LIBRARY}")

        find_library(AVUTIL_LIBRARY avutil)
        message("avutil: ${AVUTIL_LIBRARY}")

        find_library(SWRESAMPLE_LIBRARY swresample)
        message("swresample: ${SWRESAMPLE_LIBRARY}")

        get_filename_component(_moonlight_ffmpeg_library_dir
            "${AVCODEC_LIBRARY}" DIRECTORY)
        get_filename_component(_moonlight_ffmpeg_prefix
            "${_moonlight_ffmpeg_library_dir}/../.." ABSOLUTE)
        find_path(MOONLIGHT_FFMPEG_INCLUDE_DIR
            NAMES libavcodec/avcodec.h
            HINTS "${_moonlight_ffmpeg_prefix}/include"
            PATH_SUFFIXES "${CMAKE_LIBRARY_ARCHITECTURE}")
        if (NOT MOONLIGHT_FFMPEG_INCLUDE_DIR)
            message(FATAL_ERROR "Could not locate the FFmpeg development headers")
        endif ()
        target_include_directories(${PROJECT_NAME} PRIVATE
            "${MOONLIGHT_FFMPEG_INCLUDE_DIR}")

        list(APPEND MOONLIGHT_APP_FFMPEG_LIBS
            ${AVCODEC_LIBRARY}
            ${AVUTIL_LIBRARY}
            ${AVFORMAT_LIBRARY}
            ${SWRESAMPLE_LIBRARY})

        if (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
            PLATFORM_DESKTOP AND MOONLIGHT_LINUX_REQUIRE_VAAPI)
            include(CheckCSourceRuns)
            set(_moonlight_saved_required_libraries "${CMAKE_REQUIRED_LIBRARIES}")
            set(_moonlight_saved_required_includes "${CMAKE_REQUIRED_INCLUDES}")
            set(CMAKE_REQUIRED_LIBRARIES
                "${AVCODEC_LIBRARY};${AVUTIL_LIBRARY}")
            set(CMAKE_REQUIRED_INCLUDES "${MOONLIGHT_FFMPEG_INCLUDE_DIR}")
            unset(MOONLIGHT_FFMPEG_HAS_REQUIRED_VAAPI CACHE)
            check_c_source_runs([=[
                #include <libavcodec/avcodec.h>
                #include <libavutil/hwcontext.h>

                static int codec_supports_vaapi(enum AVCodecID id) {
                    const AVCodec *codec = avcodec_find_decoder(id);
                    if (codec == 0) {
                        return 0;
                    }

                    for (int index = 0; ; ++index) {
                        const AVCodecHWConfig *config =
                            avcodec_get_hw_config(codec, index);
                        if (config == 0) {
                            return 0;
                        }
                        if (config->device_type == AV_HWDEVICE_TYPE_VAAPI &&
                            (config->methods &
                             AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) != 0) {
                            return 1;
                        }
                    }
                }

                int main(void) {
                    return codec_supports_vaapi(AV_CODEC_ID_H264) &&
                                   codec_supports_vaapi(AV_CODEC_ID_HEVC)
                               ? 0
                               : 1;
                }
            ]=] MOONLIGHT_FFMPEG_HAS_REQUIRED_VAAPI)
            set(CMAKE_REQUIRED_LIBRARIES "${_moonlight_saved_required_libraries}")
            set(CMAKE_REQUIRED_INCLUDES "${_moonlight_saved_required_includes}")
            unset(_moonlight_saved_required_libraries)
            unset(_moonlight_saved_required_includes)

            if (NOT MOONLIGHT_FFMPEG_HAS_REQUIRED_VAAPI)
                message(FATAL_ERROR
                    "The selected FFmpeg libraries do not expose VA-API "
                    "hardware configurations for both H.264 and HEVC. "
                    "Install a VA-API-enabled FFmpeg build or configure with "
                    "-DMOONLIGHT_LINUX_REQUIRE_VAAPI=OFF for a developer-only "
                    "software-decoding build.")
            endif ()
        endif ()
        unset(_moonlight_ffmpeg_library_dir)
        unset(_moonlight_ffmpeg_prefix)
    endif ()

    find_library(ZSTD_LIBRARY zstd)
    message("zstd: ${ZSTD_LIBRARY}")
    if (PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2 AND LEVELUP_ENABLE_WEBRTC)
        list(APPEND MOONLIGHT_APP_MISC_LIBS
            ${ZSTD_LIBRARY}
            ${OPUS_LIBRARY})
    else ()
        list(APPEND MOONLIGHT_APP_MISC_LIBS
            Jansson::Jansson
            EXPAT::EXPAT
            ${ZSTD_LIBRARY}
            ${OPUS_LIBRARY}
            PNG::PNG)
    endif ()
endif ()

# Recompiled CURL with Mbedtls support for Switch
if(PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2 AND NOT LEVELUP_ENABLE_WEBRTC)
    target_link_libraries(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/lib/switch/libcurl.a)
elseif (MOONLIGHT_APPLE_MOBILE_USE_MULTI_SDK)
    target_link_libraries(${PROJECT_NAME} PRIVATE curl)
else()
    target_link_libraries(${PROJECT_NAME} PRIVATE CURL::libcurl)
endif ()

target_link_libraries(${PROJECT_NAME} PRIVATE
        borealis
        ${MOONLIGHT_APP_MISC_LIBS}
        ${MOONLIGHT_APP_FFMPEG_LIBS}
        ${MOONLIGHT_APP_SDL_LIBS}
        ${APP_PLATFORM_LIB})

if (NOT (LEVELUP_ENABLE_WEBRTC AND PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2))
    target_link_libraries(${PROJECT_NAME} PRIVATE moonlight-common-c)
    if (MULTICAST_DISABLED)
        add_definitions(-DMULTICAST_DISABLED)
    else ()
        target_link_libraries(${PROJECT_NAME} PRIVATE mdns)
    endif ()
elseif (MULTICAST_DISABLED)
    add_definitions(-DMULTICAST_DISABLED)
endif ()

if (PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2 AND LEVELUP_ENABLE_WEBRTC)
    target_link_options(${PROJECT_NAME} PRIVATE "-Wl,--gc-sections")
    # Tiered Release optimization: -Os for large cold UI/HTTP/installer TUs to shrink .nro
    # and protect Cortex-A57 48KB L1 I-Cache; -O3 for per-packet / per-frame hot paths.
    set_source_files_properties(
        app/src/levelup/ui/lobby_activity.cpp
        app/src/levelup/updater.cpp
        app/src/levelup/store.cpp
        app/src/forwarder_maker.cpp
        app/src/levelup/api_client.cpp
        app/src/levelup/ytcx_client.cpp
        PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:-Os>"
    )
    set_source_files_properties(
        app/src/levelup/h264_depacketizer.cpp
        app/src/levelup/video_pipeline.cpp
        app/src/levelup/audio_player.cpp
        app/src/levelup/switch_input_bridge.cpp
        app/src/levelup/input_packet.cpp
        app/src/streaming/AVFrameHolder.cpp
        app/src/streaming/video/deko3d/DKVideoRenderer.cpp
        PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:-O3>"
    )
endif ()

if (LEVELUP_ENABLE_WEBRTC)
    if ((PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2) OR ZSTD_LIBRARY)
        target_compile_definitions(${PROJECT_NAME} PRIVATE LEVELUP_HAS_ZSTD=1)
    endif ()
endif ()

if (PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2 AND LEVELUP_ENABLE_WEBRTC)
    target_link_libraries(${PROJECT_NAME} PRIVATE
            "${LEVELUP_SWITCH_DEPS_PREFIX}/lib/libdatachannel.a"
            "${LEVELUP_SWITCH_DEPS_PREFIX}/lib/libusrsctp.a"
            "${LEVELUP_SWITCH_DEPS_PREFIX}/lib/libjuice.a"
            "${LEVELUP_SWITCH_DEPS_PREFIX}/lib/libsrtp2.a")
elseif (PLATFORM_DESKTOP AND LEVELUP_ENABLE_WEBRTC)
    find_package(LibDataChannel 0.24 CONFIG REQUIRED)
    target_link_libraries(${PROJECT_NAME} PRIVATE LibDataChannel::LibDataChannel)
elseif (PLATFORM_ANDROID AND LEVELUP_ENABLE_WEBRTC)
    # Android builds the whole LevelUp UI (lobby / cloud session) on top of the
    # same libdatachannel stack as desktop; the vcpkg manifest in
    # app/platforms/android-project/app/jni provides it (static only).
    find_package(LibDataChannel 0.24 CONFIG REQUIRED)
    find_package(nlohmann_json CONFIG REQUIRED)
    if (TARGET LibDataChannel::LibDataChannel)
        target_link_libraries(${PROJECT_NAME} PRIVATE LibDataChannel::LibDataChannel)
    elseif (TARGET LibDataChannel::LibDataChannelStatic)
        target_link_libraries(${PROJECT_NAME} PRIVATE LibDataChannel::LibDataChannelStatic)
    else ()
        message(FATAL_ERROR "libdatachannel was found but exposes no linkable target")
    endif ()
    target_link_libraries(${PROJECT_NAME} PRIVATE nlohmann_json::nlohmann_json)
endif ()

if (LEVELUP_ENABLE_WEBRTC)
    # libdatachannel changed RtcpReceivingSession and RtcpRemb between snapshots:
    # 0.21 lacks pushFIR() and uses setSsrc(int, ...), whereas 0.24+ and Switch
    # prebuilt expose pushFIR() and setSSRC(int, ...). Inspect the active
    # LibDataChannel headers on all non-Switch targets.
    if (PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2)
        target_compile_definitions(${PROJECT_NAME} PRIVATE LEVELUP_RTC_HAS_FIR=1)
    else ()
        set(_levelup_rtc_inc_candidates)
        foreach (_rtc_tgt LibDataChannel::LibDataChannel LibDataChannel::LibDataChannelStatic)
            if (TARGET ${_rtc_tgt})
                get_target_property(_rtc_tgt_inc ${_rtc_tgt} INTERFACE_INCLUDE_DIRECTORIES)
                if (_rtc_tgt_inc)
                    list(APPEND _levelup_rtc_inc_candidates ${_rtc_tgt_inc})
                endif ()
            endif ()
        endforeach ()
        if (DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
            list(APPEND _levelup_rtc_inc_candidates
                "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include")
        endif ()
        set(_levelup_rtc_include)
        foreach (_rtc_dir IN LISTS _levelup_rtc_inc_candidates)
            if (EXISTS "${_rtc_dir}/rtc/rtcpreceivingsession.hpp")
                set(_levelup_rtc_include "${_rtc_dir}/rtc")
                break()
            endif ()
        endforeach ()
        if (NOT _levelup_rtc_include)
            find_path(_levelup_rtc_include_root NAMES rtc/rtcpreceivingsession.hpp)
            if (_levelup_rtc_include_root)
                set(_levelup_rtc_include "${_levelup_rtc_include_root}/rtc")
            endif ()
        endif ()
        if (_levelup_rtc_include)
            if (EXISTS "${_levelup_rtc_include}/rtcpreceivingsession.hpp")
                file(READ "${_levelup_rtc_include}/rtcpreceivingsession.hpp" _levelup_rtcp_header_text)
                if (_levelup_rtcp_header_text MATCHES "pushFIR")
                    target_compile_definitions(${PROJECT_NAME} PRIVATE LEVELUP_RTC_HAS_FIR=1)
                endif ()
            endif ()
            if (EXISTS "${_levelup_rtc_include}/rtp.hpp")
                file(READ "${_levelup_rtc_include}/rtp.hpp" _levelup_rtp_header_text)
                if (_levelup_rtp_header_text MATCHES "setSsrc" AND NOT _levelup_rtp_header_text MATCHES "setSSRC\\(int")
                    target_compile_definitions(${PROJECT_NAME} PRIVATE LEVELUP_RTC_MODERN_API=1)
                endif ()
            endif ()
        endif ()
        unset(_levelup_rtc_inc_candidates)
        unset(_levelup_rtc_include)
        unset(_levelup_rtcp_header_text)
        unset(_levelup_rtp_header_text)
    endif ()
endif ()

if (USE_MBEDTLS_CRYPTO)
    target_link_libraries(${PROJECT_NAME} PRIVATE
            MbedTLS::mbedtls
            MbedTLS::mbedx509
            MbedTLS::mbedcrypto)
    if (TARGET MbedTLS::p256m)
        target_link_libraries(${PROJECT_NAME} PRIVATE MbedTLS::p256m)
    endif ()
    if (TARGET MbedTLS::everest)
        target_link_libraries(${PROJECT_NAME} PRIVATE MbedTLS::everest)
    endif ()
    if (PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2 AND LEVELUP_ENABLE_WEBRTC)
        target_link_libraries(${PROJECT_NAME} PRIVATE nx m)
    endif ()
else ()
    target_link_libraries(${PROJECT_NAME} PRIVATE
            OpenSSL::SSL
            OpenSSL::Crypto)
endif ()

if (USE_GL_RENDERER)
    if (PLATFORM_MACOS)
        set(SUPPORT_HDR ON)
    endif ()
    add_definitions(-DUSE_GL_RENDERER)
elseif (USE_D3D11_RENDERER)
    add_definitions(-DUSE_D3D11_RENDERER)
elseif (USE_METAL_RENDERER)
    set(SUPPORT_HDR ON)
    add_definitions(-DUSE_METAL_RENDERER)
elseif (USE_DEKO3D_RENDERER)
    add_definitions(-DUSE_DEKO3D_RENDERER)
endif ()

if (USE_D3D11_RENDERER)
    target_link_libraries(${PROJECT_NAME} PRIVATE d3dcompiler)
endif ()

if (SUPPORT_HDR)
    add_definitions(-DSUPPORT_HDR)
endif ()

if (SUPPORT_UPSCALING)
    add_definitions(-DSUPPORT_UPSCALING)
endif ()

if (PLATFORM_IOS OR PLATFORM_TVOS OR PLATFORM_VISIONOS)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        XCODE_EMBED_FRAMEWORKS "${IOS_FRAMEWORKS}")
endif()

if (APPLE)
    set(XCODE_ATTRIBUTE_CLANG_ENABLE_OBJC_ARC OFF)
    target_link_libraries(${PROJECT_NAME} PRIVATE "-framework CoreMedia" "-framework VideoToolbox" "-framework AVKit" "-framework MetalKit")
    if (PLATFORM_IOS OR PLATFORM_VISIONOS)
        target_link_libraries(${PROJECT_NAME} PRIVATE "-weak_framework AppIntents")
    endif ()
    if (SUPPORT_UPSCALING AND USE_METAL_RENDERER AND NOT PLATFORM_TVOS)
        target_link_libraries(${PROJECT_NAME} PRIVATE "-weak_framework MetalFX")
    endif ()
    if (MOONLIGHT_APPLE_MOBILE_USE_MULTI_SDK)
        target_link_libraries(${PROJECT_NAME} PRIVATE
            "-framework Security"
            "-framework CoreFoundation"
            "-framework CoreServices"
            m)
    endif ()
elseif (PLATFORM_PSV)
    target_link_libraries(${PROJECT_NAME} PRIVATE
        mp3lame
        libGLESv2_stub
        SceAudiodec_stub
        SceVideodec_stub
        SceCodecEngine_stub)
endif ()

if (PLATFORM_DESKTOP AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(TARGETS ${PROJECT_NAME}
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        COMPONENT Runtime)

    if (NOT USE_LIBROMFS)
        install(DIRECTORY "${PROJECT_RESOURCES}/"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/moonlight-switch/resources"
            COMPONENT Runtime)
    endif ()

    install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/linux/ru.xitrix.Moonlight.desktop"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/applications"
        COMPONENT Runtime)
    install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/img/levelup_96.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/96x96/apps"
        RENAME "ru.xitrix.Moonlight.png"
        COMPONENT Runtime)
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/ru.xitrix.Moonlight.metainfo.xml"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/metainfo"
        COMPONENT Runtime)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/moonlight-switch"
        COMPONENT Runtime)

    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/linux/ru.xitrix.Moonlight.metainfo.xml.in"
        "${CMAKE_CURRENT_BINARY_DIR}/ru.xitrix.Moonlight.metainfo.xml"
        @ONLY)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/app/platforms/linux/package-info.env.in"
        "${CMAKE_CURRENT_BINARY_DIR}/package-info.env"
        @ONLY)
endif ()

if (WIN32 AND PLATFORM_DESKTOP AND MOONLIGHT_DESKTOP_USE_SYSTEM_PACKAGES AND
    NOT MOONLIGHT_DESKTOP_SYSTEM_PREFIX STREQUAL "")
    set(_moonlight_runtime_dependency_dir "${MOONLIGHT_DESKTOP_SYSTEM_PREFIX}/bin")
    add_custom_target(${PROJECT_NAME}.runtime ALL
        COMMAND "${CMAKE_COMMAND}"
            -DMOONLIGHT_RUNTIME_EXECUTABLE=$<TARGET_FILE:${PROJECT_NAME}>
            -DMOONLIGHT_RUNTIME_SEARCH_DIR=${_moonlight_runtime_dependency_dir}
            -DMOONLIGHT_OBJDUMP_COMMAND=${CMAKE_OBJDUMP}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/extern/cmake/stage_runtime_deps.cmake"
        DEPENDS ${PROJECT_NAME}
        VERBATIM)
endif ()
