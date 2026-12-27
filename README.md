# FE10 Recompiler

Static recompiler for **Fire Emblem: Radiant Dawn** (Wii / PowerPC 750CL) that translates extracted Wii game files into native **Windows** and **Linux** executables.

> **Note:** No copyrighted game files, ISOs, or ROMs are included. You must provide your own legally dumped, extracted Wii game folder (`DATA/sys/boot.bin`, `DATA/sys/main.dol`, `DATA/files/`).

## Download

Pre-built standalone editions are available on the [Releases](https://github.com/lurkenygr/fe10-recompiler/releases) page:

- **Windows:** `WiiRecomp-Windows-x86_64.zip` (`WiiRecomp-Windows-x86_64.exe`)
- **Linux:** `WiiRecomp-Linux-x86_64.zip` (`WiiRecomp-Linux-x86_64.AppImage`)

## Quick Start

### Windows
1. Install [MSYS2](https://www.msys2.org/) and run in **MSYS2 MINGW64**:
   ```bash
   pacman -S --needed mingw-w64-x86_64-gcc make mingw-w64-x86_64-SDL2 mingw-w64-x86_64-sdl3
   ```
2. Extract `WiiRecomp-Windows-x86_64.zip` and open `WiiRecomp-Windows-x86_64.exe`.
3. Select your extracted game folder, output folder, and MinGW64 prefix (e.g. `C:\msys64\mingw64`), then click **Build & Compile**.
4. Run `recompiled_wii_app.exe` in the output folder (required DLLs are copied automatically).

### Linux
```bash
./WiiRecomp-Linux-x86_64.AppImage
```
Or headless CLI:
```bash
./WiiRecomp-Linux-x86_64.AppImage --cli build-all --input /path/to/WiiDump --output ./out --cc gcc --opt -O2
```

## Features

- **HD OpenGL Graphics:** 16:9 widescreen (`1600×900`), `3×–4×` supersampling, `16×` anisotropic filtering, and optional post-processing.
- **Controller & Keyboard Support:** Plug-and-play DualShock 4, DualSense, Xbox, Switch Pro, and keyboard with an auto-switching button prompt HUD.
- **In-Game QoL Menu (`F9` / `L1+R1+Options`):**
  - **Save States:** 8 slots (`F5` Save, `F6` Slot, `F7` Load)
  - **Cheats:** Built-in WiiRD/Gecko engine (`RFEP01` / `RFEE01` + `cheats/*.txt`)
  - **Mods:** Drop-in asset/cheat mods in `mods/<ModName>/`

## Hotkeys

| Key | Action |
| :--- | :--- |
| `F9` / `L1+R1+Options` | QoL Menu (Saves / Cheats / Mods / System) |
| `F5` / `F6` / `F7` | Quick Save / Switch Slot / Quick Load |
| `F1` | Cycle button prompt HUD |
| `F2` / `F3` / `F4` | Shader / Resolution / Aspect Ratio |
| `F11` / `Alt+Enter` | Fullscreen |

## Build from Source (Linux)

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

Package standalone releases:
```bash
./build_appimage.sh
./build_windows_exe.sh
./package_releases.sh
```

## License

MIT + NO CLAUDE License (`MITNC-1.0` / `LicenseRef-MITNC-1.0`) — see [LICENSE](LICENSE).
