#include "recomp/pipeline.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;

namespace recomp {

namespace {

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c >= 0x20) out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string shell_quote(const std::string& s) {
#ifdef _WIN32
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
#else
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
#endif
}

int run_streaming_command(const std::string& cmd, const LogCallback& log) {
    if (log) log("[Build] $ " + cmd);
#ifdef _WIN32
    std::wstring full_cmd_w = utf8_path("cmd /c \"" + cmd + " 2>&1\"").wstring();
    FILE* pipe = _wpopen(full_cmd_w.c_str(), L"r");
#else
    std::string full_cmd = cmd + " 2>&1";
    FILE* pipe = popen(full_cmd.c_str(), "r");
#endif
    if (!pipe) return -1;

    char buf[1024];
    while (fgets(buf, sizeof(buf), pipe) != nullptr) {
        std::string line(buf);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
            line.pop_back();
        }
        if (!line.empty() && log) {
            log(line);
        }
    }
#ifdef _WIN32
    int status = _pclose(pipe);
#else
    int status = pclose(pipe);
#endif
    return status;
}

uint64_t compute_dir_bytes(const fs::path& dir, uint64_t stop_after) {
    std::error_code ec;
    uint64_t total = 0;
    for (const auto& entry : fs::recursive_directory_iterator(dir, ec)) {
        if (ec) break;
        if (entry.is_regular_file(ec)) {
            total += entry.file_size(ec);
            if (stop_after > 0 && total > stop_after) {
                return total;
            }
        }
    }
    return total;
}

void copy_file_if_present(const std::string& src_str, const fs::path& dst,
                          const LogCallback& log, const char* label) {
    if (src_str.empty()) return;
    std::error_code ec;
    fs::path src = utf8_path(src_str);
    if (!fs::exists(src, ec) || !fs::is_regular_file(src, ec)) return;
    fs::create_directories(dst.parent_path(), ec);
    fs::path canon_src = fs::weakly_canonical(src, ec);
    fs::path canon_dst = fs::weakly_canonical(dst, ec);
    if (canon_src != canon_dst) {
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        if (!ec && log) {
            log(std::string("[Package] Staged ") + label + " -> " + path_to_utf8(dst));
        }
    }
}

