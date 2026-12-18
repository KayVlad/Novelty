#!/usr/bin/env bash
set -euo pipefail
novelty_project=$(cd -- "$(dirname -- "$0")/.." && pwd)
testing=ON
case "$#:${1:-}" in
  0:) ;;
  1:--launcher-only) testing=OFF ;;
  *) echo 'Usage: ./scripts/build.sh [--launcher-only]' >&2; exit 2 ;;
esac
cmake_bin=cmake
ctest_bin=ctest
configure=()
if ! command -v cmake >/dev/null || ! command -v c++ >/dev/null; then
  novelty_sdk=${NOVELTY_SDK:-$HOME/.local/share/flatpak/runtime/org.freedesktop.Sdk/x86_64/25.08/active/files}
  if [[ ! -x "$novelty_sdk/bin/g++" || ! -f "$novelty_project/.tools/qt-include/QtWidgets/qapplication.h" ]]; then
    echo 'Install CMake, a C++20 compiler and Qt6 Core/Widgets/Sql/Network/DBus development packages in your build environment.' >&2
    echo 'The local Deck fallback additionally needs scripts/bootstrap-qt-headers.py.' >&2
    exit 1
  fi
  mkdir -p "$novelty_project/.tools/sysroot" "$novelty_project/build"
  if [[ ! -e "$novelty_project/.tools/sysroot/usr" ]]; then ln -s "$novelty_sdk" "$novelty_project/.tools/sysroot/usr"; fi
  export NOVELTY_SDK_PATH="$novelty_sdk"
  export NOVELTY_PROJECT_PATH="$novelty_project"
  cmake_bin="$novelty_sdk/bin/cmake"
  ctest_bin="$novelty_sdk/bin/ctest"
  # System Qt loads the host OpenSSL. Keep libssl and libcrypto on the same ABI.
  configure=(-G Ninja -DNOVELTY_LOCAL_QT=ON
    -DOPENSSL_CRYPTO_LIBRARY=/usr/lib/libcrypto.so.3
    -DOPENSSL_SSL_LIBRARY=/usr/lib/libssl.so.3
    -DCMAKE_CXX_COMPILER="$novelty_project/scripts/sdk-cxx.sh"
    -DCMAKE_MAKE_PROGRAM="$novelty_sdk/bin/ninja")
fi
"$cmake_bin" -S "$novelty_project" -B "$novelty_project/build" \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING="$testing" "${configure[@]}"
if [[ "$testing" == OFF ]]; then
  "$cmake_bin" --build "$novelty_project/build" --parallel 2 --target novelty
else
  "$cmake_bin" --build "$novelty_project/build" --parallel 2
  "$ctest_bin" --test-dir "$novelty_project/build" --output-on-failure
fi
