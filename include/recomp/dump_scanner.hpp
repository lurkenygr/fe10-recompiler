#pragma once

#include "recomp/types.hpp"
#include <string>
#include <vector>

namespace recomp {

struct ScanOptions {
    std::string input_dir;
    std::string symbol_map_path; // optional explicit .map/.sym path
    Endianness endianness_override = Endianness::Auto;
    uint32_t raw_base_address = 0x80004000u; // fallback base if raw .bin/.rom lacks header
};

class DumpScanner {
public:
    static bool scan_directory(const ScanOptions& opts,
                               LoadedBinary& out_binary,
                               std::string& out_error,
                               const LogCallback& log = {});

    static bool load_dol_file(const std::string& path,
                              LoadedBinary& out_binary,
                              std::string& out_error,
                              const LogCallback& log = {});

    static bool load_elf32_file(const std::string& path,
                                Endianness endian_override,
                                LoadedBinary& out_binary,
                                std::string& out_error,
                                const LogCallback& log = {});

    static bool load_rel_file(const std::string& path,
                              uint32_t load_addr,
                              LoadedBinary& out_binary,
                              std::string& out_error,
                              const LogCallback& log = {});

    static bool load_iso_or_wbfs(const std::string& path,
                                 LoadedBinary& out_binary,
                                 std::string& out_error,
                                 const LogCallback& log = {});

    static bool load_raw_binary(const std::string& path,
                                Endianness endian_override,
                                uint32_t base_addr,
                                LoadedBinary& out_binary,
                                std::string& out_error,
                                const LogCallback& log = {});

    static size_t load_symbol_map(const std::string& path,
                                  LoadedBinary& out_binary,
                                  const LogCallback& log = {});

    static Endianness detect_ppc_endianness(const std::vector<uint8_t>& data);
};

} // namespace recomp
