#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
EXT_DIR="${ROOT_DIR}/external"
mkdir -p "${EXT_DIR}"

clone_if_missing() {
    local name="$1"
    local url="$2"
    local ref="$3"
    local dest="${EXT_DIR}/${name}"

    if [[ -d "${dest}" ]]; then
        echo "[skip] ${name} already exists at ${dest}"
        return 0
    fi

    echo "[clone] ${name} (${ref}) -> ${dest}"
    git clone --depth 1 --branch "${ref}" "${url}" "${dest}"
}

clone_if_missing "SDL"            "https://github.com/libsdl-org/SDL.git"          "release-3.2.8"
clone_if_missing "freetype"       "https://github.com/freetype/freetype.git"       "VER-2-13-3"
clone_if_missing "harfbuzz"       "https://github.com/harfbuzz/harfbuzz.git"       "10.1.0"
clone_if_missing "volk"           "https://github.com/zeux/volk.git"               "master"
clone_if_missing "libadrenotools" "https://github.com/bylaws/libadrenotools.git"   "master"

echo ""
echo "=== Toolchain checks ==="
MISSING_TOOLCHAIN=0

if command -v java >/dev/null 2>&1; then
    echo "[ok] java: $(java -version 2>&1 | head -n 1)"
else
    echo "[missing] java (JDK 17 required)"
    MISSING_TOOLCHAIN=1
fi

if command -v sdkmanager >/dev/null 2>&1; then
    echo "[ok] sdkmanager: $(command -v sdkmanager)"
else
    echo "[missing] sdkmanager (Android SDK command-line tools)"
    MISSING_TOOLCHAIN=1
fi

if [[ -n "${ANDROID_NDK_HOME:-}" && -d "${ANDROID_NDK_HOME}" ]]; then
    echo "[ok] ANDROID_NDK_HOME: ${ANDROID_NDK_HOME}"
else
    echo "[missing] ANDROID_NDK_HOME is not set or does not exist"
    MISSING_TOOLCHAIN=1
fi

if [[ "${MISSING_TOOLCHAIN}" -ne 0 ]]; then
    cat <<'EOF'

To install the missing Android toolchain on Ubuntu 24.04:

  # 1. Install JDK 17 and basic utilities
  sudo apt-get update
  sudo apt-get install -y openjdk-17-jdk unzip curl

  # 2. Download and install Android SDK command-line tools
  export ANDROID_HOME="${HOME}/Android/Sdk"
  mkdir -p "${ANDROID_HOME}/cmdline-tools"
  curl -fsSL "https://dl.google.com/android/repository/commandlinetools-linux-11076708_latest.zip" -o /tmp/cmdline-tools.zip
  unzip -q /tmp/cmdline-tools.zip -d "${ANDROID_HOME}/cmdline-tools"
  mv "${ANDROID_HOME}/cmdline-tools/cmdline-tools" "${ANDROID_HOME}/cmdline-tools/latest"
  rm /tmp/cmdline-tools.zip

  # 3. Export environment variables (add these to ~/.bashrc)
  export PATH="${ANDROID_HOME}/cmdline-tools/latest/bin:${ANDROID_HOME}/platform-tools:${PATH}"
  export ANDROID_NDK_HOME="${ANDROID_HOME}/ndk/27.2.12479018"

  # 4. Install SDK platform, build-tools, and NDK 27.2.12479018
  yes | sdkmanager --licenses
  sdkmanager "platforms;android-35" "build-tools;35.0.0" "ndk;27.2.12479018"
EOF
fi
