#!/bin/bash
set -o pipefail
mkdir -p ~/lumen-build/host-tools
test -x ~/lumen-build/host-tools/binary_to_compressed_c || g++ -O2 -o ~/lumen-build/host-tools/binary_to_compressed_c ~/lumen-deps/gen4/sources/dear_imgui/misc/fonts/binary_to_compressed_c.cpp || exit 1
B=~/lumen-build/android-arm64/gen4
cmake -S ~/lumen-mr/source/gen4 -B $B -DIMGUI_FONT_EMBED_EXECUTABLE=$HOME/lumen-build/host-tools/binary_to_compressed_c > ~/lumen-build/gen4-config.log 2>&1 || { tail -30 ~/lumen-build/gen4-config.log; exit 1; }
cmake --build $B --target lumen_gen4_runtime --parallel ${JOBS:-2} -- -k 0 > ~/lumen-build/gen4.log 2>&1
echo "rc=$?"
grep -n -E "error:|FAILED:" ~/lumen-build/gen4.log | head -60
tail -3 ~/lumen-build/gen4.log
SO=~/lumen-build/android-arm64/gen4/liblumen_android_gen4.so
if [ -f $SO ]; then mkdir -p ~/lumen-build/android-arm64/gen4-stage/arm64-v8a && cp $SO ~/lumen-build/android-arm64/gen4-stage/arm64-v8a/ && ls -la ~/lumen-build/android-arm64/gen4-stage/arm64-v8a/; fi
