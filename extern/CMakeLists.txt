# NOTE (rumble fix, 2026-11-25): borealis 的 SwitchInputManager::clearVibration() 把
# 「频率」当成电机强度传给 sendRumbleInternal()，于是 amp 被写成 320（HidVibrationValue 的
# amp 合法区间是 0~1，1.0 即满幅）配上 ~0.78Hz 的次共振频率 —— 无线 Joy-Con 在这种驱动下
# 会「小幅持续震动」。它在控制器 style set 变化时被调用，正好命中「程序启动 + 手柄已取下」
# 的时机；按 HOME 出去再进来不发新指令就不震。子模块不直接提交改动，这里在配置期做一次
# 幂等替换（scripts/patch_borealis_rumble.py）；失败只告警，不阻断构建。
if (PLATFORM_SWITCH)
    set(_levelup_borealis_input
        "${CMAKE_CURRENT_SOURCE_DIR}/borealis/library/lib/platforms/switch/switch_input.cpp")
    if (EXISTS "${_levelup_borealis_input}")
        execute_process(
            COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/patch_borealis_rumble.py"
                    "${_levelup_borealis_input}"
            RESULT_VARIABLE _levelup_borealis_patch_rc
            OUTPUT_VARIABLE _levelup_borealis_patch_out
            ERROR_VARIABLE _levelup_borealis_patch_err)
        string(STRIP "${_levelup_borealis_patch_out}" _levelup_borealis_patch_out)
        message(STATUS "borealis clearVibration rumble fix: ${_levelup_borealis_patch_out}${_levelup_borealis_patch_err}")
    else ()
        message(WARNING "borealis clearVibration rumble fix skipped: switch_input.cpp not found")
    endif ()

    set(_levelup_borealis_audio
        "${CMAKE_CURRENT_SOURCE_DIR}/borealis/library/lib/platforms/switch/switch_audio.cpp")
    set(_levelup_borealis_app
        "${CMAKE_CURRENT_SOURCE_DIR}/borealis/library/lib/core/application.cpp")
    if (EXISTS "${_levelup_borealis_audio}" AND EXISTS "${_levelup_borealis_app}")
        execute_process(
            COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/patch_borealis_audio.py"
                    "${_levelup_borealis_audio}"
                    "${_levelup_borealis_app}"
            RESULT_VARIABLE _levelup_borealis_audio_rc
            OUTPUT_VARIABLE _levelup_borealis_audio_out
            ERROR_VARIABLE _levelup_borealis_audio_err)
        string(STRIP "${_levelup_borealis_audio_out}" _levelup_borealis_audio_out)
        message(STATUS "borealis audio hook & dpad fix: ${_levelup_borealis_audio_out}${_levelup_borealis_audio_err}")
    else ()
        message(WARNING "borealis audio hook & dpad fix skipped: target files not found")
    endif ()

    set(_levelup_borealis_video_hpp
        "${CMAKE_CURRENT_SOURCE_DIR}/borealis/library/include/borealis/platforms/switch/switch_video.hpp")
    set(_levelup_borealis_video_cpp
        "${CMAKE_CURRENT_SOURCE_DIR}/borealis/library/lib/platforms/switch/switch_video.cpp")
    if (EXISTS "${_levelup_borealis_input}" AND EXISTS "${_levelup_borealis_video_hpp}" AND EXISTS "${_levelup_borealis_video_cpp}")
        execute_process(
            COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/patch_borealis_power.py"
                    "${_levelup_borealis_input}"
                    "${_levelup_borealis_video_hpp}"
                    "${_levelup_borealis_video_cpp}"
            RESULT_VARIABLE _levelup_borealis_power_rc
            OUTPUT_VARIABLE _levelup_borealis_power_out
            ERROR_VARIABLE _levelup_borealis_power_err)
        string(STRIP "${_levelup_borealis_power_out}" _levelup_borealis_power_out)
        if (_levelup_borealis_power_rc EQUAL 0)
            message(STATUS "borealis power hooks: ${_levelup_borealis_power_out}${_levelup_borealis_power_err}")
        else ()
            message(WARNING "borealis power hooks failed (rc=${_levelup_borealis_power_rc}): ${_levelup_borealis_power_out}${_levelup_borealis_power_err}")
        endif ()
    else ()
        message(WARNING "borealis power hooks skipped: target files not found")
    endif ()

