#!/usr/bin/env bash
set -euo pipefail

# LiliumFS Linux portable build script
# Produces:
#   <OUT_DIR>/
#     ├── LiliumFS
#     ├── lib/
#     ├── plugins/   (if present, with qt.conf)
#     └── client/

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${ROOT_DIR}/build/linux-release"
STAGE_DIR="${ROOT_DIR}/build/linux-appdir"
TOOLS_DIR="${ROOT_DIR}/.tools"
OUT_DIR="${ROOT_DIR}/dist/LiliumFS-linux"
JOBS="$(nproc 2>/dev/null || echo 4)"
SKIP_FRONTEND=0
QMAKE_BIN=""

LINUXDEPLOY_URL="https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage"
LINUXDEPLOY_QT_URL="https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage"

usage() {
    cat <<EOF
Usage: $(basename "$0") [options]

Options:
  -o, --output <dir>     Output directory (default: ./dist/LiliumFS-linux)
  -q, --qmake <path>     Path to qmake6/qmake binary (default: auto-detect)
  -j, --jobs <N>         Parallel build jobs (default: nproc)
  --skip-frontend        Skip building the SvelteKit frontend
  -h, --help             Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        -o|--output) OUT_DIR="$2"; shift 2 ;;
        -q|--qmake) QMAKE_BIN="$2"; shift 2 ;;
        -j|--jobs) JOBS="$2"; shift 2 ;;
        --skip-frontend) SKIP_FRONTEND=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage; exit 1 ;;
    esac
done

log() { printf '\n\033[1;36m==> %s\033[0m\n' "$*"; }
err() { printf '\033[1;31mERROR: %s\033[0m\n' "$*" >&2; exit 1; }

require_cmd() {
    command -v "$1" >/dev/null 2>&1 || err "Missing required tool: $1"
}

# 1. Check toolchain
if [[ -z "$QMAKE_BIN" ]]; then
    if command -v qmake6 >/dev/null 2>&1; then
        QMAKE_BIN="$(command -v qmake6)"
    elif command -v qmake >/dev/null 2>&1; then
        QMAKE_BIN="$(command -v qmake)"
    else
        err "Neither qmake6 nor qmake found in PATH. Install Qt6 dev packages or pass --qmake."
    fi
fi

require_cmd make
require_cmd patchelf
if [[ "$SKIP_FRONTEND" -eq 0 ]]; then
    require_cmd npm
fi

# 2. Ensure linuxdeploy + linuxdeploy-plugin-qt are available
ensure_appimage() {
    local name="$1"
    local url="$2"
    local local_path="${TOOLS_DIR}/${name}"

    if command -v "$name" >/dev/null 2>&1; then
        command -v "$name"
        return 0
    fi
    if [[ -x "${ROOT_DIR}/${name}" ]]; then
        echo "${ROOT_DIR}/${name}"
        return 0
    fi
    if [[ ! -x "$local_path" ]]; then
        mkdir -p "$TOOLS_DIR"
        log "Downloading ${name}..." >&2
        if command -v curl >/dev/null 2>&1; then
            curl -fL "$url" -o "$local_path"
        elif command -v wget >/dev/null 2>&1; then
            wget -O "$local_path" "$url"
        else
            err "Need curl or wget to download ${name}"
        fi
        chmod +x "$local_path"
    fi
    echo "$local_path"
}

LINUXDEPLOY_BIN="$(ensure_appimage "linuxdeploy-x86_64.AppImage" "$LINUXDEPLOY_URL")"
LINUXDEPLOY_QT_BIN="$(ensure_appimage "linuxdeploy-plugin-qt-x86_64.AppImage" "$LINUXDEPLOY_QT_URL")"
export PATH="$(dirname "$LINUXDEPLOY_QT_BIN"):$(dirname "$LINUXDEPLOY_BIN"):$PATH"

# 3. Build C++ backend
log "Building LiliumFS backend (Release) with ${QMAKE_BIN}..."
rm -rf "$BUILD_DIR"
mkdir -p "$BUILD_DIR"
pushd "$BUILD_DIR" >/dev/null
"$QMAKE_BIN" "${ROOT_DIR}/LiliumFS.pro" CONFIG+=release
make -j"$JOBS"
popd >/dev/null

BINARY_PATH="${BUILD_DIR}/LiliumFS"
[[ -f "$BINARY_PATH" ]] || err "Compiled binary not found at ${BINARY_PATH}"

# 4. Bundle shared libraries with linuxdeploy + Qt plugin
log "Collecting shared libraries via linuxdeploy..."
rm -rf "$STAGE_DIR"
mkdir -p "${STAGE_DIR}/usr/bin"
cp "$BINARY_PATH" "${STAGE_DIR}/usr/bin/LiliumFS"

# Works both with and without FUSE (Docker / WSL / headless)
export APPIMAGE_EXTRACT_AND_RUN=1
export NO_STRIP=1
export QMAKE="$QMAKE_BIN"

"$LINUXDEPLOY_BIN" \
    --appdir "$STAGE_DIR" \
    --executable "${STAGE_DIR}/usr/bin/LiliumFS" \
    --plugin qt

# 5. Assemble final output directory
log "Assembling portable bundle in ${OUT_DIR}..."
rm -rf "$OUT_DIR"
mkdir -p "${OUT_DIR}/lib"

cp "${STAGE_DIR}/usr/bin/LiliumFS" "${OUT_DIR}/LiliumFS"
chmod +x "${OUT_DIR}/LiliumFS"

if [[ -d "${STAGE_DIR}/usr/lib" ]]; then
    cp -a "${STAGE_DIR}/usr/lib/." "${OUT_DIR}/lib/"
fi

if [[ -d "${STAGE_DIR}/usr/plugins" ]]; then
    mkdir -p "${OUT_DIR}/plugins"
    cp -a "${STAGE_DIR}/usr/plugins/." "${OUT_DIR}/plugins/"
    cat > "${OUT_DIR}/qt.conf" <<'EOF'
[Paths]
Plugins = plugins
EOF
fi

# 6. Patch RPATH so binary and bundled libs resolve from $ORIGIN/lib
log "Patching RPATH to \$ORIGIN/lib..."
patchelf --set-rpath '$ORIGIN/lib' "${OUT_DIR}/LiliumFS"

while IFS= read -r -d '' sofile; do
    patchelf --set-rpath '$ORIGIN' "$sofile" 2>/dev/null || true
done < <(find "${OUT_DIR}/lib" -maxdepth 1 -type f -name '*.so*' -print0)

# 7. Build SvelteKit frontend
if [[ "$SKIP_FRONTEND" -eq 0 ]]; then
    log "Building SvelteKit frontend..."
    pushd "${ROOT_DIR}/client" >/dev/null
    if [[ ! -d node_modules ]]; then
        npm ci || npm install
    fi
    npm run build
    popd >/dev/null

    mkdir -p "${OUT_DIR}/client"
    cp -a "${ROOT_DIR}/client/build/." "${OUT_DIR}/client/"
else
    log "Skipping frontend build (--skip-frontend)"
fi

log "Done! Portable Linux bundle created at: ${OUT_DIR}"
ls -la "$OUT_DIR"
