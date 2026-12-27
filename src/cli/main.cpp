#include "recomp/pipeline.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

void print_usage() {
    std::cout <<
#ifdef _WIN32
        "Wii Static Recompiler CLI — Windows Edition (PowerPC 750CL -> C -> Native Windows x86_64)\n"
#else
        "Wii Static Recompiler CLI — Linux Edition (PowerPC 750CL -> C -> Native Linux x86_64)\n"
#endif
        "Usage:\n"
        "  wii_recomp <command> [options]\n\n"
        "Commands:\n"
        "  analyze     Scan input dump, detect headers/endianness, recover CFG\n"
        "  generate    Analyze dump and emit modular C sources, runtime, CMakeLists & Makefile\n"
        "  compile     Compile generated C project in --output to native binary\n"
        "  build-all   Run analyze -> generate -> compile end-to-end\n\n"
        "Options:\n"
        "  --input <path>        Input game dump directory or file\n"
        "  --output <path>       Output directory for C sources & native binary\n"
        "  --map <path>          Optional symbol map file (.map/.sym)\n"
        "  --endian <mode>       auto | big | little | bs16 (default: auto)\n"
        "  --cc <compiler>       gcc | clang (default: gcc)\n"
        "  --opt <flag>          -O0 | -O1 | -O2 | -O3 (default: -O2)\n"
        "  --mod-size <N>        Functions per C module (default: 128; 1 = per-function)\n"
        "  --target-name <name>  Output binary base name (default: recompiled_wii_app)\n"
        "  --platform <target>   linux | windows | both (default: linux)\n"
        "  --win-sdl2-dir <path> Path to MinGW-w64 SDL2 prefix (for Windows .exe build)\n"
        "  --runtime-dir <path>  Override runtime directory path\n"
        "  --json-out <path>     Write JSON analysis summary to path\n"
        "  --cmake               Build via CMake instead of direct parallel Makefile\n"
        "  --jobs <N>            Parallel compiler jobs (default: auto)\n"
        "  --copy-assets         Always copy files/ data directory instead of linking large dumps\n"
        "  --no-prologue-scan    Disable unreferenced prologue gap scan\n"
        "  --no-comments         Omit disassembly comments in generated C\n";
}

recomp::Endianness parse_endian(const std::string& s) {
    if (s == "big" || s == "be") return recomp::Endianness::BigEndian;
    if (s == "little" || s == "le") return recomp::Endianness::LittleEndian;
    if (s == "bs16" || s == "byteswap16") return recomp::Endianness::ByteSwapped16;
    return recomp::Endianness::Auto;
}

