#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
KEEP_APPDIR=0
for arg in "$@"; do
    if [ "${arg}" = "--keep-appdir" ]; then
        KEEP_APPDIR=1
    fi
done
BUILD_DIR="${SCRIPT_DIR}/build"
APPDIR="${SCRIPT_DIR}/AppDir"
TOOLS_DIR="${SCRIPT_DIR}/packaging/tools"
OUTPUT_DIR="${SCRIPT_DIR}/releases/WiiRecomp-Linux"
OUTPUT_APPIMAGE="${OUTPUT_DIR}/WiiRecomp-Linux-x86_64.AppImage"
mkdir -p "${OUTPUT_DIR}"
APPIMAGETOOL_URL="https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage"
RUNTIME_URL="https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-x86_64"

echo "[1/5] Building C++20 recompiler core..."
cmake -S "${SCRIPT_DIR}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release
cmake --build "${BUILD_DIR}" -j"$(nproc)"

echo "[2/5] Preparing AppDir staging directory..."
rm -rf "${APPDIR}"
mkdir -p "${APPDIR}/usr/bin" "${APPDIR}/usr/lib" "${APPDIR}/usr/share/wii_recomp"

DESTDIR="${APPDIR}" cmake --install "${BUILD_DIR}" --prefix /usr

# Desktop entry & icon (AppImage spec requires .desktop + PNG .DirIcon at AppDir root)
cp "${SCRIPT_DIR}/packaging/wii-recomp.desktop" "${APPDIR}/wii-recomp.desktop"
cp "${SCRIPT_DIR}/packaging/wii-recomp.svg" "${APPDIR}/wii-recomp.svg"
if command -v rsvg-convert >/dev/null 2>&1; then
    rsvg-convert -w 256 -h 256 "${SCRIPT_DIR}/packaging/wii-recomp.svg" -o "${APPDIR}/wii-recomp.png"
    ln -sf wii-recomp.png "${APPDIR}/.DirIcon"
elif command -v magick >/dev/null 2>&1; then
    magick -background none -resize 256x256 "${SCRIPT_DIR}/packaging/wii-recomp.svg" "${APPDIR}/wii-recomp.png"
    ln -sf wii-recomp.png "${APPDIR}/.DirIcon"
else
    ln -sf wii-recomp.svg "${APPDIR}/.DirIcon"
fi
mkdir -p "${APPDIR}/usr/share/applications" "${APPDIR}/usr/share/icons/hicolor/scalable/apps" "${APPDIR}/usr/share/icons/hicolor/256x256/apps"
cp "${SCRIPT_DIR}/packaging/wii-recomp.desktop" "${APPDIR}/usr/share/applications/wii-recomp.desktop"
cp "${SCRIPT_DIR}/packaging/wii-recomp.svg" "${APPDIR}/usr/share/icons/hicolor/scalable/apps/wii-recomp.svg"
if [ -f "${APPDIR}/wii-recomp.png" ]; then
    cp "${APPDIR}/wii-recomp.png" "${APPDIR}/usr/share/icons/hicolor/256x256/apps/wii-recomp.png"
fi

if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "${APPDIR}/wii-recomp.desktop"
fi

echo "[3/5] Bundling Python 3, PyQt6, and Qt6 plugins inside AppDir..."
PYTHON_BIN="$(command -v python3)"
PY_VER="$("${PYTHON_BIN}" -c 'import sys; print(f"{sys.version_info.major}.{sys.version_info.minor}")')"
PY_STDLIB="$("${PYTHON_BIN}" -c 'import sysconfig; print(sysconfig.get_path("stdlib"))')"
PY_PLATLIB="$("${PYTHON_BIN}" -c 'import sysconfig; print(sysconfig.get_path("platlib"))')"
QT_PLUGINS="$("${PYTHON_BIN}" -c 'from PyQt6.QtCore import QLibraryInfo; print(QLibraryInfo.path(QLibraryInfo.LibraryPath.PluginsPath))' 2>/dev/null || true)"

mkdir -p "${APPDIR}/usr/lib/python${PY_VER}/site-packages"
cp -L "${PYTHON_BIN}" "${APPDIR}/usr/bin/python3"
ln -sf python3 "${APPDIR}/usr/bin/python"

