#!/bin/bash
set -e
mkdir -p ~/lumen-ffmpeg-dl && cd ~/lumen-ffmpeg-dl
test -f ffmpeg-src.tar.gz || curl -sSL -o ffmpeg-src.tar.gz https://github.com/KytyPS5/ext-ffmpeg-core/releases/download/9ac4cfd195f1/ffmpeg-source-macos-arm64.tar.gz
sha256sum ffmpeg-src.tar.gz
rm -rf ~/lumen-ffmpeg-work
python3 ~/lumen-mr/source/gen4/gen5/tools/BuildAndroidFfmpeg.py --source-archive ~/lumen-ffmpeg-dl/ffmpeg-src.tar.gz --ndk ~/ndk/29.0.14206865 --work-dir ~/lumen-ffmpeg-work --jobs 10
ls ~/lumen-ffmpeg-work/install/lib
