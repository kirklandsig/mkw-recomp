# Sourced by the scripts of this folder: where the port is built, and with what.
#   MKW_WORK          everything that is made (default: build/android of the repository; never versioned)
#   ANDROID_NDK       r28c, tried with no other
#   ANDROID_SDK_ROOT  with platforms/android-35 and build-tools/35.0.0
set -euo pipefail
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
W=${MKW_WORK:-$ROOT/build/android}
NDK=${ANDROID_NDK:-$W/dl/android-ndk-r28c}
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
P=$W/prefix
PY=$W/venv/bin/python
KIT=$W/dl/glslc-kit
export MKW_ANDROID=$NDK,$P MKW_CCACHE=${MKW_CCACHE:-0}
mkdir -p "$W/dl"
say() { printf '\n== %s\n' "$*"; }
need() { command -v "$1" >/dev/null || { echo "missing: $1${2:+ ($2)}" >&2; exit 1; }; }