void stage_game_data(const PipelineConfig& config,
                     const LoadedBinary& binary,
                     const fs::path& out_path,
                     const LogCallback& log) {
    std::error_code ec;
    copy_file_if_present(binary.boot_bin_path, out_path / "sys" / "boot.bin", log, "sys/boot.bin");
    copy_file_if_present(binary.bi2_bin_path, out_path / "sys" / "bi2.bin", log, "sys/bi2.bin");
    copy_file_if_present(binary.fst_path, out_path / "sys" / "fst.bin", log, "sys/fst.bin");

    if (binary.data_files_dir.empty()) return;
    fs::path src_files = utf8_path(binary.data_files_dir);
    if (!fs::exists(src_files, ec) || !fs::is_directory(src_files, ec)) return;

    fs::path dst_files = out_path / "files";
    fs::path canon_src = fs::weakly_canonical(src_files, ec);
    uint64_t total_bytes = binary.total_asset_bytes > 0
        ? binary.total_asset_bytes
        : compute_dir_bytes(canon_src, config.copy_assets_limit_bytes + 1);

    if (config.force_copy_assets || total_bytes <= config.copy_assets_limit_bytes) {
        if (fs::is_symlink(dst_files, ec)) {
            fs::remove(dst_files, ec);
        }
        fs::path canon_dst = fs::weakly_canonical(dst_files, ec);
        if (canon_src != canon_dst) {
            fs::create_directories(dst_files, ec);
            fs::copy(canon_src, dst_files,
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            if (!ec && log) {
                log("[Package] Copied game data (" + std::to_string(total_bytes) + " bytes) -> " + path_to_utf8(dst_files));
            } else if (ec && log) {
                log("[Package] Warning copying game data: " + ec.message());
            }
        }
        return;
    }

    if (fs::is_symlink(dst_files, ec)) {
        fs::path cur = fs::read_symlink(dst_files, ec);
        if (cur == canon_src) return;
        fs::remove(dst_files, ec);
    }
    if (!fs::exists(dst_files, ec)) {
        fs::create_directory_symlink(canon_src, dst_files, ec);
#ifdef _WIN32
        if (ec) {
            // Junctions work on Windows without Administrator privileges or Developer Mode.
            ec.clear();
            std::string mk_junc = "mklink /J " + shell_quote(path_to_utf8(dst_files)) + " " + shell_quote(path_to_utf8(canon_src));
            if (run_streaming_command(mk_junc, log) == 0 && fs::exists(dst_files, ec)) {
                if (log) {
                    log("[Package] Linked game data via NTFS junction: " + path_to_utf8(dst_files) + " -> " + path_to_utf8(canon_src));
                }
                return;
            }
            ec.clear();
            fs::create_directories(dst_files, ec);
            fs::copy(canon_src, dst_files,
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            if (!ec && log) {
                log("[Package] Copied game data -> " + path_to_utf8(dst_files));
            }
            return;
        }
#endif
        if (!ec && log) {
            std::ostringstream oss;
            oss << "[Package] Linked large game data (" << std::fixed << std::setprecision(2)
                << (static_cast<double>(total_bytes) / (1024.0 * 1024.0 * 1024.0))
                << " GiB): " << path_to_utf8(dst_files) << " -> " << path_to_utf8(canon_src)
                << " (pass --copy-assets to copy instead)";
            log(oss.str());
        }
    }
}

void bundle_win_sdl2_dll(const PipelineConfig& config, const fs::path& out_path, const LogCallback& log) {
    std::error_code ec;
    std::vector<std::string> cands;
    if (!config.lift.win_sdl2_dir.empty()) {
        cands.push_back(config.lift.win_sdl2_dir + "/bin/SDL2.dll");
        cands.push_back(config.lift.win_sdl2_dir + "/SDL2.dll");
    }
#ifdef _WIN32
    cands.push_back("C:\\msys64\\mingw64\\bin\\SDL2.dll");
    cands.push_back("C:\\mingw64\\bin\\SDL2.dll");
    if (const char* path_env = std::getenv("PATH")) {
        std::stringstream ss(path_env);
        std::string item;
        while (std::getline(ss, item, ';')) {
            if (!item.empty()) {
                cands.push_back((fs::path(item) / "SDL2.dll").string());
            }
        }
    }
#else
    cands.push_back("/usr/x86_64-w64-mingw32/bin/SDL2.dll");
#endif
    for (const std::string& cand : cands) {
        fs::path cp = utf8_path(cand);
        if (!cand.empty() && fs::exists(cp, ec)) {
            fs::copy_file(cp, out_path / "SDL2.dll", fs::copy_options::overwrite_existing, ec);
            if (!ec && log) log("[Package] Bundled Windows runtime: SDL2.dll");
            break;
        }
    }
}

void bundle_sdl_libraries(const fs::path& binary_path, const fs::path& lib_dir, const LogCallback& log) {
#ifdef _WIN32
    (void)binary_path;
    (void)lib_dir;
    (void)log;
    return;
#else
    std::error_code ec;
    if (!fs::exists(binary_path, ec)) return;
    fs::create_directories(lib_dir, ec);

    std::string cmd = "ldd " + shell_quote(binary_path.string()) + " 2>/dev/null";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) return;

    auto copy_lib_file = [&](const fs::path& src, const std::string& soname) {
        std::error_code copy_ec;
        fs::path canon = fs::weakly_canonical(src, copy_ec);
        if (canon.empty() || !fs::exists(canon, copy_ec) || !fs::is_regular_file(canon, copy_ec)) return;
        fs::path dst = lib_dir / soname;
        if (fs::weakly_canonical(dst, copy_ec) == canon) return;
        fs::copy_file(canon, dst, fs::copy_options::overwrite_existing, copy_ec);
        if (!copy_ec && log) {
            log("[Package] Bundled shared library: lib/" + soname);
        }
    };

    char line_buf[1024];
    while (fgets(line_buf, sizeof(line_buf), pipe) != nullptr) {
        std::string line(line_buf);
        size_t arrow = line.find(" => ");
        if (arrow == std::string::npos) continue;

        std::string lhs = line.substr(0, arrow);
        size_t first_non_ws = lhs.find_first_not_of(" \t");
        if (first_non_ws == std::string::npos) continue;
        std::string soname = lhs.substr(first_non_ws);

        std::string rhs = line.substr(arrow + 4);
        size_t path_end = rhs.find(" (");
        if (path_end != std::string::npos) rhs = rhs.substr(0, path_end);
        while (!rhs.empty() && (rhs.back() == '\n' || rhs.back() == '\r' || rhs.back() == ' ')) {
            rhs.pop_back();
        }
        if (rhs.empty() || rhs[0] != '/') continue;

        if (soname.rfind("libSDL", 0) == 0) {
            fs::path src(rhs);
            copy_lib_file(src, soname);
            // Arch/modern distros use sdl2-compat, which dlopen()s libSDL3.so.0 at runtime.
            if (soname.rfind("libSDL2", 0) == 0) {
                fs::path sdl3 = src.parent_path() / "libSDL3.so.0";
                if (fs::exists(sdl3, ec)) {
                    copy_lib_file(sdl3, "libSDL3.so.0");
                }
            }
        }
    }
    pclose(pipe);
#endif
}

} // namespace

