#pragma once

#include "recomp/types.hpp"
#include "recomp/cfg_builder.hpp"
#include <string>
#include <vector>

namespace recomp {

enum class TargetPlatform {
    Linux,
    Windows,
    Both
};

struct LiftOptions {
    std::string output_dir;
    std::string runtime_source_dir;
    std::string compiler = "gcc";     // "gcc" or "clang"
    std::string opt_level = "-O2";    // "-O0", "-O1", "-O2", "-O3"
    uint32_t functions_per_module = 128; // auto-adjusted to 1 if total functions <= 24
    bool emit_disassembly_comments = true;
    std::string target_binary_name = "recompiled_wii_app";
#ifdef _WIN32
    TargetPlatform target_platform = TargetPlatform::Windows;
#else
    TargetPlatform target_platform = TargetPlatform::Linux;
#endif
    std::string win_sdl2_dir;
};

struct LiftResult {
    std::string output_dir;
    std::string cmake_path;
    std::string makefile_path;
    std::string binary_path;
    std::vector<std::string> generated_c_files;
    std::vector<std::string> generated_h_files;
    size_t functions_lifted = 0;
    size_t instructions_lifted = 0;
};

class StaticLifter {
public:
    static bool lift_and_emit(const LoadedBinary& binary,
                              const ProgramCFG& cfg,
                              const LiftOptions& opts,
                              LiftResult& out_result,
                              std::string& out_error,
                              const LogCallback& log = {},
                              const ProgressCallback& progress = {});
};

} // namespace recomp
