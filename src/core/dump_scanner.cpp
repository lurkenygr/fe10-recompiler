#include "recomp/dump_scanner.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <regex>
#include <sstream>

namespace fs = std::filesystem;

namespace recomp {

namespace {

std::string to_lower_str(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool read_file_bytes(const std::string& path, std::vector<uint8_t>& out, size_t max_bytes = 0) {
    std::ifstream ifs(utf8_path(path), std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    auto sz = static_cast<size_t>(ifs.tellg());
    if (max_bytes > 0 && sz > max_bytes) sz = max_bytes;
    ifs.seekg(0, std::ios::beg);
    out.resize(sz);
    if (sz > 0) {
        ifs.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz));
    }
    return true;
}

bool is_ignored_dir(const std::string& name) {
    return name == ".git" || name == "build" || name == "CMakeFiles" ||
           name == "wii_recompiler" || name == "@temp" || name == "__pycache__";
}

bool is_valid_dol_header(const std::vector<uint8_t>& data) {
    if (data.size() < 0x100) return false;
    uint32_t entry = read_be32(data.data() + 0xE0);
    if (entry < 0x80000000u || entry >= 0x94000000u) return false;
    bool has_text = false;
    for (int i = 0; i < 7; ++i) {
        uint32_t off = read_be32(data.data() + i * 4);
        uint32_t addr = read_be32(data.data() + 0x48 + i * 4);
        uint32_t sz = read_be32(data.data() + 0x90 + i * 4);
        if (sz > 0) {
            if (off < 0x100 || static_cast<uint64_t>(off) + sz > data.size()) return false;
            if (addr < 0x80000000u) return false;
            has_text = true;
        }
    }
    for (int i = 0; i < 11; ++i) {
        uint32_t off = read_be32(data.data() + 0x1C + i * 4);
        uint32_t sz = read_be32(data.data() + 0xAC + i * 4);
        if (sz > 0) {
            if (off < 0x100 || static_cast<uint64_t>(off) + sz > data.size()) return false;
        }
    }
    return has_text;
}

bool load_dol_bytes(const std::vector<uint8_t>& data,
                    const std::string& source_path,
                    LoadedBinary& out_binary,
                    std::string& out_error,
                    const LogCallback& log) {
    if (!is_valid_dol_header(data)) {
        out_error = "Invalid DOL header in " + source_path;
        return false;
    }

    out_binary.primary_file_path = source_path;
    if (out_binary.format == DumpFormat::Unknown) {
        out_binary.format = DumpFormat::DolExecutable;
    }
    out_binary.detected_endianness = Endianness::BigEndian;
    out_binary.entry_point = read_be32(data.data() + 0xE0);
    out_binary.bss_addr = read_be32(data.data() + 0xD8);
    out_binary.bss_size = read_be32(data.data() + 0xDC);
    out_binary.sections.clear();

    for (int i = 0; i < 7; ++i) {
        uint32_t off = read_be32(data.data() + i * 4);
        uint32_t addr = read_be32(data.data() + 0x48 + i * 4);
        uint32_t sz = read_be32(data.data() + 0x90 + i * 4);
        if (sz == 0) continue;
        MemorySection sec;
        sec.name = ".text" + std::to_string(i);
        sec.kind = SectionKind::Code;
        sec.virtual_addr = addr;
        sec.file_offset = off;
        sec.size = sz;
        sec.bytes.assign(data.begin() + off, data.begin() + off + sz);
        out_binary.sections.push_back(std::move(sec));
    }

    for (int i = 0; i < 11; ++i) {
        uint32_t off = read_be32(data.data() + 0x1C + i * 4);
        uint32_t addr = read_be32(data.data() + 0x64 + i * 4);
        uint32_t sz = read_be32(data.data() + 0xAC + i * 4);
        if (sz == 0) continue;
        MemorySection sec;
        sec.name = ".data" + std::to_string(i);
        // Heuristic: .data0/.data1 before or near text are often .init/.ctors/.rodata
        sec.kind = (i <= 1 && addr < 0x80010000u) ? SectionKind::ReadOnlyData : SectionKind::Data;
        sec.virtual_addr = addr;
        sec.file_offset = off;
        sec.size = sz;
        sec.bytes.assign(data.begin() + off, data.begin() + off + sz);
        out_binary.sections.push_back(std::move(sec));
    }

    if (out_binary.bss_size > 0 && out_binary.bss_addr >= 0x80000000u) {
        MemorySection bss;
        bss.name = ".bss";
        bss.kind = SectionKind::Bss;
        bss.virtual_addr = out_binary.bss_addr;
        bss.file_offset = 0;
        bss.size = out_binary.bss_size;
        out_binary.sections.push_back(std::move(bss));
    }

    // Auto-detect PowerPC EABI SDA base registers (r2, r13) from __start / __init_registers
    auto scan_sda_regs = [&](uint32_t start_pc, int max_insns) {
        uint32_t gpr_hi[32] = {};
        bool gpr_has_hi[32] = {};
        for (int k = 0; k < max_insns; ++k) {
            uint32_t w = 0;
            if (!out_binary.read_u32(start_pc + static_cast<uint32_t>(k * 4), w)) break;
            uint32_t op = w >> 26;
            uint32_t rd = (w >> 21) & 31u;
            uint32_t ra = (w >> 16) & 31u;
            uint16_t uimm = static_cast<uint16_t>(w & 0xFFFFu);
            int16_t simm = static_cast<int16_t>(uimm);
            if (op == 15 && ra == 0) { // lis rD, hi
                gpr_hi[rd] = static_cast<uint32_t>(simm) << 16;
                gpr_has_hi[rd] = true;
            } else if (op == 24 && gpr_has_hi[rd]) { // ori rA, rS, uimm
                uint32_t val = gpr_hi[rd] | uimm;
                if (ra == 2 && out_binary.sda2_base == 0) out_binary.sda2_base = val;
                if (ra == 13 && out_binary.sda_base == 0) out_binary.sda_base = val;
            } else if (op == 14 && ra != 0 && gpr_has_hi[ra]) { // addi rD, rA, simm
                uint32_t val = static_cast<uint32_t>(static_cast<int32_t>(gpr_hi[ra]) + simm);
                if (rd == 2 && out_binary.sda2_base == 0) out_binary.sda2_base = val;
                if (rd == 13 && out_binary.sda_base == 0) out_binary.sda_base = val;
            } else if (w == 0x4E800020u) {
                break;
            }
        }
    };
    scan_sda_regs(out_binary.entry_point, 64);
    uint32_t first_w = 0;
    if (out_binary.read_u32(out_binary.entry_point, first_w) && (first_w >> 26) == 18 && (first_w & 1u)) {
        int32_t disp = static_cast<int32_t>((first_w & 0x03FFFFFCu) << 6) >> 6;
        uint32_t init_regs = static_cast<uint32_t>(static_cast<int32_t>(out_binary.entry_point) + disp);
        scan_sda_regs(init_regs, 64);
    }

    if (log) {
        std::ostringstream oss;
        oss << "[Scanner] Loaded DOL: " << source_path
            << " | Entry=0x" << std::hex << out_binary.entry_point
            << " | BSS=0x" << out_binary.bss_addr << " (0x" << out_binary.bss_size << ")"
            << " | Sections=" << std::dec << out_binary.sections.size();
        log(oss.str());
    }
    return true;
}

void parse_boot_bin(const std::string& boot_path, LoadedBinary& out_binary, const LogCallback& log) {
    std::vector<uint8_t> buf;
    if (!read_file_bytes(boot_path, buf, 0x440) || buf.size() < 0x100) return;

    out_binary.boot_bin_path = boot_path;
    std::string gid;
    for (int i = 0; i < 6; ++i) {
        char c = static_cast<char>(buf[i]);
        if (std::isalnum(static_cast<unsigned char>(c))) gid.push_back(c);
    }
    out_binary.game_id = gid;

    std::string title;
    for (size_t i = 0x20; i < 0x60 && i < buf.size(); ++i) {
        if (buf[i] == 0) break;
        if (buf[i] >= 0x20 && buf[i] < 0x7F) title.push_back(static_cast<char>(buf[i]));
    }
    out_binary.game_title = title;

    uint32_t wii_magic = read_be32(buf.data() + 0x18);
    uint32_t gc_magic = read_be32(buf.data() + 0x1C);
    if (log) {
        std::ostringstream oss;
        oss << "[Scanner] Parsed boot.bin: ID=" << gid << " Title=\"" << title << "\""
            << (wii_magic == 0x5D1C9EA3u ? " [Wii Magic]" : (gc_magic == 0xC2339F3Du ? " [GC Magic]" : ""));
        log(oss.str());
    }
}

void normalize_to_big_endian(std::vector<uint8_t>& bytes, Endianness src) {
    if (src == Endianness::BigEndian || src == Endianness::Auto) return;
    size_t aligned = bytes.size() & ~size_t(3);
    for (size_t i = 0; i < aligned; i += 4) {
        uint32_t w = read_u32_with_endian(bytes.data() + i, src);
        write_be32(bytes.data() + i, w);
    }
}

std::string categorize_asset(const std::string& ext) {
    if (ext == ".brsar" || ext == ".brstm" || ext == ".brseq" || ext == ".dsp" || ext == ".adx") return "Audio";
    if (ext == ".thp" || ext == ".bik" || ext == ".mth") return "Video";
    if (ext == ".tpl" || ext == ".tex0" || ext == ".brres" || ext == ".arc" || ext == ".szs" || ext == ".u8") return "Graphics/Archive";
    if (ext == ".cms" || ext == ".bin" || ext == ".dat" || ext == ".cmp") return "GameData";
    return "Other";
}

} // namespace

Endianness DumpScanner::detect_ppc_endianness(const std::vector<uint8_t>& data) {
    if (data.size() < 16) return Endianness::BigEndian;

    auto score_order = [&](Endianness e) -> int64_t {
        int64_t score = 0;
        size_t limit = std::min<size_t>(data.size() & ~size_t(3), 256 * 1024);
        for (size_t i = 0; i < limit; i += 4) {
            uint32_t w = read_u32_with_endian(data.data() + i, e);
            if (w == 0x4E800020u) score += 40; // blr
            else if (w == 0x7C0802A6u) score += 40; // mflr r0
            else if (w == 0x7C0803A6u) score += 35; // mtlr r0
            else if ((w & 0xFFFF0000u) == 0x94210000u) score += 35; // stwu r1, d(r1)
            else if (w == 0x60000000u) score += 10; // nop
            uint32_t op = w >> 26;
            if (op == 14 || op == 15 || op == 16 || op == 18 || op == 32 || op == 36 || op == 31 || op == 21) {
                score += 1;
            }
        }
        return score;
    };

    int64_t be = score_order(Endianness::BigEndian);
    int64_t le = score_order(Endianness::LittleEndian);
    int64_t bs16 = score_order(Endianness::ByteSwapped16);

    if (le > be && le >= bs16) return Endianness::LittleEndian;
    if (bs16 > be && bs16 > le) return Endianness::ByteSwapped16;
    return Endianness::BigEndian;
}

bool DumpScanner::load_dol_file(const std::string& path,
                                LoadedBinary& out_binary,
                                std::string& out_error,
                                const LogCallback& log) {
    std::vector<uint8_t> data;
    if (!read_file_bytes(path, data)) {
        out_error = "Failed to open DOL file: " + path;
        return false;
    }
    return load_dol_bytes(data, path, out_binary, out_error, log);
}

bool DumpScanner::load_elf32_file(const std::string& path,
                                  Endianness endian_override,
                                  LoadedBinary& out_binary,
                                  std::string& out_error,
                                  const LogCallback& log) {
    std::vector<uint8_t> data;
    if (!read_file_bytes(path, data)) {
        out_error = "Failed to open ELF file: " + path;
        return false;
    }
    if (data.size() < 52 || data[0] != 0x7F || data[1] != 'E' || data[2] != 'L' || data[3] != 'F') {
        out_error = "Not an ELF file: " + path;
        return false;
    }
    if (data[4] != 1) {
        out_error = "Only ELF32 PowerPC is supported: " + path;
        return false;
    }

    Endianness elf_endian = (data[5] == 1) ? Endianness::LittleEndian : Endianness::BigEndian;
    if (endian_override != Endianness::Auto) {
        elf_endian = endian_override;
    }

    auto rd16 = [&](size_t off) -> uint16_t {
        return (elf_endian == Endianness::LittleEndian) ? read_le16(data.data() + off) : read_be16(data.data() + off);
    };
    auto rd32 = [&](size_t off) -> uint32_t {
        return read_u32_with_endian(data.data() + off, elf_endian);
    };

    uint16_t e_machine = rd16(18);
    if (e_machine != 20) { // EM_PPC
        out_error = "ELF machine is not PowerPC (e_machine=" + std::to_string(e_machine) + ")";
        return false;
    }

    out_binary.format = DumpFormat::Elf32PowerPC;
    out_binary.detected_endianness = elf_endian;
    out_binary.primary_file_path = path;
    out_binary.entry_point = rd32(24);
    out_binary.sections.clear();

    uint32_t e_shoff = rd32(32);
    uint16_t e_shentsize = rd16(46);
    uint16_t e_shnum = rd16(48);
    uint16_t e_shstrndx = rd16(50);

    auto get_sh_str = [&](uint32_t name_off) -> std::string {
        if (e_shstrndx >= e_shnum || e_shoff == 0) return {};
        size_t str_sh = static_cast<size_t>(e_shoff) + static_cast<size_t>(e_shstrndx) * e_shentsize;
        if (str_sh + 40 > data.size()) return {};
        uint32_t str_off = rd32(str_sh + 16);
        uint32_t str_sz = rd32(str_sh + 20);
        if (str_off + name_off >= data.size() || name_off >= str_sz) return {};
        return std::string(reinterpret_cast<const char*>(data.data() + str_off + name_off));
    };

    if (e_shoff != 0 && e_shentsize >= 40 && e_shnum > 0) {
        for (uint16_t i = 0; i < e_shnum; ++i) {
            size_t sh = static_cast<size_t>(e_shoff) + static_cast<size_t>(i) * e_shentsize;
            if (sh + 40 > data.size()) break;
            uint32_t sh_name = rd32(sh + 0);
            uint32_t sh_type = rd32(sh + 4);
            uint32_t sh_flags = rd32(sh + 8);
            uint32_t sh_addr = rd32(sh + 12);
            uint32_t sh_offset = rd32(sh + 16);
            uint32_t sh_size = rd32(sh + 20);
            uint32_t sh_link = rd32(sh + 24);
            uint32_t sh_entsize = rd32(sh + 36);

            // Parse symbol table if present (SHT_SYMTAB = 2)
            if (sh_type == 2 && sh_entsize >= 16 && sh_link < e_shnum) {
                size_t str_sh = static_cast<size_t>(e_shoff) + static_cast<size_t>(sh_link) * e_shentsize;
                if (str_sh + 40 <= data.size()) {
                    uint32_t str_off = rd32(str_sh + 16);
                    uint32_t str_sz = rd32(str_sh + 20);
                    uint32_t count = sh_size / sh_entsize;
                    for (uint32_t s = 0; s < count; ++s) {
                        size_t sym = static_cast<size_t>(sh_offset) + static_cast<size_t>(s) * sh_entsize;
                        if (sym + 16 > data.size()) break;
                        uint32_t st_name = rd32(sym + 0);
                        uint32_t st_value = rd32(sym + 4);
                        uint32_t st_size = rd32(sym + 8);
                        uint8_t st_info = data[sym + 12];
                        uint8_t st_type = st_info & 0xF;
                        if (st_type == 2 && st_value >= 0x80000000u && st_name < str_sz && str_off + st_name < data.size()) {
                            SymbolInfo info;
                            info.addr = st_value;
                            info.size = st_size;
                            info.name = reinterpret_cast<const char*>(data.data() + str_off + st_name);
                            info.is_function = true;
                            if (!info.name.empty()) {
                                out_binary.symbol_by_addr[info.addr] = info;
                                out_binary.symbols.push_back(std::move(info));
                            }
                        }
                    }
                }
            }

            if (!(sh_flags & 0x2u) || sh_size == 0) continue; // SHF_ALLOC = 2

            MemorySection sec;
            sec.name = get_sh_str(sh_name);
            if (sec.name.empty()) sec.name = ".sec" + std::to_string(i);
            sec.virtual_addr = sh_addr;
            sec.file_offset = sh_offset;
            sec.size = sh_size;

            if (sh_type == 8) { // SHT_NOBITS (.bss / .sbss)
                sec.kind = SectionKind::Bss;
                if (sec.name == ".bss") {
                    out_binary.bss_addr = sh_addr;
                    out_binary.bss_size = sh_size;
                }
            } else {
                if (sh_flags & 0x4u) sec.kind = SectionKind::Code; // SHF_EXECINSTR
                else if (sh_flags & 0x1u) sec.kind = SectionKind::Data; // SHF_WRITE
                else sec.kind = SectionKind::ReadOnlyData;

                if (static_cast<uint64_t>(sh_offset) + sh_size <= data.size()) {
                    sec.bytes.assign(data.begin() + sh_offset, data.begin() + sh_offset + sh_size);
                    normalize_to_big_endian(sec.bytes, elf_endian);
                }
            }
            out_binary.sections.push_back(std::move(sec));
        }
    } else {
        // Fallback to PT_LOAD program headers
        uint32_t e_phoff = rd32(28);
        uint16_t e_phentsize = rd16(42);
        uint16_t e_phnum = rd16(44);
        for (uint16_t i = 0; i < e_phnum; ++i) {
            size_t ph = static_cast<size_t>(e_phoff) + static_cast<size_t>(i) * e_phentsize;
            if (ph + 32 > data.size()) break;
            uint32_t p_type = rd32(ph + 0);
            if (p_type != 1) continue; // PT_LOAD
            uint32_t p_offset = rd32(ph + 4);
            uint32_t p_vaddr = rd32(ph + 8);
            uint32_t p_filesz = rd32(ph + 16);
            uint32_t p_memsz = rd32(ph + 20);
            uint32_t p_flags = rd32(ph + 24);
            if (p_filesz > 0 && static_cast<uint64_t>(p_offset) + p_filesz <= data.size()) {
                MemorySection sec;
                sec.name = (p_flags & 1u) ? ".text_ph" + std::to_string(i) : ".data_ph" + std::to_string(i);
                sec.kind = (p_flags & 1u) ? SectionKind::Code : SectionKind::Data;
                sec.virtual_addr = p_vaddr;
                sec.file_offset = p_offset;
                sec.size = p_filesz;
                sec.bytes.assign(data.begin() + p_offset, data.begin() + p_offset + p_filesz);
                normalize_to_big_endian(sec.bytes, elf_endian);
                out_binary.sections.push_back(std::move(sec));
            }
            if (p_memsz > p_filesz) {
                MemorySection bss;
                bss.name = ".bss_ph" + std::to_string(i);
                bss.kind = SectionKind::Bss;
                bss.virtual_addr = p_vaddr + p_filesz;
                bss.size = p_memsz - p_filesz;
                out_binary.sections.push_back(std::move(bss));
            }
        }
    }

    if (out_binary.sections.empty()) {
        out_error = "ELF32 contained no loadable sections: " + path;
        return false;
    }

    if (log) {
        std::ostringstream oss;
        oss << "[Scanner] Loaded ELF32 PPC: " << path
            << " | Entry=0x" << std::hex << out_binary.entry_point
            << " | Sections=" << std::dec << out_binary.sections.size()
            << " | Symbols=" << out_binary.symbols.size();
        log(oss.str());
    }
    return true;
}

bool DumpScanner::load_rel_file(const std::string& path,
                                uint32_t load_addr,
                                LoadedBinary& out_binary,
                                std::string& out_error,
                                const LogCallback& log) {
    std::vector<uint8_t> data;
    if (!read_file_bytes(path, data) || data.size() < 0x40) {
        out_error = "Failed to read REL module: " + path;
        return false;
    }

    uint32_t num_sec = read_be32(data.data() + 0x0C);
    uint32_t sec_info_off = read_be32(data.data() + 0x10);
    uint32_t bss_size = read_be32(data.data() + 0x20);
    uint8_t prolog_sec = data[0x2C];
    uint32_t prolog_off = read_be32(data.data() + 0x30);

    if (num_sec == 0 || num_sec > 64 || sec_info_off + num_sec * 8 > data.size()) {
        out_error = "Invalid REL section table: " + path;
        return false;
    }

    out_binary.format = DumpFormat::RelModule;
    out_binary.detected_endianness = Endianness::BigEndian;
    out_binary.primary_file_path = path;
    out_binary.sections.clear();

    uint32_t cur_addr = load_addr;
    for (uint32_t i = 0; i < num_sec; ++i) {
        uint32_t raw_off = read_be32(data.data() + sec_info_off + i * 8);
        uint32_t sec_sz = read_be32(data.data() + sec_info_off + i * 8 + 4);
        bool exec = (raw_off & 1u) != 0;
        uint32_t off = raw_off & ~1u;
        if (sec_sz == 0) continue;

        MemorySection sec;
        sec.name = (exec ? ".rel_text" : ".rel_data") + std::to_string(i);
        sec.kind = (off == 0) ? SectionKind::Bss : (exec ? SectionKind::Code : SectionKind::Data);
        sec.virtual_addr = cur_addr;
        sec.file_offset = off;
        sec.size = sec_sz;
        if (off != 0 && static_cast<uint64_t>(off) + sec_sz <= data.size()) {
            sec.bytes.assign(data.begin() + off, data.begin() + off + sec_sz);
        }
        if (i == prolog_sec) {
            out_binary.entry_point = cur_addr + prolog_off;
        }
        out_binary.sections.push_back(std::move(sec));
        cur_addr = (cur_addr + sec_sz + 0x1Fu) & ~0x1Fu;
    }

    if (bss_size > 0) {
        MemorySection bss;
        bss.name = ".rel_bss";
        bss.kind = SectionKind::Bss;
        bss.virtual_addr = cur_addr;
        bss.size = bss_size;
        out_binary.bss_addr = cur_addr;
        out_binary.bss_size = bss_size;
        out_binary.sections.push_back(std::move(bss));
    }

    if (out_binary.entry_point == 0 && !out_binary.sections.empty()) {
        out_binary.entry_point = out_binary.sections[0].virtual_addr;
    }

    if (log) {
        std::ostringstream oss;
        oss << "[Scanner] Loaded REL module: " << path
            << " | Prolog=0x" << std::hex << out_binary.entry_point
            << " | Sections=" << std::dec << out_binary.sections.size();
        log(oss.str());
    }
    return true;
}

bool DumpScanner::load_iso_or_wbfs(const std::string& path,
                                   LoadedBinary& out_binary,
                                   std::string& out_error,
                                   const LogCallback& log) {
    std::ifstream ifs(utf8_path(path), std::ios::binary | std::ios::ate);
    if (!ifs) {
        out_error = "Failed to open disc image: " + path;
        return false;
    }
    uint64_t file_size = static_cast<uint64_t>(ifs.tellg());
    if (file_size < 0x1000) {
        out_error = "Disc image too small: " + path;
        return false;
    }

    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> hdr(0x500);
    ifs.read(reinterpret_cast<char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));