bool RecompilerPipeline::analyze(const PipelineConfig& config,
                                 AnalysisSummary& out_summary,
                                 std::string& out_error,
                                 const LogCallback& log,
                                 const ProgressCallback& progress) {
    if (progress) progress(5, "Scanning dump directory");
    if (!DumpScanner::scan_directory(config.scan, out_summary.binary, out_error, log)) {
        return false;
    }

    if (progress) progress(25, "Recovering functions and CFG");
    if (!CfgBuilder::build(out_summary.binary, config.cfg, out_summary.cfg, log,
                           [&](int pct, const std::string& stage) {
                               if (progress) progress(25 + (pct * 75) / 100, stage);
                           })) {
        out_error = "CFG recovery found no valid PowerPC functions";
        return false;
    }

    if (progress) progress(100, "Analysis complete");
    return true;
}

bool RecompilerPipeline::generate_c(const PipelineConfig& config,
                                    const AnalysisSummary& summary,
                                    LiftResult& out_lift,
                                    std::string& out_error,
                                    const LogCallback& log,
                                    const ProgressCallback& progress) {
    if (!StaticLifter::lift_and_emit(summary.binary, summary.cfg, config.lift,
                                     out_lift, out_error, log, progress)) {
        return false;
    }
    if (config.package_standalone) {
        stage_game_data(config, summary.binary, utf8_path(config.lift.output_dir), log);
    }
    return true;
}

