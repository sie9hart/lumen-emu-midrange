#!/bin/bash
cd ~/lumen-mr
cmake -S android/app/src/main/cpp -B ~/lumen-build/android-arm64 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$HOME/ndk/29.0.14206865/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-33 -DANDROID_STL=c++_shared \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DLUMEN_ANDROID_FULL_RUNTIME=ON -DLUMEN_ANDROID_FEXCORE_LAB=ON \
  -DLUMEN_GEN4_BUILD_JOBS=10 -DKYTY_GLSLANG_VALIDATOR=${GLSLANG_VALIDATOR:-$(command -v glslangValidator)} \
  -DFFMPEG_PREBUILT_DIR=$HOME/lumen-ffmpeg-work/install 2>&1 | tail -40
