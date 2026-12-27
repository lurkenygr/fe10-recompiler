#pragma once

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#include <map>
#include <optional>
#include <functional>

namespace recomp {

inline std::filesystem::path utf8_path(const std::string& s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

inline std::string path_to_utf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

enum class Endianness {
    Auto = 0,
    BigEndian,
    LittleEndian,
    ByteSwapped16
};

inline const char* to_string(Endianness e) {
    switch (e) {
        case Endianness::Auto: return "Auto";
        case Endianness::BigEndian: return "Big-Endian";
        case Endianness::LittleEndian: return "Little-Endian";
        case Endianness::ByteSwapped16: return "Byte-Swapped 16-bit";
    }
    return "Unknown";
}

inline uint16_t read_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

inline uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

inline uint64_t read_be64(const uint8_t* p) {
    return (static_cast<uint64_t>(read_be32(p)) << 32) | read_be32(p + 4);
}

inline uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

inline uint32_t read_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint32_t read_u32_with_endian(const uint8_t* p, Endianness e) {
    switch (e) {
        case Endianness::LittleEndian:
            return read_le32(p);
        case Endianness::ByteSwapped16:
            // 16-bit word-swapped big-endian: bytes [1,0,3,2] -> MSB..LSB
            return (static_cast<uint32_t>(p[1]) << 24) |
                   (static_cast<uint32_t>(p[0]) << 16) |
                   (static_cast<uint32_t>(p[3]) << 8) |
                   static_cast<uint32_t>(p[2]);
        case Endianness::BigEndian:
        case Endianness::Auto:
        default:
            return read_be32(p);
    }
}

inline void write_be32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

enum class DumpFormat {
    Unknown = 0,
    ExtractedWiiDisc,
    DolExecutable,
    Elf32PowerPC,
    RelModule,
    WiiOrGcIso,
    WbfsDisc,
    RawPowerPCBinary
};

inline const char* to_string(DumpFormat fmt) {
    switch (fmt) {
        case DumpFormat::Unknown: return "Unknown";
        case DumpFormat::ExtractedWiiDisc: return "Extracted Wii Disc (DATA/sys/main.dol)";
        case DumpFormat::DolExecutable: return "Nintendo Wii/GC DOL";
        case DumpFormat::Elf32PowerPC: return "PowerPC ELF32";
        case DumpFormat::RelModule: return "Nintendo REL Relocatable Module";
        case DumpFormat::WiiOrGcIso: return "Wii/GC Disc Image (ISO/GCM)";
        case DumpFormat::WbfsDisc: return "Wii Backup File System (WBFS)";
        case DumpFormat::RawPowerPCBinary: return "Raw PowerPC Binary/ROM";
    }
    return "Unknown";
}

enum class SectionKind {
    Code,
    Data,
    ReadOnlyData,
    Bss
};

inline const char* to_string(SectionKind k) {
    switch (k) {
        case SectionKind::Code: return "CODE";
        case SectionKind::Data: return "DATA";
        case SectionKind::ReadOnlyData: return "RODATA";
        case SectionKind::Bss: return "BSS";
    }
    return "DATA";
}

struct MemorySection {
    std::string name;
    SectionKind kind = SectionKind::Data;
    uint32_t virtual_addr = 0;
    uint32_t file_offset = 0;
    uint32_t size = 0;
    std::vector<uint8_t> bytes; // normalized to Big-Endian guest byte order for code/data

    bool contains(uint32_t addr) const {
        return size > 0 && addr >= virtual_addr &&
               static_cast<uint64_t>(addr) < static_cast<uint64_t>(virtual_addr) + size;
    }
};

struct SymbolInfo {
    uint32_t addr = 0;
    uint32_t size = 0;
    std::string name;
    std::string section;
    bool is_function = true;
};

struct AssetFileInfo {
    std::string relative_path;
    std::string full_path;
    uint64_t size = 0;
    std::string category;
};

struct DiscoveredModule {
    std::string path;
    DumpFormat format = DumpFormat::Unknown;
    bool is_primary = false;
    uint64_t file_size = 0;
};

struct LoadedBinary {
    DumpFormat format = DumpFormat::Unknown;
    Endianness detected_endianness = Endianness::BigEndian;
    std::string game_id;
    std::string game_title;
    std::string primary_file_path;
    std::string root_dir;
    std::string data_files_dir;
    std::string fst_path;
    std::string boot_bin_path;
    std::string bi2_bin_path;
    std::string apploader_path;
    uint32_t entry_point = 0;
    uint32_t bss_addr = 0;
    uint32_t bss_size = 0;
    uint32_t sda_base = 0;   // r13 if known
    uint32_t sda2_base = 0;  // r2 if known

    std::vector<MemorySection> sections;
    std::vector<SymbolInfo> symbols;
    std::map<uint32_t, SymbolInfo> symbol_by_addr;
    std::vector<DiscoveredModule> discovered_modules;
    std::vector<AssetFileInfo> assets;
    std::vector<std::string> symbol_map_files;
    uint64_t total_asset_bytes = 0;

    // Fast lookup helpers across loaded sections
    const MemorySection* find_section(uint32_t addr) const {
        for (const auto& s : sections) {
            if (s.contains(addr)) return &s;
        }
        return nullptr;
    }

    const MemorySection* find_code_section(uint32_t addr) const {
        for (const auto& s : sections) {
            if (s.kind == SectionKind::Code && s.contains(addr)) return &s;
        }
        return nullptr;
    }

    bool read_u32(uint32_t addr, uint32_t& out) const {
        for (const auto& s : sections) {
            if (s.kind == SectionKind::Bss) continue;
            if (s.contains(addr) && static_cast<uint64_t>(addr) + 4 <= static_cast<uint64_t>(s.virtual_addr) + s.bytes.size()) {
                size_t off = addr - s.virtual_addr;
                out = read_be32(s.bytes.data() + off);
                return true;
            }
        }
        return false;
    }

    bool read_u8(uint32_t addr, uint8_t& out) const {
        for (const auto& s : sections) {
            if (s.kind == SectionKind::Bss) continue;
            if (s.contains(addr) && (addr - s.virtual_addr) < s.bytes.size()) {
                out = s.bytes[addr - s.virtual_addr];
                return true;
            }
        }
        return false;
    }
};

using LogCallback = std::function<void(const std::string&)>;
using ProgressCallback = std::function<void(int percent, const std::string& stage)>;

} // namespace recomp
