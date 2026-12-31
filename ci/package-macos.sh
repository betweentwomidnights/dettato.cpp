#!/usr/bin/env bash
# Builds the macOS package: a universal libdettato.dylib (Metal on Apple Silicon, CPU on Intel) and dettato_cli, signed
# and notarized when credentials are given. Adapted from stems.cpp's ci/package-macos.sh.
#
# One archive, not core plus backends: ggml is linked statically, with the Metal shaders embedded, and libdettato.dylib
# exports only dettato_get_api. The x86_64 slice is CPU only and needs AVX2, which every Intel Mac that runs macOS 13.3
# has. The slices are built in separate trees and joined with lipo, since ggml picks its CPU flags per target.
#
# It signs (Developer ID, hardened runtime) and notarizes when the environment provides:
#
#   DETTATO_SIGN_IDENTITY   codesign identity (name or SHA-1) in an unlocked keychain
#   DETTATO_NOTARY_KEY      path to an App Store Connect API key (.p8)
#   DETTATO_NOTARY_KEY_ID   its key ID
#   DETTATO_NOTARY_ISSUER   its issuer ID
#
# Without them the binaries keep the linker's ad-hoc signature: fine for a local check, not for publishing.
# --require-signing makes their absence an error.
#
# Usage:
#   ci/package-macos.sh --version v0.1.0 [--build-dir build-dist-macos] [--out-dir dist]
#                       [--check-model dettato-f16.gguf] [--skip-tests] [--require-signing] [--jobs N]
#
# --check-model also runs the model tests, and transcribes through the staged dylib once per slice. The arm64 run uses
# Metal, except on GitHub's paravirtualized GPU, which ggml's Metal backend cannot use. The x86_64 one needs Rosetta.
set -euo pipefail

VERSION="" BUILD_DIR="build-dist-macos" OUT_DIR="dist" CHECK_MODEL="" SKIP_TESTS=0 REQUIRE_SIGNING=0 JOBS=4
DEPLOYMENT_TARGET="13.3"

fail() { echo "package-macos: $*" >&2; exit 1; }

while [ $# -gt 0 ]; do
  case "$1" in
    --version) VERSION="$2"; shift ;;
    --build-dir) BUILD_DIR="$2"; shift ;;
    --out-dir) OUT_DIR="$2"; shift ;;
    --check-model) CHECK_MODEL="$2"; shift ;;
    --skip-tests) SKIP_TESTS=1 ;;
    --require-signing) REQUIRE_SIGNING=1 ;;
    --jobs) JOBS="$2"; shift ;;
    -h|--help) sed -n '2,24p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) fail "unknown option: $1" ;;
  esac
  shift