bool RecompilerPipeline::compile_native(const PipelineConfig& config,
                                        const std::string& output_dir,
                                        const std::string& target_binary_name,
                                        std::string& out_binary_path,
                                        std::string& out_error,
                                        const LogCallback& log,
                                        const ProgressCallback& progress) {
    std::error_code ec;
    fs::path out_path = utf8_path(output_dir);
    if (!fs::exists(out_path / "Makefile", ec) && !fs::exists(out_path / "CMakeLists.txt", ec)) {
        out_error = "No Makefile or CMakeLists.txt found in " + output_dir + ". Run Generate C Source first.";
        return false;
    }

    unsigned int hw_threads = std::thread::hardware_concurrency();
    int jobs = config.parallel_jobs > 0 ? config.parallel_jobs : static_cast<int>(hw_threads ? hw_threads : 4);
    std::string cc = config.lift.compiler.empty() ? "gcc" : config.lift.compiler;
    std::string opt = config.lift.opt_level.empty() ? "-O2" : config.lift.opt_level;

    bool build_linux = (config.lift.target_platform == TargetPlatform::Linux ||
                        config.lift.target_platform == TargetPlatform::Both);
    bool build_win   = (config.lift.target_platform == TargetPlatform::Windows ||
                        config.lift.target_platform == TargetPlatform::Both);

    if (build_linux) {
        if (progress) progress(10, "Preparing native Linux compilation (" + cc + " " + opt + ")");

        if (config.use_cmake_build) {
            fs::path build_dir = out_path / "cmake_build";
            std::ostringstream cfg_cmd;
            cfg_cmd << "cmake -S " << shell_quote(out_path.string())
                    << " -B " << shell_quote(build_dir.string())
                    << " -DCMAKE_C_COMPILER=" << shell_quote(cc);
            if (run_streaming_command(cfg_cmd.str(), log) != 0) {
                out_error = "CMake configuration failed";
                return false;
            }
            if (progress) progress(40, "Building native binary with CMake");
            std::ostringstream bld_cmd;
            bld_cmd << "cmake --build " << shell_quote(build_dir.string())
                    << " -j " << jobs;
            if (run_streaming_command(bld_cmd.str(), log) != 0) {
                out_error = "CMake build failed";
                return false;
            }
            fs::path built = build_dir / target_binary_name;
            fs::path dst = out_path / target_binary_name;
            if (fs::exists(built, ec)) {
                fs::copy_file(built, dst, fs::copy_options::overwrite_existing, ec);
            }
            out_binary_path = path_to_utf8(dst);
        } else {
            if (progress) progress(25, "Compiling Linux ELF with " + cc);
            std::ostringstream mk_cmd;
            mk_cmd << "make -C " << shell_quote(path_to_utf8(out_path))
                   << " PLATFORM=linux -j" << jobs
                   << " CC=" << shell_quote(cc)
                   << " OPT=" << shell_quote(opt);
            if (run_streaming_command(mk_cmd.str(), log) != 0) {
                out_error = "Compilation failed (make returned non-zero exit status)";
                return false;
            }
            out_binary_path = path_to_utf8(out_path / target_binary_name);
        }

        if (!fs::exists(utf8_path(out_binary_path), ec)) {
            out_error = "Compilation finished but output binary not found: " + out_binary_path;
            return false;
        }
        if (config.package_standalone) {
            if (!package_standalone(config, nullptr, output_dir, out_binary_path, out_error, log)) {
                return false;
            }
        }
        if (log) log("[Build] Successfully compiled native x86_64 ELF: " + out_binary_path);
    }

    if (build_win) {
#ifdef _WIN32
        if (progress) progress(25, "Compiling native Windows x86_64 .exe");
        auto find_on_path = [](const char* exe_name) -> std::string {
            const char* penv = std::getenv("PATH");
            if (!penv) return {};
            std::error_code fec;
            std::stringstream ss(penv);
            std::string dir;
            while (std::getline(ss, dir, ';')) {
                if (dir.empty()) continue;
                fs::path cand = fs::path(dir) / exe_name;
                if (fs::exists(cand, fec)) return cand.string();
            }
            return {};
        };
        // Pre-create object output directories to avoid parallel mkdir races under cmd.exe
        fs::create_directories(out_path / "build_win" / "runtime" / "src", ec);
        fs::create_directories(out_path / "build_win" / "src", ec);

        std::string make_bin = find_on_path("mingw32-make.exe");
        if (make_bin.empty()) make_bin = find_on_path("make.exe");
        if (make_bin.empty()) {
            for (const char* p : { "C:\\msys64\\mingw64\\bin\\mingw32-make.exe", "C:\\msys64\\usr\\bin\\make.exe", "C:\\mingw64\\bin\\mingw32-make.exe" }) {
                if (fs::exists(p, ec)) { make_bin = p; break; }
            }
        }

        // Auto-detect MinGW-w64 SDL2 prefix when not explicitly set
        std::string sdl2_prefix = config.lift.win_sdl2_dir;
        if (sdl2_prefix.empty()) {
            std::vector<fs::path> sdl_cands;
            if (!make_bin.empty()) {
                sdl_cands.push_back(utf8_path(make_bin).parent_path().parent_path());
            }
            sdl_cands.emplace_back("C:\\msys64\\mingw64");
            sdl_cands.emplace_back("C:\\mingw64");
            for (const auto& sc : sdl_cands) {
                if (fs::exists(sc / "include" / "SDL2" / "SDL.h", ec)) {
                    sdl2_prefix = path_to_utf8(sc);
                    break;
                }
                if (fs::exists(sc / "x86_64-w64-mingw32" / "include" / "SDL2" / "SDL.h", ec)) {
                    sdl2_prefix = path_to_utf8(sc / "x86_64-w64-mingw32");
                    break;
                }
            }
        }

        // Resolve native Windows C compiler (gcc/clang).
        // Prefer the compiler inside sdl2_prefix/bin first so crt2.o and libmingw32.a
        // always come from the exact same MinGW-w64 toolchain!
        std::string win_cc_name = (cc == "clang") ? "clang.exe" : "gcc.exe";
        std::string win_cc;
        if (!sdl2_prefix.empty()) {
            fs::path prefix_cc = utf8_path(sdl2_prefix) / "bin" / win_cc_name;
            if (fs::exists(prefix_cc, ec)) {
                win_cc = path_to_utf8(prefix_cc);
            }
        }
        if (win_cc.empty()) {
            win_cc = find_on_path(win_cc_name.c_str());
        }
        if (win_cc.empty()) {
            const char* cc_fallbacks[] = {
                (cc == "clang") ? "C:\\msys64\\mingw64\\bin\\clang.exe" : "C:\\msys64\\mingw64\\bin\\gcc.exe",
                (cc == "clang") ? "C:\\mingw64\\bin\\clang.exe" : "C:\\mingw64\\bin\\gcc.exe"
            };
            for (const char* p : cc_fallbacks) {
                if (fs::exists(p, ec)) { win_cc = p; break; }
            }
        }
        if (win_cc.empty()) win_cc = cc;
        auto to_fwd_slashes = [](std::string s) {
            for (char& ch : s) if (ch == '\\') ch = '/';
            return s;
        };
        if (sdl2_prefix.empty() && log) {
            log("[Build] Note: SDL2/SDL.h not found automatically. Set 'MinGW-w64 SDL2 Prefix' in the GUI or install mingw-w64-x86_64-SDL2.");
        }

        std::vector<std::string> err_lines;
        auto capture_log = [&](const std::string& line) {
            if (log) log(line);
            if (line.find("error:") != std::string::npos ||
                line.find("fatal error:") != std::string::npos ||
                line.find("undefined reference") != std::string::npos ||
                line.find("No such file") != std::string::npos ||
                line.find("Error ") != std::string::npos) {
                if (err_lines.size() < 6) err_lines.push_back(line);
            }
        };

        int rc = -1;
        if (!make_bin.empty()) {
            std::ostringstream mk_cmd;
            // Prepend compiler's bin/ directory to PATH so MSYS2/MinGW cc1.exe/ld.exe
            // always find their own runtime DLLs (libgmp, libwinpthread, etc.) even when
            // MSYS2 is not on the system PATH.
            std::string cc_dir = path_to_utf8(utf8_path(win_cc).parent_path());
            if (!cc_dir.empty()) {
                for (char& ch : cc_dir) if (ch == '/') ch = '\\';
                mk_cmd << "set \"PATH=" << cc_dir << ";%PATH%\" && ";
            }
            mk_cmd << shell_quote(make_bin) << " -C " << shell_quote(path_to_utf8(out_path))
                   << " PLATFORM=windows -j" << jobs
                   << " WIN_CC=" << shell_quote(to_fwd_slashes(win_cc))
                   << " OPT=" << shell_quote(opt);
            if (!sdl2_prefix.empty()) {
                mk_cmd << " WIN_SDL2_DIR=" << shell_quote(to_fwd_slashes(sdl2_prefix));
            }
            rc = run_streaming_command(mk_cmd.str(), capture_log);
        } else if (fs::exists(out_path / "build_windows.bat", ec)) {
            std::ostringstream bat_cmd;
            bat_cmd << "cd /d " << shell_quote(path_to_utf8(out_path)) << " && call build_windows.bat";
            rc = run_streaming_command(bat_cmd.str(), capture_log);
        }
        if (rc != 0) {
            out_error = "Windows native compilation failed.";
            if (!err_lines.empty()) {
                out_error += "\n\nFirst error(s):";
                for (const auto& el : err_lines) out_error += "\n" + el;
            } else {
                out_error += " Ensure MinGW-w64 GCC, make, and SDL2 development files are installed "
                             "(MSYS2: pacman -S mingw-w64-x86_64-gcc make mingw-w64-x86_64-SDL2).";
            }
            if (log) log("[Build] " + out_error);
            return false;
        }
        // Copy SDL2/SDL3 and MinGW runtime DLLs next to the built .exe so double-clicking works standalone
        if (!sdl2_prefix.empty()) {
            fs::path bin_dir = utf8_path(sdl2_prefix) / "bin";
            const char* runtime_dlls[] = {
                "SDL2.dll",
                "SDL3.dll",
                "libiconv-2.dll",
                "libintl-8.dll",
                "libwinpthread-1.dll",
                "libgcc_s_seh-1.dll",
                "libstdc++-6.dll"
            };
            for (const char* dll : runtime_dlls) {
                fs::path src_dll = bin_dir / dll;
                if (fs::exists(src_dll, ec)) {
                    fs::copy_file(src_dll, out_path / dll, fs::copy_options::overwrite_existing, ec);
                    if (!ec && log) log(std::string("[Build] Copied ") + dll + " -> " + path_to_utf8(out_path / dll));
                }
            }
        }
#else
        if (progress) progress(build_linux ? 65 : 25, "Cross-compiling Windows x86_64 .exe");
        int has_mingw = (std::system("command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1") == 0);
        if (!has_mingw) {
            out_error = "Windows cross-compiler (x86_64-w64-mingw32-gcc) is not installed on this host. "
                        "Install with: sudo pacman -S mingw-w64-gcc mingw-w64-sdl2 (or use WiiRecomp-Windows-x86_64.exe on Windows).";
            if (log) log("[Build] " + out_error);
            return false;
        }
        std::ostringstream mk_cmd;
        mk_cmd << "make -C " << shell_quote(out_path.string())
               << " PLATFORM=windows -j" << jobs
               << " OPT=" << shell_quote(opt);
        if (!config.lift.win_sdl2_dir.empty()) {
            mk_cmd << " WIN_SDL2_DIR=" << shell_quote(config.lift.win_sdl2_dir);
        }
        if (run_streaming_command(mk_cmd.str(), log) != 0) {
            out_error = "Windows .exe cross-compilation failed (check mingw-w64-sdl2 / --win-sdl2-dir).";
            return false;
        }
#endif
        fs::path win_exe_path = out_path / (target_binary_name + ".exe");
        std::string win_exe = path_to_utf8(win_exe_path);
        if (!fs::exists(win_exe_path, ec)) {
            out_error = "Windows build finished but .exe not found: " + win_exe;
            return false;
        }
        bundle_win_sdl2_dll(config, out_path, log);
        if (!build_linux) out_binary_path = win_exe;
        if (log) log("[Build] Successfully compiled Windows x86_64 EXE: " + win_exe);
    }

    if (progress) progress(100, "Build complete: " + out_binary_path);
    return true;
}