elseif (PLATFORM_DESKTOP OR PLATFORM_ANDROID)
    set(_levelup_borealis_audio_hpp
        "${CMAKE_CURRENT_SOURCE_DIR}/borealis/library/include/borealis/core/audio.hpp")
    if (EXISTS "${_levelup_borealis_audio_hpp}")
        find_package(Python3 COMPONENTS Interpreter QUIET)
        set(_levelup_py_exe "${Python3_EXECUTABLE}")
        if (NOT _levelup_py_exe)
            set(_levelup_py_exe "python3")
        endif ()
        execute_process(
            COMMAND "${_levelup_py_exe}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/patch_borealis_desktop_audio.py"
                    "${_levelup_borealis_audio_hpp}"
            RESULT_VARIABLE _levelup_desktop_audio_rc
            OUTPUT_VARIABLE _levelup_desktop_audio_out
            ERROR_VARIABLE _levelup_desktop_audio_err)
        string(STRIP "${_levelup_desktop_audio_out}" _levelup_desktop_audio_out)
        message(STATUS "borealis desktop audio hook: ${_levelup_desktop_audio_out}${_levelup_desktop_audio_err}")
    endif ()
endif ()

if (PLATFORM_DESKTOP)
    set(_levelup_resource_borealis "${CMAKE_CURRENT_SOURCE_DIR}/borealis")
    if (EXISTS "${_levelup_resource_borealis}/library/lib/core/application.cpp")
        find_package(Python3 COMPONENTS Interpreter QUIET)
        set(_levelup_py_exe "${Python3_EXECUTABLE}")
        if (NOT _levelup_py_exe)
            set(_levelup_py_exe "python3")
        endif ()
        execute_process(
            COMMAND "${_levelup_py_exe}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/patch_borealis_resource_path.py"
                    "${_levelup_resource_borealis}"
            RESULT_VARIABLE _levelup_resource_path_rc
            OUTPUT_VARIABLE _levelup_resource_path_out
            ERROR_VARIABLE _levelup_resource_path_err)
        string(STRIP "${_levelup_resource_path_out}" _levelup_resource_path_out)
        if (NOT _levelup_resource_path_rc EQUAL 0)
            message(WARNING "borealis resource path patch failed (rc=${_levelup_resource_path_rc}): ${_levelup_resource_path_err}")
        else ()
            message(STATUS "borealis resource path patch: ${_levelup_resource_path_out}")
        endif ()
        execute_process(
            COMMAND "${_levelup_py_exe}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/patch_borealis_r36s_gamepad.py"
                    "${_levelup_resource_borealis}"
            RESULT_VARIABLE _levelup_r36s_pad_rc
            OUTPUT_VARIABLE _levelup_r36s_pad_out
            ERROR_VARIABLE _levelup_r36s_pad_err)
        string(STRIP "${_levelup_r36s_pad_out}" _levelup_r36s_pad_out)
        if (NOT _levelup_r36s_pad_rc EQUAL 0)
            message(WARNING "borealis R36S gamepad patch failed (rc=${_levelup_r36s_pad_rc}): ${_levelup_r36s_pad_err}")
        else ()
            message(STATUS "borealis R36S gamepad patch: ${_levelup_r36s_pad_out}")
        endif ()
    endif ()
endif ()

if (PLATFORM_DESKTOP OR PLATFORM_ANDROID)
    set(_levelup_borealis_lib_dir "${CMAKE_CURRENT_SOURCE_DIR}/borealis/library")
    if (EXISTS "${_levelup_borealis_lib_dir}/lib/core/application.cpp")
        find_package(Python3 COMPONENTS Interpreter QUIET)
        set(_levelup_py_exe "${Python3_EXECUTABLE}")
        if (NOT _levelup_py_exe)
            set(_levelup_py_exe "python3")
        endif ()
        execute_process(
            COMMAND "${_levelup_py_exe}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/patch_borealis_display_and_font.py"
                    "${_levelup_borealis_lib_dir}"
            RESULT_VARIABLE _levelup_display_font_rc
            OUTPUT_VARIABLE _levelup_display_font_out
            ERROR_VARIABLE _levelup_display_font_err)
        string(STRIP "${_levelup_display_font_out}" _levelup_display_font_out)
        if (NOT _levelup_display_font_rc EQUAL 0)
            message(WARNING "borealis display/font patch failed (rc=${_levelup_display_font_rc}): ${_levelup_display_font_err}")
        else ()
            message(STATUS "borealis display/font patch: ${_levelup_display_font_out}")
        endif ()
    endif ()
endif ()

add_subdirectory(borealis/library)

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/")

set(BUILD_SHARED_LIBS OFF)

if (USE_MBEDTLS_CRYPTO)
    set(USE_MBEDTLS ON)
endif ()

if (NOT (LEVELUP_ENABLE_WEBRTC AND PLATFORM_SWITCH AND NOT PLATFORM_SWITCH2))
    add_subdirectory(moonlight-common-c)

    if (NOT MULTICAST_DISABLED)
        set(MDNS_BUILD_EXAMPLE OFF)
        add_subdirectory(mdns)
    endif ()
endif ()
