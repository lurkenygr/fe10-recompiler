# FE10 Recompiler

A native static recompiler toolchain for **Fire Emblem: Radiant Dawn** (*FE10*, PowerPC 750CL / Broadway Wii), translating extracted Wii game executables (`main.dol` / `.rel`) into native C11 code compiled for **Linux** and **Windows** — no emulator required.

> **Disclaimer:** This repository contains only the recompiler toolchain and open runtime. **No copyrighted game files, ROMs, ISOs, or assets are included.** You must supply your own legally dumped, extracted Wii game folder (`DATA/sys/boot.bin`, `DATA/sys/main.dol`, `DATA/files/`).

---

## Standalone Editions (GitHub Releases)

Pre-built standalone releases are available on the [Releases](https://github.com/lurkenygr/fe10-recompiler/releases) page:

- **Windows Edition (`WiiRecomp-Windows-x86_64.zip`)** — Native dark-mode Win32 GUI (`WiiRecomp-Windows-x86_64.exe`) with built-in `--cli` and embedded runtime.
- **Linux Edition (`WiiRecomp-Linux-x86_64.zip`)** — Portable `WiiRecomp-Linux-x86_64.AppImage` with PyQt6 dark-mode GUI and built-in `--cli`.

### Quick Start — Windows
1. Install [MSYS2](https://www.msys2.org/) and open the **MSYS2 MINGW64** terminal:
   ```bash
   pacman -S --needed mingw-w64-x86_64-gcc make mingw-w64-x86_64-SDL2 mingw-w64-x86_64-sdl3
   ```
2. Extract `WiiRecomp-Windows-x86_64.zip` and launch `WiiRecomp-Windows-x86_64.exe`.
3. Select your extracted Wii game folder, output directory, and MSYS2 MinGW64 prefix (e.g., `C:\msys64\mingw64`), then click **Build & Compile**.
4. The recompiler automatically copies the required SDL2/SDL3 and MinGW runtime DLLs next to `recompiled_wii_app.exe` so you can launch the game directly by double-clicking it.

CLI mode is also supported:
```powershell
.\WiiRecomp-Windows-x86_64.exe --cli build-all --input C:\WiiDump --output C:\WiiOut --opt -O2
```

### Quick Start — Linux
```bash
# Launch the Linux GUI
./WiiRecomp-Linux-x86_64.AppImage

# Or run the headless CLI inside the AppImage
./WiiRecomp-Linux-x86_64.AppImage --cli build-all --input /path/to/ExtractedWiiGame --output ./recomp_out --cc gcc --opt -O2
```

---

## Key Features

- **Modern HD OpenGL Rendering** — `1600×900` widescreen-aware output (`SYSCONF` `IPL.AR=1` auto-patch), `3×–4×` supersampled EFB, `16×` anisotropic filtering, and optional GLSL post-processing (`F2`/`F3`/`F4`/`F11`).
- **Universal Controller & Dynamic Prompt HUD** — SDL2 HIDAPI support for DualShock 4, DualSense, Xbox, Switch Pro, and keyboard with radial deadzones, stick-to-D-Pad hysteresis, GameCube SI direct polling, and an auto-detecting button prompt bar (`F1`).
- **Built-In QoL Suite (`F9` or `L1+R1+Options`)**
  - **Save States (`WST1`):** 8 sparse-page slots (`F5` Quick Save, `F6` Next Slot, `F7` Quick Load).
  - **Gecko Cheat Engine:** Built-in WiiRD/Gecko interpreter with `RFEP01` & `RFEE01` tables plus custom `cheats/*.txt` loading.
  - **Mod Manager:** Drop mods into `mods/<ModName>/` (`mod.ini`, `files/`, `sys/`, `cheats.txt`) to override assets and inject patches.

---

## In-Game Hotkeys

| Key / Combo | Action |
| :--- | :--- |
| `F9` / `L1+R1+Options` | Open QoL Menu (`SAVES` / `CHEATS` / `MODS` / `SYSTEM`) |
| `F5` / `F6` / `F7` | Quick Save / Cycle Slot / Quick Load (8 slots) |
| `F1` | Cycle dynamic controller / keyboard prompt HUD |
| `F2` / `F3` / `F4` | Toggle HD post-processing shader, supersampling & aspect ratio |
| `F11` / `Alt+Enter` | Toggle fullscreen presentation |

---

## Building from Source (Linux)

### 1. Core Library, CLI & Tests
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

### 2. Linux AppImage
```bash
./build_appimage.sh
# Produces ./releases/WiiRecomp-Linux/WiiRecomp-Linux-x86_64.AppImage
```

### 3. Windows `.exe` (Cross-compiled from Linux)
```bash
./build_windows_exe.sh
# Downloads/caches portable llvm-mingw in ~/.cache/wii_recompiler/llvm-mingw
# Produces standalone ./releases/WiiRecomp-Windows/WiiRecomp-Windows-x86_64.exe
```

### 4. Package Release Archives
```bash
./package_releases.sh
# Produces ./releases/WiiRecomp-Linux-x86_64.zip and ./releases/WiiRecomp-Windows-x86_64.zip
```
