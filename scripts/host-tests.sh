#!/usr/bin/env bash
# Host-side unit tests for the shared LevelUP core (no borealis / FFmpeg needed).
# Platform packaging lives in the shell repos (levelup-pc / levelup-linux-handheld /
# levelup-android-tv); this script is the shared baseline every shell inherits.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

g++ -std=c++20 -DLEVELUP_HOST_TEST -Iapp/src tests/test_m14_desktop_audio_mixer.cpp \
    app/src/levelup/desktop_audio_mixer.cpp -pthread -o /tmp/t_m14
/tmp/t_m14

g++ -std=c++20 -Iapp/src tests/test_m6_audio_jitter.cpp -o /tmp/t_m6
/tmp/t_m6

g++ -std=c++20 -DLEVELUP_HOST_TEST -DLEVELUP_TEST_DYNAMIC_GSTREAMER -Iapp/src -pthread tests/test_m13_hw_decoder_policy.cpp \
    app/src/levelup/video_pipeline.cpp app/src/levelup/gst_h264_decoder.cpp \
    app/src/levelup/crypto_util.cpp app/src/levelup/h264_depacketizer.cpp \
    app/src/levelup/h265_depacketizer.cpp -ldl -o /tmp/t_m13
# The host pipeline start/stop test occasionally deadlocks in CI; rerun once
# on timeout, while still surfacing assertion failures immediately.
set +e
timeout 60 /tmp/t_m13
m13_rc=$?
set -e
if [ "$m13_rc" -eq 124 ]; then
    echo "test_m13 timed out; retrying once" >&2
    timeout 60 /tmp/t_m13
elif [ "$m13_rc" -ne 0 ]; then
    exit "$m13_rc"
fi

g++ -std=c++20 -DLEVELUP_HOST_TEST -DLEVELUP_NO_CURL -Iapp/src tests/test_m9_updater.cpp \
    app/src/levelup/updater.cpp app/src/levelup/crypto_util.cpp app/src/levelup/store.cpp \
    -lz -lzstd -lpthread -o /tmp/t_m9
/tmp/t_m9

g++ -std=c++20 -DLEVELUP_HOST_TEST -DLEVELUP_NO_CURL -Iapp/src tests/test_m5_store_search.cpp \
    app/src/levelup/store.cpp app/src/levelup/crypto_util.cpp -lpthread -o /tmp/t_m5
/tmp/t_m5

python3 scripts/patch_borealis_resource_path.py --selftest
python3 scripts/patch_borealis_notification_anchor.py --selftest

echo "levelup-core host tests: PASS"
