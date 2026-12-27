#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REL_DIR="${SCRIPT_DIR}/releases"
LIN_DIR="${REL_DIR}/WiiRecomp-Linux"
WIN_DIR="${REL_DIR}/WiiRecomp-Windows"
LIN_ZIP="${REL_DIR}/WiiRecomp-Linux-x86_64.zip"
WIN_ZIP="${REL_DIR}/WiiRecomp-Windows-x86_64.zip"

mkdir -p "${LIN_DIR}" "${WIN_DIR}"

# Migrate top-level binaries if still present
if [ -f "${SCRIPT_DIR}/WiiRecomp-Linux-x86_64.AppImage" ] && [ ! -f "${LIN_DIR}/WiiRecomp-Linux-x86_64.AppImage" ]; then
    mv "${SCRIPT_DIR}/WiiRecomp-Linux-x86_64.AppImage" "${LIN_DIR}/WiiRecomp-Linux-x86_64.AppImage"
fi
if [ -f "${SCRIPT_DIR}/WiiRecomp-Windows-x86_64.exe" ] && [ ! -f "${WIN_DIR}/WiiRecomp-Windows-x86_64.exe" ]; then
    mv "${SCRIPT_DIR}/WiiRecomp-Windows-x86_64.exe" "${WIN_DIR}/WiiRecomp-Windows-x86_64.exe"
fi

if [ ! -f "${LIN_DIR}/WiiRecomp-Linux-x86_64.AppImage" ]; then
    echo "ERROR: Missing ${LIN_DIR}/WiiRecomp-Linux-x86_64.AppImage. Run ./build_appimage.sh first." >&2
    exit 1
fi
if [ ! -f "${WIN_DIR}/WiiRecomp-Windows-x86_64.exe" ]; then
    echo "ERROR: Missing ${WIN_DIR}/WiiRecomp-Windows-x86_64.exe. Run ./build_windows_exe.sh first." >&2
    exit 1
fi

# ── Populate Linux release folder ────────────────────────────────────────────
chmod +x "${LIN_DIR}/WiiRecomp-Linux-x86_64.AppImage"
cp "${SCRIPT_DIR}/packaging/wii-recomp.desktop" "${LIN_DIR}/wii-recomp.desktop"
cp "${SCRIPT_DIR}/packaging/wii-recomp.svg" "${LIN_DIR}/wii-recomp.svg"
cat > "${LIN_DIR}/README-Linux.txt" <<'EOF'
Wii Static Recompiler — Linux Edition (x86_64 AppImage)
=======================================================

Quick Start
-----------
1. Make sure the AppImage is executable:
     chmod +x WiiRecomp-Linux-x86_64.AppImage
2. Launch the desktop GUI (double-click or run in terminal):
     ./WiiRecomp-Linux-x86_64.AppImage
3. Or run headless CLI mode:
     ./WiiRecomp-Linux-x86_64.AppImage --cli build-all \
       --input /path/to/ExtractedWiiGame --output ./recomp_out --cc gcc --opt -O2

Host Requirements (to compile games into native Linux binaries)
---------------------------------------------------------------
  Arch / CachyOS / Manjaro:
    sudo pacman -S --needed base-devel gcc clang make pkgconf sdl2 libglvnd
  Debian / Ubuntu:
    sudo apt install -y build-essential gcc clang make pkg-config libsdl2-dev libgl-dev

In-Game Hotkeys
---------------
  F9 / L1+R1+Options : Open QoL Menu (SAVES / CHEATS / MODS / SYSTEM)
  F5 / F6 / F7       : Quick Save / Next Slot / Quick Load (8 slots)
  F1                 : Cycle dynamic controller / keyboard prompt HUD
  F2 / F3 / F4       : Toggle HD post-processing shader, supersampling & view
  F11 / Alt+Enter    : Toggle fullscreen

Contents
--------
  WiiRecomp-Linux-x86_64.AppImage  - Self-contained PyQt6 GUI, CLI & runtime
  wii-recomp.desktop               - Optional desktop launcher entry
  wii-recomp.svg                   - Application icon
  README-Linux.txt                 - This file
EOF

# ── Populate Windows release folder ──────────────────────────────────────────
rm -rf "${WIN_DIR}/runtime"
mkdir -p "${WIN_DIR}/runtime"
cp -r "${SCRIPT_DIR}/runtime/include" "${WIN_DIR}/runtime/"
cp -r "${SCRIPT_DIR}/runtime/src" "${WIN_DIR}/runtime/"
cat > "${WIN_DIR}/README-Windows.txt" <<'EOF'
Wii Static Recompiler — Windows Edition (x86_64 .exe)
=====================================================

Quick Start
-----------
1. Double-click WiiRecomp-Windows-x86_64.exe to launch the native dark-mode GUI.
   No external DLLs are required — only standard Windows 10/11 system libraries
   and UCRT are used, and the C11 runtime is also embedded directly in the .exe.
2. Or run headless CLI mode from PowerShell / Command Prompt:
     .\WiiRecomp-Windows-x86_64.exe --cli build-all `
       --input C:\Path\To\ExtractedWiiGame --output C:\Path\To\Output --opt -O2

Host Requirements (to compile games into Windows .exe binaries)
---------------------------------------------------------------
  Install MSYS2 (https://www.msys2.org/) and run in the MSYS2 UCRT64/MINGW64 shell:
    pacman -S --needed mingw-w64-x86_64-gcc make mingw-w64-x86_64-SDL2
  Optionally select your MinGW-w64 SDL2 prefix folder in the GUI if not auto-detected.

In-Game Hotkeys
---------------
  F9 / L1+R1+Options : Open QoL Menu (SAVES / CHEATS / MODS / SYSTEM)
  F5 / F6 / F7       : Quick Save / Next Slot / Quick Load (8 slots)
  F1                 : Cycle dynamic controller / keyboard prompt HUD
  F2 / F3 / F4       : Toggle HD post-processing shader, supersampling & view
  F11 / Alt+Enter    : Toggle fullscreen

Contents
--------
  WiiRecomp-Windows-x86_64.exe  - Self-contained native Win32 GUI + CLI + embedded runtime
  runtime/                      - Copy of the C11 + SDL2 + OpenGL runtime headers & sources
  README-Windows.txt            - This file
EOF

# ── Build upload-ready ZIP archives ──────────────────────────────────────────
rm -f "${LIN_ZIP}" "${WIN_ZIP}"
echo "[1/2] Packaging ${LIN_ZIP}..."
(cd "${REL_DIR}" && zip -r -1 -q "$(basename "${LIN_ZIP}")" "WiiRecomp-Linux")
echo "[2/2] Packaging ${WIN_ZIP}..."
(cd "${REL_DIR}" && zip -r -9 -q "$(basename "${WIN_ZIP}")" "WiiRecomp-Windows")

echo "SUCCESS: Created release folders and ZIP archives:"
ls -lh "${LIN_ZIP}" "${WIN_ZIP}"
ls -la "${LIN_DIR}" "${WIN_DIR}"
