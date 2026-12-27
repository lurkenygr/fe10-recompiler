#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CACHE_DIR="${HOME}/.cache/wii_recompiler"
MINGW_DIR="${CACHE_DIR}/llvm-mingw"
BUILD_TMP="${SCRIPT_DIR}/build_win"
OUT_DIR="${SCRIPT_DIR}/releases/WiiRecomp-Windows"
OUT_EXE="${OUT_DIR}/WiiRecomp-Windows-x86_64.exe"
mkdir -p "${OUT_DIR}"

find_mingw_bin() {
    if command -v x86_64-w64-mingw32-clang++ >/dev/null 2>&1; then
        dirname "$(command -v x86_64-w64-mingw32-clang++)"
        return 0
    fi
    if command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1; then
        dirname "$(command -v x86_64-w64-mingw32-g++)"
        return 0
    fi
    if [ -x "${MINGW_DIR}/bin/x86_64-w64-mingw32-clang++" ]; then
        echo "${MINGW_DIR}/bin"
        return 0
    fi
    return 1
}

echo "[1/4] Locating MinGW-w64 cross-compiler..."
MINGW_BIN=""
if MINGW_BIN="$(find_mingw_bin)"; then
    echo "Using cross-compiler in: ${MINGW_BIN}"
else
    echo "Downloading portable llvm-mingw (cached in ${MINGW_DIR})..."
    mkdir -p "${CACHE_DIR}"
    TAR_URL="$(curl -fsSL https://api.github.com/repos/mstorsjo/llvm-mingw/releases/latest | python3 -c '
import json, sys
d = json.load(sys.stdin)
cands = [a["browser_download_url"] for a in d.get("assets", [])
         if "ucrt" in a["name"] and "x86_64" in a["name"] and "ubuntu" in a["name"] and a["name"].endswith(".tar.xz")]
if not cands:
    raise SystemExit("No llvm-mingw ubuntu x86_64 UCRT tarball found")
cands.sort(key=lambda u: ("22.04" not in u, "20.04" not in u, u))
print(cands[0])
')"
    TMP_TAR="${CACHE_DIR}/llvm-mingw.tar.xz"
    curl -fL "${TAR_URL}" -o "${TMP_TAR}"
    rm -rf "${MINGW_DIR}"
    mkdir -p "${MINGW_DIR}"
    tar -xJf "${TMP_TAR}" --strip-components=1 -C "${MINGW_DIR}"
    rm -f "${TMP_TAR}"
    MINGW_BIN="${MINGW_DIR}/bin"
fi

if [ -x "${MINGW_BIN}/x86_64-w64-mingw32-clang++" ]; then
    CXX="${MINGW_BIN}/x86_64-w64-mingw32-clang++"
else
    CXX="${MINGW_BIN}/x86_64-w64-mingw32-g++"
fi
WINDRES="${MINGW_BIN}/x86_64-w64-mingw32-windres"

echo "[2/4] Generating embedded runtime header and Windows icon..."
rm -rf "${BUILD_TMP}"
mkdir -p "${BUILD_TMP}"
python3 "${SCRIPT_DIR}/packaging/gen_embedded_runtime.py" \
    --runtime-dir "${SCRIPT_DIR}/runtime" \
    --out-header "${BUILD_TMP}/embedded_runtime.hpp" \
    --svg "${SCRIPT_DIR}/packaging/wii-recomp.svg" \
    --out-ico "${BUILD_TMP}/wii-recomp.ico" \
    --out-rc "${BUILD_TMP}/wii-recomp.rc"

echo "[3/4] Compiling Windows resource and C++20 sources..."
"${WINDRES}" "${BUILD_TMP}/wii-recomp.rc" -O coff -o "${BUILD_TMP}/wii-recomp.res.o"

SRCS=(
    "${SCRIPT_DIR}/src/core/dump_scanner.cpp"
    "${SCRIPT_DIR}/src/core/ppc_decoder.cpp"
    "${SCRIPT_DIR}/src/core/cfg_builder.cpp"
    "${SCRIPT_DIR}/src/core/lifter.cpp"
    "${SCRIPT_DIR}/src/core/pipeline.cpp"
    "${SCRIPT_DIR}/src/win/wii_recomp_win_gui.cpp"
)
OBJS=()
for src in "${SRCS[@]}"; do
    base="$(basename "${src}" .cpp)"
    obj="${BUILD_TMP}/${base}.o"
    echo "  CXX ${base}.cpp"
    "${CXX}" -std=c++20 -O2 -DNDEBUG -Wall -Wextra -Wno-unused-parameter \
        -I"${SCRIPT_DIR}/include" -I"${BUILD_TMP}" \
        -c "${src}" -o "${obj}"
    OBJS+=("${obj}")
done

echo "[4/4] Linking standalone ${OUT_EXE}..."
"${CXX}" -std=c++20 -O2 -static -mwindows \
    "${OBJS[@]}" "${BUILD_TMP}/wii-recomp.res.o" \
    -o "${OUT_EXE}" \
    -lcomctl32 -lcomdlg32 -lshell32 -lole32 -luuid -lgdi32 -ldwmapi -luser32

rm -rf "${BUILD_TMP}"
ls -lh "${OUT_EXE}"
echo "SUCCESS: Created ${OUT_EXE}"
