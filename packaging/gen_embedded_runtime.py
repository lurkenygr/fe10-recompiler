#!/usr/bin/env python3
"""
Generate an embedded C++ header containing all runtime/ files plus a Windows .ico/.rc
so WiiRecomp-Windows-x86_64.exe is completely self-contained.
"""

import argparse
import io
import struct
import subprocess
import sys
from pathlib import Path


def generate_embedded_header(runtime_dir: Path, out_header: Path) -> None:
    files = sorted(p for p in runtime_dir.rglob("*") if p.is_file())
    if not files:
        raise RuntimeError(f"No files found in runtime dir: {runtime_dir}")

    lines: list[str] = [
        "#pragma once",
        "#include <cstddef>",
        "#include <cstdint>",
        "#include <filesystem>",
        "#include <fstream>",
        "#include <string>",
        "",
        "namespace recomp_embedded {",
        "",
        "struct EmbeddedFile {",
        "    const char* rel_path;",
        "    const uint8_t* data;",
        "    std::size_t size;",
        "};",
        "",
    ]

    entries: list[tuple[str, str, int]] = []
    for idx, fpath in enumerate(files):
        rel = fpath.relative_to(runtime_dir).as_posix()
        data = fpath.read_bytes()
        sym = f"kFile_{idx}"
        entries.append((rel, sym, len(data)))
        lines.append(f"static const uint8_t {sym}[{max(1, len(data))}] = {{")
        if data:
            for off in range(0, len(data), 20):
                chunk = data[off : off + 20]
                lines.append("    " + ",".join(f"0x{b:02x}" for b in chunk) + ",")
        else:
            lines.append("    0x00")
        lines.append("};")
        lines.append("")

    lines.append(f"static const EmbeddedFile kRuntimeFiles[{len(entries)}] = {{")
    for rel, sym, sz in entries:
        lines.append(f'    {{"{rel}", {sym}, {sz}u}},')
    lines.append("};")
    lines.append("")
    lines.append(f"static constexpr std::size_t kRuntimeFileCount = {len(entries)}u;")
    lines.append("")
    lines.extend([
        "inline bool extract_runtime_to(const std::filesystem::path& dst_dir, std::string* out_err = nullptr) {",
        "    std::error_code ec;",
        "    std::filesystem::create_directories(dst_dir, ec);",
        "    if (ec) {",
        "        if (out_err) *out_err = \"Failed to create embedded runtime dir: \" + ec.message();",
        "        return false;",
        "    }",
        "    for (std::size_t i = 0; i < kRuntimeFileCount; ++i) {",
        "        const auto& ef = kRuntimeFiles[i];",
        "        std::filesystem::path out_file = dst_dir / ef.rel_path;",
        "        std::filesystem::create_directories(out_file.parent_path(), ec);",
        "        if (ec) {",
        "            if (out_err) *out_err = \"Failed to create dir for: \" + out_file.string();",
        "            return false;",
        "        }",
        "        std::ofstream ofs(out_file, std::ios::binary | std::ios::trunc);",
        "        if (!ofs) {",
        "            if (out_err) *out_err = \"Failed to write runtime file: \" + out_file.string();",
        "            return false;",
        "        }",
        "        if (ef.size > 0) {",
        "            ofs.write(reinterpret_cast<const char*>(ef.data), static_cast<std::streamsize>(ef.size));",
        "        }",
        "        if (!ofs) {",
        "            if (out_err) *out_err = \"Write error for runtime file: \" + out_file.string();",
        "            return false;",
        "        }",
        "    }",
        "    return true;",
        "}",
        "",
        "} // namespace recomp_embedded",
        "",
    ])

    out_header.parent.mkdir(parents=True, exist_ok=True)
    out_header.write_text("\n".join(lines), encoding="utf-8")
    print(f"Embedded {len(entries)} runtime files -> {out_header}")