# Bundle Python stdlib (trim heavy unneeded stdlib test/gui packages)
cp -a "${PY_STDLIB}/." "${APPDIR}/usr/lib/python${PY_VER}/"
rm -rf "${APPDIR}/usr/lib/python${PY_VER}/test" "${APPDIR}/usr/lib/python${PY_VER}/idlelib" \
       "${APPDIR}/usr/lib/python${PY_VER}/tkinter" "${APPDIR}/usr/lib/python${PY_VER}/__pycache__"

# Bundle PyQt6 & sip site-packages
SITE_ROOTS="$("${PYTHON_BIN}" -c "import site; print(':'.join(site.getsitepackages()))" | tr ':' ' ')"
for src_root in "${PY_PLATLIB}" ${SITE_ROOTS}; do
    for pkg in PyQt6 sip typing_extensions; do
        if [ -d "${src_root}/${pkg}" ] && [ ! -e "${APPDIR}/usr/lib/python${PY_VER}/site-packages/${pkg}" ]; then
            cp -a "${src_root}/${pkg}" "${APPDIR}/usr/lib/python${PY_VER}/site-packages/"
        fi
    done
    for meta in "${src_root}/"PyQt6*.dist-info "${src_root}/"pyqt6*.dist-info "${src_root}/"sip*.dist-info; do
        if [ -d "${meta}" ]; then
            cp -a "${meta}" "${APPDIR}/usr/lib/python${PY_VER}/site-packages/" 2>/dev/null || true
        fi
    done
done

# Bundle Qt6 platform plugins (platforms & xcbglintegrations)
mkdir -p "${APPDIR}/usr/lib/qt6/plugins"
if [ -n "${QT_PLUGINS}" ] && [ -d "${QT_PLUGINS}" ]; then
    for sub in platforms xcbglintegrations wayland-shell-integration iconengines imageformats; do
        if [ -d "${QT_PLUGINS}/${sub}" ]; then
            cp -a "${QT_PLUGINS}/${sub}" "${APPDIR}/usr/lib/qt6/plugins/"
        fi
    done
fi

# Bundle shared libraries into private usr/lib/app_deps (so AppImage Qt/Python libs don't pollute gcc/make)
mkdir -p "${APPDIR}/usr/lib/app_deps"
bundle_deps() {
    local target="$1"
    ldd "${target}" 2>/dev/null | awk '/=> \// {print $3}' | while read -r lib; do
        local base
        base="$(basename "${lib}")"
        case "${base}" in
            libc.so*|libm.so*|libdl.so*|libpthread.so*|librt.so*|libresolv.so*|libutil.so*|\
            libstdc++.so*|libgcc_s.so*|ld-linux*|libGL.so*|libGLX.so*|libEGL.so*|libOpenGL.so*|\
            libX11.so*|libxcb.so*|libdrm.so*|libwayland*|libfontconfig.so*|libfreetype.so*)
                continue
                ;;
        esac
        if [ -f "${lib}" ] && [ ! -e "${APPDIR}/usr/lib/app_deps/${base}" ]; then
            cp -L "${lib}" "${APPDIR}/usr/lib/app_deps/${base}" || true
        fi
    done
}

bundle_deps "${APPDIR}/usr/bin/wii_recomp"
bundle_deps "${APPDIR}/usr/bin/python3"
find "${APPDIR}/usr/lib/python${PY_VER}/site-packages/PyQt6" -maxdepth 2 -name "*.so" 2>/dev/null | while read -r sofile; do
    bundle_deps "${sofile}"
done
find "${APPDIR}/usr/lib/qt6/plugins" -name "*.so" 2>/dev/null | while read -r sofile; do
    bundle_deps "${sofile}"
done

