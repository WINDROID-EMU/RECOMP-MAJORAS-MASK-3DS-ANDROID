#!/usr/bin/env bash
set -euo pipefail

ANDROID_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${ANDROID_DIR}/.." && pwd)"
GAMECODE_LIB="${ROOT_DIR}/build-android-arm64/libmm3d_gamecode_arm64.a"
APK_PATH="${ANDROID_DIR}/app/build/outputs/apk/debug/app-debug.apk"

# OBRIGATÓRIO: Vulkan (RECOMP_VULKAN=ON) ativo por padrão para suportar Turnip/libadrenotools.
ENABLE_VULKAN=1
for arg in "$@"; do
    case "${arg}" in
        --vulkan)
            ENABLE_VULKAN=1
            ;;
        -h|--help)
            cat <<'EOF'
Usage: ./android/build_apk.sh [--vulkan]

Options:
  --vulkan   Pass -PRECOMP_VULKAN=ON to Gradle (for Turnip/libadrenotools builds).
EOF
            exit 0
            ;;
        *)
            echo "[error] Unknown argument: ${arg}" >&2
            exit 1
            ;;
    esac
done

echo "=== Checking Android build environment ==="
MISSING=0

if [[ -n "${JAVA_HOME:-}" && -x "${JAVA_HOME}/bin/java" ]]; then
    echo "[ok] JAVA_HOME: ${JAVA_HOME}"
elif command -v java >/dev/null 2>&1; then
    echo "[ok] java: $(java -version 2>&1 | head -n 1)"
else
    echo "[missing] JAVA_HOME/java not found (install JDK 17)" >&2
    MISSING=1
fi

if [[ -z "${ANDROID_HOME:-}" && -d "${HOME}/Android/Sdk" ]]; then
    export ANDROID_HOME="${HOME}/Android/Sdk"
fi
if [[ -n "${ANDROID_HOME:-}" && -d "${ANDROID_HOME}" ]]; then
    echo "[ok] ANDROID_HOME: ${ANDROID_HOME}"
else
    echo "[missing] ANDROID_HOME is not set and ~/Android/Sdk does not exist" >&2
    MISSING=1
fi

if [[ -z "${ANDROID_NDK_HOME:-}" && -n "${ANDROID_HOME:-}" && -d "${ANDROID_HOME}/ndk/27.2.12479018" ]]; then
    export ANDROID_NDK_HOME="${ANDROID_HOME}/ndk/27.2.12479018"
fi
if [[ -n "${ANDROID_NDK_HOME:-}" && -d "${ANDROID_NDK_HOME}" ]]; then
    echo "[ok] ANDROID_NDK_HOME: ${ANDROID_NDK_HOME}"
else
    echo "[missing] ANDROID_NDK_HOME is not set and \$ANDROID_HOME/ndk/27.2.12479018 does not exist" >&2
    MISSING=1
fi

GRADLE_BIN=""
if [[ -x "${ANDROID_DIR}/gradlew" ]]; then
    GRADLE_BIN="${ANDROID_DIR}/gradlew"
elif [[ -x "${ANDROID_DIR}/.gradle-bin/gradle-8.9/bin/gradle" ]]; then
    GRADLE_BIN="${ANDROID_DIR}/.gradle-bin/gradle-8.9/bin/gradle"
elif command -v gradle >/dev/null 2>&1; then
    GRADLE_BIN="$(command -v gradle)"
fi
if [[ -n "${GRADLE_BIN}" ]]; then
    echo "[ok] gradle: ${GRADLE_BIN}"
else
    echo "[missing] gradle not found in PATH" >&2
    MISSING=1
fi

if [[ "${MISSING}" -ne 0 ]]; then
    echo "[error] Missing required build tools. Run ./android/setup_deps.sh for setup hints." >&2
    exit 1
fi

if [[ ! -f "${GAMECODE_LIB}" ]]; then
    echo "[error] Prebuilt gamecode archive not found: ${GAMECODE_LIB}" >&2
    exit 1
fi
echo "[ok] gamecode archive: ${GAMECODE_LIB}"

if [[ ! -d "${ROOT_DIR}/external/SDL" ]]; then
    echo "[info] external/SDL missing; running ./android/setup_deps.sh"
    "${ANDROID_DIR}/setup_deps.sh"
fi

GRADLE_ARGS=(:app:assembleDebug)
if [[ "${ENABLE_VULKAN}" -eq 1 ]]; then
    GRADLE_ARGS+=("-PRECOMP_VULKAN=ON")
    echo "[info] Building with Vulkan enabled (-PRECOMP_VULKAN=ON)"
fi

echo "=== Building debug APK ==="
(
    cd "${ANDROID_DIR}"
    "${GRADLE_BIN}" "${GRADLE_ARGS[@]}"
)

echo ""
echo "APK built successfully:"
echo "  ${APK_PATH}"
echo ""
echo "Install on device with:"
echo "  adb install -r \"${APK_PATH}\""
