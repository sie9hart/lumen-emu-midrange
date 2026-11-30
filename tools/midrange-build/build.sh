#!/bin/bash
cd ~/lumen-build/android-arm64
cmake -DLUMEN_GEN4_BUILD_JOBS=6 -DANDROID_NDK=$HOME/ndk/29.0.14206865 . > /dev/null; rm -rf ~/lumen-build/android-arm64/gen4
cmake --build . --target lumen_android_gen4_build --parallel 6 > ~/lumen-build/build.log 2>&1
rc=$?
echo "rc=$rc"
grep -n -E "error:|FAILED" ~/lumen-build/build.log | head -40
tail -5 ~/lumen-build/build.log