echo "[4/5] Writing AppRun entrypoint..."
cat > "${APPDIR}/AppRun" <<EOF
#!/usr/bin/env bash
set -e
HERE="\$(dirname "\$(readlink -f "\$0")")"
export APPDIR="\${HERE}"
export PATH="\${HERE}/usr/bin:\${PATH}"
export LD_LIBRARY_PATH="\${HERE}/usr/lib/app_deps:\${LD_LIBRARY_PATH:-}"
export PYTHONHOME="\${HERE}/usr"
export PYTHONPATH="\${HERE}/usr/lib/python${PY_VER}:\${HERE}/usr/lib/python${PY_VER}/site-packages"
export QT_PLUGIN_PATH="\${HERE}/usr/lib/qt6/plugins"
export QT_QPA_PLATFORM_PLUGIN_PATH="\${HERE}/usr/lib/qt6/plugins/platforms"

if [ "\${1:-}" = "--cli" ]; then
    shift
    exec "\${HERE}/usr/bin/wii_recomp" "\$@"
fi

exec "\${HERE}/usr/bin/python3" "\${HERE}/usr/share/wii_recomp/gui/wii_recomp_gui.py" "\$@"
EOF
chmod +x "${APPDIR}/AppRun"

echo "[5/5] Packaging WiiRecomp-x86_64.AppImage..."
APPIMAGETOOL_BIN=""
if command -v appimagetool >/dev/null 2>&1; then
    APPIMAGETOOL_BIN="$(command -v appimagetool)"
elif [ -x "${TOOLS_DIR}/appimagetool-x86_64.AppImage" ]; then
    APPIMAGETOOL_BIN="${TOOLS_DIR}/appimagetool-x86_64.AppImage"
elif command -v linuxdeploy >/dev/null 2>&1; then
    APPIMAGETOOL_BIN="linuxdeploy"
else
    mkdir -p "${TOOLS_DIR}"
    echo "appimagetool not found in PATH; downloading official appimagetool-x86_64.AppImage..."
    if command -v curl >/dev/null 2>&1; then
        curl -fL "${APPIMAGETOOL_URL}" -o "${TOOLS_DIR}/appimagetool-x86_64.AppImage"
    elif command -v wget >/dev/null 2>&1; then
        wget -O "${TOOLS_DIR}/appimagetool-x86_64.AppImage" "${APPIMAGETOOL_URL}"
    else
        echo "ERROR: Neither appimagetool, curl, nor wget is available." >&2
        exit 1
    fi
    chmod +x "${TOOLS_DIR}/appimagetool-x86_64.AppImage"
    APPIMAGETOOL_BIN="${TOOLS_DIR}/appimagetool-x86_64.AppImage"
fi

RUNTIME_FILE="${TOOLS_DIR}/runtime-x86_64"
if [ "${APPIMAGETOOL_BIN}" != "linuxdeploy" ] && [ ! -f "${RUNTIME_FILE}" ]; then
    mkdir -p "${TOOLS_DIR}"
    echo "Downloading AppImage type2 runtime..."
    if command -v curl >/dev/null 2>&1; then
        curl -fL "${RUNTIME_URL}" -o "${RUNTIME_FILE}"
    elif command -v wget >/dev/null 2>&1; then
        wget -O "${RUNTIME_FILE}" "${RUNTIME_URL}"
    fi
fi

if [ "${APPIMAGETOOL_BIN}" = "linuxdeploy" ]; then
    ARCH=x86_64 linuxdeploy --appdir "${APPDIR}" --output appimage
else
    RUNTIME_ARGS=()
    if [ -f "${RUNTIME_FILE}" ]; then
        RUNTIME_ARGS+=(--runtime-file "${RUNTIME_FILE}")
    fi
    if [[ "${APPIMAGETOOL_BIN}" == *.AppImage ]]; then
        ARCH=x86_64 "${APPIMAGETOOL_BIN}" --appimage-extract-and-run "${RUNTIME_ARGS[@]}" "${APPDIR}" "${OUTPUT_APPIMAGE}"
    else
        ARCH=x86_64 "${APPIMAGETOOL_BIN}" "${RUNTIME_ARGS[@]}" "${APPDIR}" "${OUTPUT_APPIMAGE}"
    fi
fi

chmod +x "${OUTPUT_APPIMAGE}"
if [ "${KEEP_APPDIR}" -eq 0 ]; then
    echo "Cleaning temporary AppDir staging directory..."
    rm -rf "${APPDIR}"
fi
echo "SUCCESS: Created ${OUTPUT_APPIMAGE}"
