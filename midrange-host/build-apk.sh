#!/usr/bin/env bash
# Build the host APK inside WSL.
#   ./build-apk.sh                          -> :app:assembleDebug
#   ./build-apk.sh compileDebugJavaWithJavac -> Java/manifest only, no native libraries needed
#   ./build-apk.sh assembleDebug -Plumen.nativeLibDir=/path/with/the/.so/files
# Set HOST_GRADLE_ONLINE=1 to let Gradle download what is not cached yet.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
export JAVA_HOME="${JAVA_HOME:-$HOME/opt/jdk-25}"
export ANDROID_HOME="${ANDROID_HOME:-$HOME/android-sdk}"
export ANDROID_SDK_ROOT="$ANDROID_HOME"
[ -f "$here/local.properties" ] || echo "sdk.dir=$ANDROID_HOME" > "$here/local.properties"
task="${1:-assembleDebug}"
shift || true
offline=(--offline)
[ "${HOST_GRADLE_ONLINE:-0}" = "1" ] && offline=()
exec bash "$here/gradlew" -p "$here" ":app:$task" "${offline[@]}" --max-workers=2 \
    -Dorg.gradle.java.installations.paths="$JAVA_HOME" \
    -Dorg.gradle.java.installations.auto-download=false "$@"