    uint64_t disc_base = 0;
    if (hdr[0] == 'W' && hdr[1] == 'B' && hdr[2] == 'F' && hdr[3] == 'S') {
        out_binary.format = DumpFormat::WbfsDisc;
        uint8_t hd_sec_sz_s = hdr[8];
        uint8_t wbfs_sec_sz_s = hdr[9];
        uint64_t hd_sec_sz = 1ULL << hd_sec_sz_s;
        uint64_t wbfs_sec_sz = 1ULL << wbfs_sec_sz_s;
        if (log) {
            log("[Scanner] Detected WBFS container (hd_sector=" + std::to_string(hd_sec_sz) +
                ", wbfs_sector=" + std::to_string(wbfs_sec_sz) + ")");
        }
        // Standard WBFS disc info starts at hd_sec_sz, LBA table after 0x100 bytes
        if (file_size >= hd_sec_sz + 0x200) {
            ifs.seekg(static_cast<std::streamoff>(hd_sec_sz), std::ios::beg);
            std::vector<uint8_t> dinfo(0x200);
            ifs.read(reinterpret_cast<char*>(dinfo.data()), 0x200);
            uint16_t first_block = read_be16(dinfo.data() + 0x100);
            disc_base = static_cast<uint64_t>(first_block) * wbfs_sec_sz;
            if (disc_base + 0x500 <= file_size) {
                ifs.seekg(static_cast<std::streamoff>(disc_base), std::ios::beg);
                ifs.read(reinterpret_cast<char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
            }
        }
    } else {
        out_binary.format = DumpFormat::WiiOrGcIso;
    }

    uint32_t wii_magic = read_be32(hdr.data() + 0x18);
    uint32_t gc_magic = read_be32(hdr.data() + 0x1C);
    if (wii_magic != 0x5D1C9EA3u && gc_magic != 0xC2339F3Du) {
        out_error = "File does not contain valid Wii/GC disc magic: " + path;
        return false;
    }

    out_binary.game_id.assign(reinterpret_cast<const char*>(hdr.data()), 6);
    out_binary.game_title.assign(reinterpret_cast<const char*>(hdr.data() + 0x20),
                                 strnlen(reinterpret_cast<const char*>(hdr.data() + 0x20), 64));

    // Check if an unencrypted DOL offset is present at 0x420 (GameCube / decrypted disc image)
    uint32_t dol_off = read_be32(hdr.data() + 0x420);
    if (dol_off >= 0x10000u && disc_base + dol_off + 0x100 <= file_size) {
        std::vector<uint8_t> dol_hdr(0x100);
        ifs.seekg(static_cast<std::streamoff>(disc_base + dol_off), std::ios::beg);
        ifs.read(reinterpret_cast<char*>(dol_hdr.data()), 0x100);
        uint32_t max_end = 0x100;
        for (int i = 0; i < 7; ++i) {
            uint32_t o = read_be32(dol_hdr.data() + i * 4);
            uint32_t s = read_be32(dol_hdr.data() + 0x90 + i * 4);
            if (s > 0) max_end = std::max(max_end, o + s);
        }
        for (int i = 0; i < 11; ++i) {
            uint32_t o = read_be32(dol_hdr.data() + 0x1C + i * 4);
            uint32_t s = read_be32(dol_hdr.data() + 0xAC + i * 4);
            if (s > 0) max_end = std::max(max_end, o + s);
        }
        if (max_end <= 32u * 1024u * 1024u && disc_base + dol_off + max_end <= file_size) {
            std::vector<uint8_t> dol_bytes(max_end);
            ifs.seekg(static_cast<std::streamoff>(disc_base + dol_off), std::ios::beg);
            ifs.read(reinterpret_cast<char*>(dol_bytes.data()), static_cast<std::streamsize>(max_end));
            if (is_valid_dol_header(dol_bytes)) {
                return load_dol_bytes(dol_bytes, path, out_binary, out_error, log);
            }
        }
    }

    out_error = "Wii disc image '" + out_binary.game_title + "' (" + out_binary.game_id +
                ") appears encrypted. Extract the DATA partition (e.g., via wit/Dolphin) to expose DATA/sys/main.dol.";
    return false;
}

bool DumpScanner::load_raw_binary(const std::string& path,
                                  Endianness endian_override,
                                  uint32_t base_addr,
                                  LoadedBinary& out_binary,
                                  std::string& out_error,
                                  const LogCallback& log) {
    std::vector<uint8_t> data;
    if (!read_file_bytes(path, data) || data.empty()) {
        out_error = "Failed to open raw binary or file is empty: " + path;
        return false;
    }

    // Check if it's secretly a DOL or ELF
    if (data.size() >= 52 && data[0] == 0x7F && data[1] == 'E' && data[2] == 'L' && data[3] == 'F') {
        return load_elf32_file(path, endian_override, out_binary, out_error, log);
    }
    if (is_valid_dol_header(data)) {
        return load_dol_bytes(data, path, out_binary, out_error, log);
    }

    Endianness detected = (endian_override == Endianness::Auto) ? detect_ppc_endianness(data) : endian_override;
    normalize_to_big_endian(data, detected);

    out_binary.format = DumpFormat::RawPowerPCBinary;
    out_binary.detected_endianness = detected;
    out_binary.primary_file_path = path;
    out_binary.entry_point = base_addr;
    out_binary.sections.clear();

    // Heuristic separation of executable code vs trailing non-code data blocks:
    // Scan 4-byte aligned words; if a contiguous trailing block > 1KB consists purely of zeros or ASCII text, split as DATA.
    size_t code_end = data.size();
    size_t trailing_zero = 0;
    for (size_t i = data.size(); i >= 4; i -= 4) {
        uint32_t w = read_be32(data.data() + i - 4);
        if (w == 0) trailing_zero += 4;
        else break;
    }
    if (trailing_zero >= 256 && trailing_zero < data.size()) {
        code_end = data.size() - trailing_zero;
    }

    MemorySection code_sec;
    code_sec.name = ".raw_text";
    code_sec.kind = SectionKind::Code;
    code_sec.virtual_addr = base_addr;
    code_sec.file_offset = 0;
    code_sec.size = static_cast<uint32_t>(code_end);
    code_sec.bytes.assign(data.begin(), data.begin() + code_end);
    out_binary.sections.push_back(std::move(code_sec));

    if (code_end < data.size()) {
        MemorySection data_sec;
        data_sec.name = ".raw_data";
        data_sec.kind = SectionKind::Data;
        data_sec.virtual_addr = base_addr + static_cast<uint32_t>(code_end);
        data_sec.file_offset = static_cast<uint32_t>(code_end);
        data_sec.size = static_cast<uint32_t>(data.size() - code_end);
        data_sec.bytes.assign(data.begin() + code_end, data.end());
        out_binary.sections.push_back(std::move(data_sec));
    }

    if (log) {
        std::ostringstream oss;
        oss << "[Scanner] Loaded raw PPC binary: " << path
            << " | Endianness=" << to_string(detected)
            << " | Base=0x" << std::hex << base_addr
            << " | CodeSize=0x" << code_end;
        log(oss.str());
    }
    return true;
}

size_t DumpScanner::load_symbol_map(const std::string& path,
                                    LoadedBinary& out_binary,
                                    const LogCallback& log) {
    std::ifstream ifs(utf8_path(path));
    if (!ifs) return 0;

    size_t loaded = 0;
    std::string line;
    std::string current_section;
    // Dolphin map line: "  80006124 000000c0 80006124  0 __start (entry of ...)"
    // Or simpler: "80006124 000000c0 80006124  4 func_name"
    // Or nm-style: "80006124 T __start" or "0x80006124 0x100 __start"
    std::regex dolphin_re(R"(^\s*([0-9A-Fa-f]{8})\s+([0-9A-Fa-f]{8})\s+([0-9A-Fa-f]{8})(?:\s+\d+)?\s+(\S+))");
    std::regex simple_re(R"(^\s*(?:0x)?([0-9A-Fa-f]{8})\s+(?:(?:0x)?([0-9A-Fa-f]+)\s+|[TtWw]\s+)?([A-Za-z_.$@?][A-Za-z0-9_.$@?:<>]*))");

    while (std::getline(ifs, line)) {
        if (line.empty()) continue;
        if (line.find("section layout") != std::string::npos) {
            std::istringstream iss(line);
            iss >> current_section;
            continue;
        }
        std::smatch m;
        SymbolInfo sym;
        if (std::regex_search(line, m, dolphin_re)) {
            sym.size = static_cast<uint32_t>(std::stoul(m[2].str(), nullptr, 16));
            sym.addr = static_cast<uint32_t>(std::stoul(m[3].str(), nullptr, 16));
            sym.name = m[4].str();
            sym.section = current_section;
            sym.is_function = (current_section.empty() || current_section.find("text") != std::string::npos ||
                               current_section.find("init") != std::string::npos);
        } else if (std::regex_search(line, m, simple_re)) {
            sym.addr = static_cast<uint32_t>(std::stoul(m[1].str(), nullptr, 16));
            if (m[2].matched && !m[2].str().empty()) {
                sym.size = static_cast<uint32_t>(std::stoul(m[2].str(), nullptr, 16));
            }
            sym.name = m[3].str();
            sym.section = current_section;
            sym.is_function = true;
        } else {
            continue;
        }

        if (sym.addr < 0x80000000u) continue;
        if (sym.name == ".text" || sym.name == ".data" || sym.name == ".rodata" || sym.name == ".bss") continue;
        out_binary.symbol_by_addr[sym.addr] = sym;
        out_binary.symbols.push_back(std::move(sym));
        ++loaded;
    }

    if (log && loaded > 0) {
        log("[Scanner] Loaded " + std::to_string(loaded) + " symbols from " + path);
    }
    return loaded;
}

bool DumpScanner::scan_directory(const ScanOptions& opts,
                                 LoadedBinary& out_binary,
                                 std::string& out_error,
                                 const LogCallback& log) {
    std::error_code ec;
    fs::path input_path = utf8_path(opts.input_dir);
    if (!fs::exists(input_path, ec)) {
        out_error = "Input path does not exist: " + opts.input_dir;
        return false;
    }

    out_binary = LoadedBinary{};
    out_binary.root_dir = opts.input_dir;

    // Allow passing a single executable file directly too
    if (fs::is_regular_file(input_path, ec)) {
        std::string input_utf8 = path_to_utf8(input_path);
        std::string ext = to_lower_str(path_to_utf8(input_path.extension()));
        bool ok = false;
        if (ext == ".dol") ok = load_dol_file(input_utf8, out_binary, out_error, log);
        else if (ext == ".elf") ok = load_elf32_file(input_utf8, opts.endianness_override, out_binary, out_error, log);
        else if (ext == ".rel") ok = load_rel_file(input_utf8, opts.raw_base_address, out_binary, out_error, log);
        else if (ext == ".iso" || ext == ".gcm" || ext == ".wbfs") ok = load_iso_or_wbfs(input_utf8, out_binary, out_error, log);
        else ok = load_raw_binary(input_utf8, opts.endianness_override, opts.raw_base_address, out_binary, out_error, log);

        if (ok && !opts.symbol_map_path.empty()) {
            load_symbol_map(opts.symbol_map_path, out_binary, log);
        }
        return ok;
    }

    if (log) {
        log("[Scanner] Scanning directory: " + opts.input_dir);
    }

    // Detect extracted Wii partition layouts (root -> DATA/sys/main.dol or DATA -> sys/main.dol)
    fs::path data_root;
    if (fs::exists(input_path / "DATA" / "sys" / "main.dol", ec)) {
        data_root = input_path / "DATA";
    } else if (fs::exists(input_path / "sys" / "main.dol", ec)) {
        data_root = input_path;
    }

    if (!data_root.empty()) {
        out_binary.format = DumpFormat::ExtractedWiiDisc;
        if (fs::exists(data_root / "sys" / "boot.bin", ec)) {
            parse_boot_bin(path_to_utf8(data_root / "sys" / "boot.bin"), out_binary, log);
        }
        if (fs::exists(data_root / "sys" / "bi2.bin", ec)) {
            out_binary.bi2_bin_path = path_to_utf8(data_root / "sys" / "bi2.bin");
        }
        if (fs::exists(data_root / "sys" / "fst.bin", ec)) {
            out_binary.fst_path = path_to_utf8(data_root / "sys" / "fst.bin");
        }
        if (fs::exists(data_root / "sys" / "apploader.img", ec)) {
            out_binary.apploader_path = path_to_utf8(data_root / "sys" / "apploader.img");
        }
        if (fs::exists(data_root / "files", ec)) {
            out_binary.data_files_dir = path_to_utf8(data_root / "files");
        }
    }

    // Walk directory tree cleanly, skipping build/source artifacts
    std::vector<DiscoveredModule> candidates;
    for (fs::recursive_directory_iterator it(input_path, fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) continue;
        const auto& p = it->path();
        std::string p_utf8 = path_to_utf8(p);
        std::string fname = path_to_utf8(p.filename());
        if (it->is_directory(ec)) {
            if (is_ignored_dir(fname)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!it->is_regular_file(ec)) continue;

        uint64_t fsz = it->file_size(ec);
        std::string ext = to_lower_str(path_to_utf8(p.extension()));
        std::string rel = path_to_utf8(fs::relative(p, input_path, ec));
        bool in_update = (rel.rfind("UPDATE/", 0) == 0 || rel.rfind("UPDATE\\", 0) == 0);

        if (ext == ".map" || ext == ".sym") {
            out_binary.symbol_map_files.push_back(p_utf8);
            continue;
        }

        if (ext == ".dol") {
            DiscoveredModule m{p_utf8, DumpFormat::DolExecutable, false, fsz};
            candidates.push_back(std::move(m));
        } else if (ext == ".elf") {
            candidates.push_back({p_utf8, DumpFormat::Elf32PowerPC, false, fsz});
        } else if (ext == ".rel") {
            candidates.push_back({p_utf8, DumpFormat::RelModule, false, fsz});
        } else if (ext == ".iso" || ext == ".gcm") {
            candidates.push_back({p_utf8, DumpFormat::WiiOrGcIso, false, fsz});
        } else if (ext == ".wbfs") {
            candidates.push_back({p_utf8, DumpFormat::WbfsDisc, false, fsz});
        } else if ((ext == ".bin" || ext == ".rom" || ext == ".z64") && !in_update) {
            // Check if .bin is inside DATA/files/ (asset) vs root executable candidate
            bool is_sys_meta = (fname == "boot.bin" || fname == "bi2.bin" || fname == "fst.bin" ||
                                fname == "ticket.bin" || fname == "tmd.bin" || fname == "cert.bin" ||
                                fname == "h3.bin" || fname == "header.bin" || fname == "region.bin");
            bool inside_files = (rel.find("/files/") != std::string::npos || rel.find("\\files\\") != std::string::npos);
            if (!is_sys_meta && !inside_files) {
                candidates.push_back({p_utf8, DumpFormat::RawPowerPCBinary, false, fsz});
            } else {
                AssetFileInfo a{rel, p_utf8, fsz, categorize_asset(ext)};
                out_binary.total_asset_bytes += fsz;
                out_binary.assets.push_back(std::move(a));
            }
        } else {
            AssetFileInfo a{rel, p_utf8, fsz, categorize_asset(ext)};
            out_binary.total_asset_bytes += fsz;
            out_binary.assets.push_back(std::move(a));
        }
    }

    if (candidates.empty()) {
        out_error = "No Wii executable or binary dump (.dol, .elf, .iso, .wbfs, .rel, .bin, .rom) found in " + opts.input_dir;
        return false;
    }

    auto rank_candidate = [&](const DiscoveredModule& m) -> int {
        int score = 0;
        if (m.path.find("UPDATE/") != std::string::npos || m.path.find("UPDATE\\") != std::string::npos) score -= 500;
        if (m.path.find("DATA/sys/main.dol") != std::string::npos || m.path.find("sys/main.dol") != std::string::npos) score += 1000;
        switch (m.format) {
            case DumpFormat::DolExecutable: score += 400; break;
            case DumpFormat::Elf32PowerPC: score += 350; break;
            case DumpFormat::WiiOrGcIso:
            case DumpFormat::WbfsDisc: score += 300; break;
            case DumpFormat::RelModule: score += 200; break;
            case DumpFormat::RawPowerPCBinary: score += 100; break;
            default: break;
        }
        return score;
    };

    std::sort(candidates.begin(), candidates.end(), [&](const DiscoveredModule& a, const DiscoveredModule& b) {
        return rank_candidate(a) > rank_candidate(b);
    });
    candidates[0].is_primary = true;
    out_binary.discovered_modules = candidates;

    const auto& primary = candidates[0];
    bool loaded_ok = false;
    if (primary.format == DumpFormat::DolExecutable) {
        loaded_ok = load_dol_file(primary.path, out_binary, out_error, log);
    } else if (primary.format == DumpFormat::Elf32PowerPC) {
        loaded_ok = load_elf32_file(primary.path, opts.endianness_override, out_binary, out_error, log);
    } else if (primary.format == DumpFormat::RelModule) {
        loaded_ok = load_rel_file(primary.path, opts.raw_base_address, out_binary, out_error, log);
    } else if (primary.format == DumpFormat::WiiOrGcIso || primary.format == DumpFormat::WbfsDisc) {
        loaded_ok = load_iso_or_wbfs(primary.path, out_binary, out_error, log);
    } else {
        loaded_ok = load_raw_binary(primary.path, opts.endianness_override, opts.raw_base_address, out_binary, out_error, log);
    }

    if (!loaded_ok) return false;

    if (!opts.symbol_map_path.empty()) {
        load_symbol_map(opts.symbol_map_path, out_binary, log);
    } else {
        for (const auto& map_path : out_binary.symbol_map_files) {
            load_symbol_map(map_path, out_binary, log);
        }
    }

    if (log) {
        std::ostringstream oss;
        oss << "[Scanner] Scan complete: " << out_binary.discovered_modules.size() << " executable module(s), "
            << out_binary.assets.size() << " asset file(s) ("
            << (out_binary.total_asset_bytes / (1024.0 * 1024.0)) << " MiB), "
            << out_binary.symbols.size() << " symbol(s)";
        log(oss.str());
    }
    return true;
}

} // namespace recomp
