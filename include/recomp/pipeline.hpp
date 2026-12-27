#pragma once

#include "recomp/types.hpp"
#include "recomp/dump_scanner.hpp"
#include "recomp/cfg_builder.hpp"
#include "recomp/lifter.hpp"

#include <string>

namespace recomp {

struct PipelineConfig {
    ScanOptions scan;
    CfgOptions cfg;
    LiftOptions lift;
    bool use_cmake_build = false; // false = fast parallel make with CC/OPT; true = cmake + make
    int parallel_jobs = 0;        // 0 = auto nproc
    bool package_standalone = true;
    bool force_copy_assets = false;
    uint64_t copy_assets_limit_bytes = 128ULL * 1024ULL * 1024ULL;
};

struct AnalysisSummary {
    LoadedBinary binary;
    ProgramCFG cfg;
};

class RecompilerPipeline {
public:
    static bool analyze(const PipelineConfig& config,
                        AnalysisSummary& out_summary,
                        std::string& out_error,
                        const LogCallback& log = {},
                        const ProgressCallback& progress = {});

    static bool generate_c(const PipelineConfig& config,
                           const AnalysisSummary& summary,
                           LiftResult& out_lift,
                           std::string& out_error,
                           const LogCallback& log = {},
                           const ProgressCallback& progress = {});

    static bool compile_native(const PipelineConfig& config,
                               const std::string& output_dir,
                               const std::string& target_binary_name,
                               std::string& out_binary_path,
                               std::string& out_error,
                               const LogCallback& log = {},
                               const ProgressCallback& progress = {});

    static bool package_standalone(const PipelineConfig& config,
                                   const LoadedBinary* binary,
                                   const std::string& output_dir,
                                   const std::string& binary_path,
                                   std::string& out_error,
                                   const LogCallback& log = {});

    static std::string summary_to_json(const AnalysisSummary& summary);
};

} // namespace recomp