std::string resolve_runtime_dir(const char* argv0, const std::string& explicit_dir) {
    std::error_code ec;
    if (!explicit_dir.empty() && fs::exists(explicit_dir, ec)) return explicit_dir;
    if (const char* appdir = std::getenv("APPDIR")) {
        fs::path ap(appdir);
        fs::path share_rt = ap / "usr" / "share" / "wii_recomp" / "runtime";
        if (fs::exists(share_rt, ec)) return share_rt.string();
        fs::path bin_rt = ap / "usr" / "bin" / "runtime";
        if (fs::exists(bin_rt, ec)) return bin_rt.string();
    }
    if (argv0) {
        fs::path exe = fs::weakly_canonical(argv0, ec);
        if (!exe.empty()) {
            fs::path p1 = exe.parent_path() / "runtime";
            if (fs::exists(p1, ec)) return p1.string();
            fs::path p2 = exe.parent_path().parent_path() / "share" / "wii_recomp" / "runtime";
            if (fs::exists(p2, ec)) return p2.string();
            fs::path p3 = exe.parent_path().parent_path() / "runtime";
            if (fs::exists(p3, ec)) return p3.string();
        }
    }
#ifdef WII_RECOMP_RUNTIME_DIR
    if (fs::exists(WII_RECOMP_RUNTIME_DIR, ec)) return WII_RECOMP_RUNTIME_DIR;
#endif
    return "runtime";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    std::string cmd = argv[1];
    if (cmd == "-h" || cmd == "--help") {
        print_usage();
        return 0;
    }

    recomp::PipelineConfig cfg;
    std::string json_out;
    std::string runtime_override;

    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        auto next = [&](std::string& dst) -> bool {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for option: " << arg << std::endl;
                return false;
            }
            dst = argv[++i];
            return true;
        };

        if (arg == "--input") {
            if (!next(cfg.scan.input_dir)) return 1;
        } else if (arg == "--output") {
            if (!next(cfg.lift.output_dir)) return 1;
        } else if (arg == "--map") {
            if (!next(cfg.scan.symbol_map_path)) return 1;
        } else if (arg == "--endian") {
            std::string val;
            if (!next(val)) return 1;
            cfg.scan.endianness_override = parse_endian(val);
        } else if (arg == "--cc") {
            if (!next(cfg.lift.compiler)) return 1;
        } else if (arg == "--opt") {
            if (!next(cfg.lift.opt_level)) return 1;
        } else if (arg == "--mod-size") {
            std::string val;
            if (!next(val)) return 1;
            cfg.lift.functions_per_module = static_cast<uint32_t>(std::stoul(val));
        } else if (arg == "--target-name") {
            if (!next(cfg.lift.target_binary_name)) return 1;
        } else if (arg == "--platform") {
            std::string val;
            if (!next(val)) return 1;
            if (val == "windows" || val == "win" || val == "exe") cfg.lift.target_platform = recomp::TargetPlatform::Windows;
            else if (val == "both" || val == "all") cfg.lift.target_platform = recomp::TargetPlatform::Both;
            else cfg.lift.target_platform = recomp::TargetPlatform::Linux;
        } else if (arg == "--win-sdl2-dir") {
            if (!next(cfg.lift.win_sdl2_dir)) return 1;
        } else if (arg == "--runtime-dir") {
            if (!next(runtime_override)) return 1;
        } else if (arg == "--json-out") {
            if (!next(json_out)) return 1;
        } else if (arg == "--jobs") {
            std::string val;
            if (!next(val)) return 1;
            cfg.parallel_jobs = std::stoi(val);
        } else if (arg == "--cmake") {
            cfg.use_cmake_build = true;
        } else if (arg == "--copy-assets") {
            cfg.force_copy_assets = true;
        } else if (arg == "--no-prologue-scan") {
            cfg.cfg.enable_prologue_scan = false;
        } else if (arg == "--no-comments") {
            cfg.lift.emit_disassembly_comments = false;
        } else {
            std::cerr << "Unknown option: " << arg << std::endl;
            return 1;
        }
    }

    cfg.lift.runtime_source_dir = resolve_runtime_dir(argv[0], runtime_override);

    auto log_cb = [](const std::string& msg) {
        std::cout << msg << std::endl;
    };
    auto make_progress_cb = [](int base_pct, int span_pct) {
        return [base_pct, span_pct](int pct, const std::string& stage) {
            int overall = base_pct + (pct * span_pct) / 100;
            std::cout << "[PROGRESS " << overall << "%] " << stage << std::endl;
        };
    };

    std::string err;

    if (cmd == "analyze") {
        if (cfg.scan.input_dir.empty()) {
            std::cerr << "Error: --input is required for analyze" << std::endl;
            return 1;
        }
        recomp::AnalysisSummary summary;
        if (!recomp::RecompilerPipeline::analyze(cfg, summary, err, log_cb, make_progress_cb(0, 100))) {
            std::cerr << "[Error] " << err << std::endl;
            return 1;
        }
        std::string json = recomp::RecompilerPipeline::summary_to_json(summary);
        if (!json_out.empty()) {
            std::ofstream ofs(json_out);
            ofs << json;
        } else if (!cfg.lift.output_dir.empty()) {
            std::error_code ec;
            fs::create_directories(cfg.lift.output_dir, ec);
            std::ofstream ofs(fs::path(cfg.lift.output_dir) / "analysis_summary.json");
            ofs << json;
        }
        return 0;
    }

    if (cmd == "generate") {
        if (cfg.scan.input_dir.empty() || cfg.lift.output_dir.empty()) {
            std::cerr << "Error: --input and --output are required for generate" << std::endl;
            return 1;
        }
        recomp::AnalysisSummary summary;
        if (!recomp::RecompilerPipeline::analyze(cfg, summary, err, log_cb, make_progress_cb(0, 50))) {
            std::cerr << "[Error] " << err << std::endl;
            return 1;
        }
        {
            std::error_code ec;
            fs::create_directories(cfg.lift.output_dir, ec);
            std::ofstream ofs(fs::path(cfg.lift.output_dir) / "analysis_summary.json");
            ofs << recomp::RecompilerPipeline::summary_to_json(summary);
        }
        recomp::LiftResult lift_res;
        if (!recomp::RecompilerPipeline::generate_c(cfg, summary, lift_res, err, log_cb, make_progress_cb(50, 50))) {
            std::cerr << "[Error] " << err << std::endl;
            return 1;
        }
        return 0;
    }

    if (cmd == "compile") {
        if (cfg.lift.output_dir.empty()) {
            std::cerr << "Error: --output is required for compile" << std::endl;
            return 1;
        }
        std::string bin_path;
        if (!recomp::RecompilerPipeline::compile_native(cfg, cfg.lift.output_dir,
                                                        cfg.lift.target_binary_name, bin_path, err,
                                                        log_cb, make_progress_cb(0, 100))) {
            std::cerr << "[Error] " << err << std::endl;
            return 1;
        }
        return 0;
    }

    if (cmd == "build-all") {
        if (cfg.scan.input_dir.empty() || cfg.lift.output_dir.empty()) {
            std::cerr << "Error: --input and --output are required for build-all" << std::endl;
            return 1;
        }
        recomp::AnalysisSummary summary;
        if (!recomp::RecompilerPipeline::analyze(cfg, summary, err, log_cb, make_progress_cb(0, 35))) {
            std::cerr << "[Error] " << err << std::endl;
            return 1;
        }
        {
            std::error_code ec;
            fs::create_directories(cfg.lift.output_dir, ec);
            std::ofstream ofs(fs::path(cfg.lift.output_dir) / "analysis_summary.json");
            ofs << recomp::RecompilerPipeline::summary_to_json(summary);
        }
        recomp::LiftResult lift_res;
        if (!recomp::RecompilerPipeline::generate_c(cfg, summary, lift_res, err, log_cb, make_progress_cb(35, 35))) {
            std::cerr << "[Error] " << err << std::endl;
            return 1;
        }
        std::string bin_path;
        if (!recomp::RecompilerPipeline::compile_native(cfg, cfg.lift.output_dir,
                                                        cfg.lift.target_binary_name, bin_path, err,
                                                        log_cb, make_progress_cb(70, 30))) {
            std::cerr << "[Error] " << err << std::endl;
            return 1;
        }
        return 0;
    }

    std::cerr << "Unknown command: " << cmd << std::endl;
    print_usage();
    return 1;
}
