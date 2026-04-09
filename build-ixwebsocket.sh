#!/usr/bin/env bash
# Build IXWebSocket static library for purr project
# Usage: ./build-ixwebsocket.sh
#
# This script clones IXWebSocket, builds it as a static library,
# and installs headers + lib into third_party/ixwebsocket-lib/

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC_DIR="${SCRIPT_DIR}/third_party/IXWebSocket"
BUILD_DIR="${SRC_DIR}/build"
INSTALL_DIR="${SCRIPT_DIR}/third_party/ixwebsocket-lib"
IXWS_VERSION="v11.4.5"  # Pin to a stable release

echo "=== Building IXWebSocket ${IXWS_VERSION} ==="

# Step 1: Clone if not present
if [ ! -d "${SRC_DIR}" ]; then
    echo "[1/4] Cloning IXWebSocket..."
    git clone --depth 1 --branch "${IXWS_VERSION}" \
        https://github.com/machinezone/IXWebSocket.git "${SRC_DIR}"
else
    echo "[1/4] IXWebSocket source already exists, skipping clone"
fi

# Step 2: Build with cmake
echo "[2/4] Configuring cmake..."
mkdir -p "${BUILD_DIR}"
cmake -S "${SRC_DIR}" -B "${BUILD_DIR}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DUSE_TLS=OFF \
    -DUSE_ZLIB=ON \
    -DBUILD_SHARED_LIBS=OFF \
    -DIXWEBSOCKET_INSTALL=ON \
    -DCMAKE_INSTALL_PREFIX="${INSTALL_DIR}"

echo "[3/4] Building..."
cmake --build "${BUILD_DIR}" -j"$(nproc)"

# Step 3: Install headers and lib
echo "[4/4] Installing to ${INSTALL_DIR}..."
cmake --install "${BUILD_DIR}"

echo ""
echo "=== Build complete ==="
echo "Headers: ${INSTALL_DIR}/include/ixwebsocket/"
echo "Library: ${INSTALL_DIR}/lib/libixwebsocket.a"
echo ""
echo "You can now build purr with: make APP_AUDIO=1 -j4"
