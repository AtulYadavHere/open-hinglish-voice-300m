#!/usr/bin/env bash
set -euo pipefail

# Reproducible build guide/helper for Android arm64-v8a APK.
# Prerequisites:
#   - Android SDK + NDK r28+ (export ANDROID_SDK_ROOT and ANDROID_NDK_HOME)
#   - Java 17+, Rust >= 1.85 + cargo-ndk (for building libptts_ffi.so if using Phonon preview)

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
THIRD_PARTY="${ROOT_DIR}/third_party"
JNILIBS_DIR="${ROOT_DIR}/android/app/src/main/jniLibs/arm64-v8a"
mkdir -p "${THIRD_PARTY}" "${JNILIBS_DIR}"

if [[ ! -d "${THIRD_PARTY}/llama.cpp" ]]; then
  echo "[1/4] Cloning upstream llama.cpp..."
  git clone --depth 1 https://github.com/ggml-org/llama.cpp.git "${THIRD_PARTY}/llama.cpp"
fi

if [[ ! -f "${JNILIBS_DIR}/libonnxruntime.so" ]]; then
  echo "[2/4] Fetching official onnxruntime-android 1.24.0+ AAR..."
  ORT_TMP="$(mktemp -d)"
  curl -fL --retry 3 -o "${ORT_TMP}/ort.aar" \
    "https://repo1.maven.org/maven2/com/microsoft/onnxruntime/onnxruntime-android/1.20.0/onnxruntime-android-1.20.0.aar"
  unzip -q -j "${ORT_TMP}/ort.aar" "jni/arm64-v8a/libonnxruntime.so" -d "${JNILIBS_DIR}"
  rm -rf "${ORT_TMP}"
fi

echo "[3/4] Verify arm64-v8a libraries in ${JNILIBS_DIR}:"
echo "  Required: libcactus.so (from Cactus-Compute/cactus Android release), libonnxruntime.so, and libptts_ffi.so (from gradium-ai/xn-ptts via cargo-ndk)."
ls -lh "${JNILIBS_DIR}"

echo "[4/4] Building debug APK..."
cd "${ROOT_DIR}/android"
./gradlew :app:assembleDebug --no-daemon --console=plain
echo "APK ready at ${ROOT_DIR}/android/app/build/outputs/apk/debug/app-debug.apk"