done

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
[[ "$VERSION" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || fail "--version must look like v0.1.0"
[ "$(uname -s)-$(uname -m)" = Darwin-arm64 ] || fail "build on an Apple Silicon Mac: only there can the Metal slice be checked"
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || fail "--jobs must be positive"

# The script clears its staging folder, so keep both inside this checkout.
abspath() { case "$1" in /*) echo "$1" ;; *) echo "$ROOT/$1" ;; esac; }
BUILD_PATH="$(abspath "$BUILD_DIR")"
OUT_PATH="$(abspath "$OUT_DIR")"
for p in "$BUILD_PATH" "$OUT_PATH"; do
  case "$p/" in *..*) fail "$p must not contain .." ;; "$ROOT"/?*) ;; *) fail "$p must be inside $ROOT" ;; esac
done
if [ -n "$CHECK_MODEL" ]; then
  [ -f "$CHECK_MODEL" ] || fail "--check-model $CHECK_MODEL does not exist"
  CHECK_MODEL="$(cd "$(dirname "$CHECK_MODEL")" && pwd)/$(basename "$CHECK_MODEL")"
fi

SIGN=0 NOTARIZE=0
if [ -n "${DETTATO_SIGN_IDENTITY:-}" ]; then SIGN=1; fi
if [ -n "${DETTATO_NOTARY_KEY:-}" ] && [ -n "${DETTATO_NOTARY_KEY_ID:-}" ] && [ -n "${DETTATO_NOTARY_ISSUER:-}" ]; then
  NOTARIZE=1
  [ -f "$DETTATO_NOTARY_KEY" ] || fail "DETTATO_NOTARY_KEY $DETTATO_NOTARY_KEY does not exist"
fi
if [ "$REQUIRE_SIGNING" = 1 ] && [ "$SIGN$NOTARIZE" != 11 ]; then
  fail "--require-signing: DETTATO_SIGN_IDENTITY and the DETTATO_NOTARY_* variables must all be set"
fi
if [ "$NOTARIZE" = 1 ] && [ "$SIGN" = 0 ]; then fail "notarizing needs DETTATO_SIGN_IDENTITY too"; fi

GGML="$(git -C ggml rev-parse HEAD)"
[ "$GGML" = "$(git rev-parse HEAD:ggml)" ] || fail "ggml is not at the commit this checkout pins; run git submodule update"
[ -z "$(git -C ggml status --porcelain --untracked-files=no)" ] || fail "ggml has local changes"
ROSETTA=0
if arch -x86_64 /usr/bin/true 2>/dev/null; then ROSETTA=1; else echo "no Rosetta: the x86_64 slice is built but not run"; fi

# --- build ------------------------------------------------------------------

build_slice() {   # arch, metal ON|OFF
  cmake -S cpp -B "$BUILD_PATH/$1" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_ARCHITECTURES="$1" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$DEPLOYMENT_TARGET" \
    -DGGML_METAL_MACOSX_VERSION_MIN="$DEPLOYMENT_TARGET" \
    -DDETTATO_NATIVE=OFF \
    -DDETTATO_METAL="$2" \
    -DDETTATO_VULKAN=OFF
  cmake --build "$BUILD_PATH/$1" --parallel "$JOBS"
}
build_slice arm64 ON
build_slice x86_64 OFF
ARM="$BUILD_PATH/arm64" X86="$BUILD_PATH/x86_64"

if [ "$SKIP_TESTS" = 0 ]; then
  DETTATO_TEST_MODEL="$CHECK_MODEL" ctest --test-dir "$ARM" --output-on-failure
  if [ "$ROSETTA" = 1 ]; then ctest --test-dir "$X86" --output-on-failure; fi
fi

# --- stage ------------------------------------------------------------------

STAGE="$BUILD_PATH/package/macos"
rm -rf "$BUILD_PATH/package"
mkdir -p "$STAGE"
lipo -create "$ARM/libdettato.dylib" "$X86/libdettato.dylib" -output "$STAGE/libdettato.dylib"
lipo -create "$ARM/tools/dettato_cli" "$X86/tools/dettato_cli" -output "$STAGE/dettato_cli"
chmod 755 "$STAGE/dettato_cli"
cp LICENSE NOTICE cpp/include/dettato/libdettato_v1.h "$STAGE/"
cp docs/RUNTIME_RELEASE.md "$STAGE/RUNTIME_README.md"
cp ggml/LICENSE "$STAGE/LICENSE-ggml.txt"
cp cpp/third_party/pocketfft/LICENSE.md "$STAGE/LICENSE-pocketfft.md"
cp licenses/SciPy.txt "$STAGE/LICENSE-SciPy.txt"
cp licenses/stems.cpp.txt "$STAGE/LICENSE-stems.cpp.txt"

DIRTY=false
if [ -n "$(git status --porcelain --untracked-files=no)" ]; then DIRTY=true; fi
cat > "$STAGE/BUILD-INFO.json" <<EOF
{
  "service": "dettato",
  "version": "$VERSION",
  "commit": "$(git rev-parse HEAD)",
  "dirty": $DIRTY,
  "ggml_commit": "$GGML",
  "platform": "macos-universal",
  "architectures": {"arm64": ["metal", "cpu"], "x86_64": ["cpu"]},
  "macos_deployment_target": "$DEPLOYMENT_TARGET",
  "xcode": "$(xcodebuild -version 2>/dev/null | sed -n 1p)",
  "signed": $([ "$SIGN" = 1 ] && echo true || echo false),
  "built_utc": "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
}
EOF

# Each slice must be self-contained: one exported symbol, and nothing linked but the system.
for a in arm64 x86_64; do
  exports="$(nm -gU -arch "$a" "$STAGE/libdettato.dylib" | awk '{print $NF}')"
  [ "$exports" = "_dettato_get_api" ] || fail "libdettato.dylib ($a) exports more than _dettato_get_api: $exports"
  for f in libdettato.dylib dettato_cli; do
    deps="$(otool -arch "$a" -L "$STAGE/$f" | tail -n +2 | awk '{print $1}' | grep -v -e '^/usr/lib/' -e '^/System/Library/' -e '^@rpath/libdettato.dylib$' || true)"
    [ -z "$deps" ] || fail "$f ($a) links outside the system: $deps"
  done
done

# No folder of the build machine: on a maintainer's Mac it names the account.
paths="$(grep -rlaF -e "$ROOT/" -e "$HOME/" "$STAGE" || true)"
[ -z "$paths" ] || fail "the package contains this machine's folder paths: $paths"

if [ "$SIGN" = 1 ]; then
  for f in libdettato.dylib dettato_cli; do
    codesign --force --options runtime --timestamp --sign "$DETTATO_SIGN_IDENTITY" "$STAGE/$f"
    codesign --verify --strict --verbose=2 "$STAGE/$f"
  done
fi

# --- check the staged package from outside it --------------------------------
#
# From a scratch folder that holds nothing of the package, the way a DAW runs, and after signing.

SCRATCH="$(mktemp -d "${TMPDIR:-/tmp}/dettato-package-check.XXXXXX")"
trap 'rm -rf "$SCRATCH"' EXIT
cp "$ARM/tests/dettato_abi_test" "$SCRATCH/abi-arm64"
cp "$X86/tests/dettato_abi_test" "$SCRATCH/abi-x86_64"
(
  cd "$SCRATCH"
  [ "v$("$STAGE/dettato_cli" --version)" = "$VERSION" ] || fail "dettato_cli reports another version than $VERSION; update project(VERSION) in cpp/CMakeLists.txt"
  "$STAGE/dettato_cli" --list-devices | tee devices
  grep -q Metal devices || fail "the staged dettato_cli lists no Metal device"
  device=""
  if grep -q Paravirtual devices; then device=cpu; fi
  ./abi-arm64 "$STAGE/libdettato.dylib" "${VERSION#v}" ${CHECK_MODEL:+"$CHECK_MODEL" "$device"}
  if [ "$ROSETTA" = 1 ]; then
    ./abi-x86_64 "$STAGE/libdettato.dylib" "${VERSION#v}" ${CHECK_MODEL:+"$CHECK_MODEL"}
  fi
)

# --- zip, notarize, checksum --------------------------------------------------

mkdir -p "$OUT_PATH"
ZIP_NAME="dettato-$VERSION-macos-universal.zip"
ZIP="$OUT_PATH/$ZIP_NAME"
rm -f "$ZIP" "$OUT_PATH/SHA256SUMS-macos"
ditto -c -k --norsrc "$STAGE" "$ZIP"   # flat at the root; ditto keeps the signatures and modes

if [ "$NOTARIZE" = 1 ]; then
  result="$(xcrun notarytool submit "$ZIP" --key "$DETTATO_NOTARY_KEY" --key-id "$DETTATO_NOTARY_KEY_ID" \
            --issuer "$DETTATO_NOTARY_ISSUER" --wait --timeout 30m --output-format json)" || true
  status="$(printf '%s' "$result" | /usr/bin/python3 -c 'import json,sys; print(json.load(sys.stdin).get("status",""))' 2>/dev/null || true)"
  [ "$status" = Accepted ] || { echo "$result" >&2; fail "notarization was not accepted"; }
fi

( cd "$OUT_PATH" && shasum -a 256 "$ZIP_NAME" > SHA256SUMS-macos && cat SHA256SUMS-macos )
echo "package -> $OUT_PATH"