def generate_ico(svg_path: Path, out_ico: Path, out_rc: Path) -> None:
    sizes = [256, 64, 48, 32, 16]
    png_blobs: list[tuple[int, bytes]] = []

    try:
        from PIL import Image, ImageDraw  # type: ignore
    except ImportError:
        Image = None  # type: ignore

    for sz in sizes:
        blob = None
        if svg_path.is_file():
            try:
                res = subprocess.run(
                    ["rsvg-convert", "-w", str(sz), "-h", str(sz), str(svg_path)],
                    check=True,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL,
                )
                if res.stdout.startswith(b"\x89PNG"):
                    blob = res.stdout
            except (FileNotFoundError, subprocess.CalledProcessError):
                pass
        if blob is None and Image is not None:
            img = Image.new("RGBA", (sz, sz), (13, 17, 23, 255))
            d = ImageDraw.Draw(img)
            pad = max(1, sz // 16)
            d.rounded_rectangle([pad, pad, sz - pad, sz - pad], radius=max(2, sz // 5), fill=(21, 29, 46, 255), outline=(56, 189, 248, 255), width=max(1, sz // 24))
            lw = max(1, sz // 12)
            pts = [(sz * 0.2, sz * 0.34), (sz * 0.3, sz * 0.68), (sz * 0.39, sz * 0.44), (sz * 0.48, sz * 0.68), (sz * 0.58, sz * 0.34)]
            d.line(pts, fill=(96, 165, 250, 255), width=lw)
            d.line([(sz * 0.63, sz * 0.51), (sz * 0.81, sz * 0.51)], fill=(52, 211, 153, 255), width=lw)
            buf = io.BytesIO()
            img.save(buf, format="PNG")
            blob = buf.getvalue()
        if blob is not None:
            png_blobs.append((sz, blob))

    if not png_blobs:
        raise RuntimeError("Could not rasterize icon (install librsvg or pillow).")

    out_ico.parent.mkdir(parents=True, exist_ok=True)
    header = struct.pack("<HHH", 0, 1, len(png_blobs))
    offset = 6 + 16 * len(png_blobs)
    dir_entries = bytearray()
    payload = bytearray()
    for sz, blob in png_blobs:
        w = 0 if sz >= 256 else sz
        h = 0 if sz >= 256 else sz
        dir_entries += struct.pack("<BBBBHHII", w, h, 0, 0, 1, 32, len(blob), offset)
        payload += blob
        offset += len(blob)

    out_ico.write_bytes(header + bytes(dir_entries) + bytes(payload))
    manifest_path = out_rc.parent / "wii-recomp.manifest"
    manifest_path.write_text(
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
        '<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">\n'
        '  <assemblyIdentity version="1.0.0.0" processorArchitecture="amd64" name="WiiStaticRecompiler" type="win32"/>\n'
        '  <application xmlns="urn:schemas-microsoft-com:asm.v3">\n'
        '    <windowsSettings>\n'
        '      <activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage>\n'
        '      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true/pm</dpiAware>\n'
        '    </windowsSettings>\n'
        '  </application>\n'
        '</assembly>\n',
        encoding="utf-8",
    )
    out_rc.write_text(
        f'1 ICON "{out_ico.name}"\n'
        f'1 24 "{manifest_path.name}"\n',
        encoding="utf-8",
    )
    print(f"Generated icon ({len(png_blobs)} sizes) & UTF-8 manifest -> {out_ico}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--runtime-dir", type=Path, required=True)
    ap.add_argument("--out-header", type=Path, required=True)
    ap.add_argument("--svg", type=Path, required=True)
    ap.add_argument("--out-ico", type=Path, required=True)
    ap.add_argument("--out-rc", type=Path, required=True)
    args = ap.parse_args()

    generate_embedded_header(args.runtime_dir, args.out_header)
    generate_ico(args.svg, args.out_ico, args.out_rc)
    return 0


if __name__ == "__main__":
    sys.exit(main())