bool RecompilerPipeline::package_standalone(const PipelineConfig& config,
                                            const LoadedBinary* binary,
                                            const std::string& output_dir,
                                            const std::string& binary_path,
                                            std::string& out_error,
                                            const LogCallback& log) {
    std::error_code ec;
    fs::path out_path = utf8_path(output_dir);
    if (!fs::exists(out_path, ec)) {
        out_error = "Output directory does not exist: " + output_dir;
        return false;
    }

    if (binary != nullptr) {
        stage_game_data(config, *binary, out_path, log);
    }
    if (!binary_path.empty()) {
        bundle_sdl_libraries(utf8_path(binary_path), out_path / "lib", log);
    }
    if (log) {
        log("[Package] Standalone game directory ready: " + path_to_utf8(fs::weakly_canonical(out_path, ec)));
    }
    return true;
}

std::string RecompilerPipeline::summary_to_json(const AnalysisSummary& summary) {
    std::ostringstream oss;
    const auto& b = summary.binary;
    const auto& c = summary.cfg;

    auto hex = [](uint32_t v) {
        std::ostringstream h;
        h << "0x" << std::hex << std::setw(8) << std::setfill('0') << v;
        return h.str();
    };

    oss << "{\n";
    oss << "  \"format\": \"" << json_escape(to_string(b.format)) << "\",\n";
    oss << "  \"endianness\": \"" << json_escape(to_string(b.detected_endianness)) << "\",\n";
    oss << "  \"game_id\": \"" << json_escape(b.game_id) << "\",\n";
    oss << "  \"game_title\": \"" << json_escape(b.game_title) << "\",\n";
    oss << "  \"primary_file\": \"" << json_escape(b.primary_file_path) << "\",\n";
    oss << "  \"entry_point\": \"" << hex(b.entry_point) << "\",\n";
    oss << "  \"bss_addr\": \"" << hex(b.bss_addr) << "\",\n";
    oss << "  \"bss_size\": " << b.bss_size << ",\n";
    oss << "  \"asset_count\": " << b.assets.size() << ",\n";
    oss << "  \"total_asset_bytes\": " << b.total_asset_bytes << ",\n";
    oss << "  \"symbol_count\": " << b.symbols.size() << ",\n";
    oss << "  \"function_count\": " << c.functions.size() << ",\n";
    oss << "  \"basic_block_count\": " << c.total_basic_blocks << ",\n";
    oss << "  \"instruction_count\": " << c.total_instructions << ",\n";
    oss << "  \"jump_table_count\": " << c.total_jump_tables << ",\n";
    oss << "  \"unresolved_indirect_count\": " << c.unresolved_indirect_jumps << ",\n";

    oss << "  \"sections\": [\n";
    for (size_t i = 0; i < b.sections.size(); ++i) {
        const auto& s = b.sections[i];
        oss << "    {\"name\": \"" << json_escape(s.name) << "\", "
            << "\"kind\": \"" << to_string(s.kind) << "\", "
            << "\"vaddr\": \"" << hex(s.virtual_addr) << "\", "
            << "\"size\": " << s.size << "}";
        if (i + 1 < b.sections.size()) oss << ",";
        oss << "\n";
    }
    oss << "  ],\n";

    oss << "  \"functions_preview\": [\n";
    size_t shown = 0;
    size_t max_preview = 200;
    for (const auto& [addr, f] : c.functions) {
        if (shown >= max_preview) break;
        if (shown > 0) oss << ",\n";
        oss << "    {\"addr\": \"" << hex(f.entry_addr) << "\", "
            << "\"name\": \"" << json_escape(f.name) << "\", "
            << "\"blocks\": " << f.blocks.size() << ", "
            << "\"insns\": " << f.instruction_count << ", "
            << "\"jump_tables\": " << f.jump_tables.size() << ", "
            << "\"unresolved_indirect\": " << (f.has_unresolved_indirect ? "true" : "false") << "}";
        ++shown;
    }
    oss << "\n  ]\n";
    oss << "}\n";
    return oss.str();
}

} // namespace recomp
