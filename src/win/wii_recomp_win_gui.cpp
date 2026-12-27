// Wii Static Recompiler — Dedicated Native Windows x86_64 Edition (Win32 Dark GUI + Embedded CLI)
// Self-contained PE32+ executable with embedded C11 runtime and C++20 recomp_core.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include "recomp/pipeline.hpp"
#include "embedded_runtime.hpp"

#include <algorithm>
#include <atomic>
#include <clocale>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

// Palette matching the Linux edition dark-slate theme
constexpr COLORREF COL_BG          = RGB(0x0d, 0x11, 0x17);
constexpr COLORREF COL_HEADER_L    = RGB(0x14, 0x1d, 0x2e);
constexpr COLORREF COL_CARD        = RGB(0x15, 0x1b, 0x26);
constexpr COLORREF COL_CARD_PANE   = RGB(0x10, 0x16, 0x20);
constexpr COLORREF COL_INPUT       = RGB(0x0b, 0x0f, 0x17);
constexpr COLORREF COL_BORDER      = RGB(0x26, 0x30, 0x42);
constexpr COLORREF COL_BORDER_HI   = RGB(0x38, 0x8b, 0xfd);
constexpr COLORREF COL_TEXT        = RGB(0xe6, 0xed, 0xf3);
constexpr COLORREF COL_TEXT_BRIGHT = RGB(0xf0, 0xf6, 0xfc);
constexpr COLORREF COL_TEXT_DIM    = RGB(0x8b, 0x9b, 0xb4);
constexpr COLORREF COL_TEXT_LABEL  = RGB(0x9f, 0xb0, 0xc8);
constexpr COLORREF COL_BLUE        = RGB(0x79, 0xb8, 0xff);
constexpr COLORREF COL_BLUE_BTN    = RGB(0x1d, 0x6e, 0xf2);
constexpr COLORREF COL_CYAN        = RGB(0x56, 0xd4, 0xdd);
constexpr COLORREF COL_GREEN       = RGB(0x56, 0xd3, 0x64);
constexpr COLORREF COL_GREEN_BG    = RGB(0x11, 0x20, 0x1b);
constexpr COLORREF COL_GREEN_BD    = RGB(0x23, 0x53, 0x3a);
constexpr COLORREF COL_GREEN_BTN   = RGB(0x17, 0x33, 0x26);
constexpr COLORREF COL_WARN        = RGB(0xe3, 0xb3, 0x41);
constexpr COLORREF COL_WARN_BG     = RGB(0x21, 0x1c, 0x11);
constexpr COLORREF COL_WARN_BD     = RGB(0x5c, 0x45, 0x1e);
constexpr COLORREF COL_DANGER_BTN  = RGB(0x9e, 0x2a, 0x2b);
constexpr COLORREF COL_BTN_SEC     = RGB(0x20, 0x28, 0x38);
constexpr COLORREF COL_BTN_BD      = RGB(0x33, 0x40, 0x57);
constexpr COLORREF COL_BTN_DIS     = RGB(0x16, 0x1c, 0x27);
constexpr COLORREF COL_BTN_DISTXT  = RGB(0x5a, 0x66, 0x7c);

constexpr int WIN_W = 860;
constexpr int WIN_H = 650;

// Control IDs
enum CtrlId {
    ID_TAB_BUILD = 101,
    ID_TAB_QOL,
    ID_TAB_CONSOLE,
    ID_EDIT_INPUT = 201,
    ID_BTN_BROWSE_IN,
    ID_EDIT_OUTPUT,
    ID_BTN_BROWSE_OUT,
    ID_COMBO_CC,
    ID_COMBO_OPT,
    ID_EDIT_SDL2,
    ID_BTN_BROWSE_SDL2,
    ID_BTN_PRIMARY,
    ID_BTN_LAUNCH,
    ID_BTN_OPEN_OUT,
    ID_BTN_SHOW_CONSOLE,
    ID_BTN_OPEN_SAVES = 301,
    ID_BTN_OPEN_CHEATS,
    ID_BTN_OPEN_MODS,
    ID_BTN_REFRESH_QOL,
    ID_BTN_COPY_LOG = 401,
    ID_BTN_CLEAR_LOG,
    ID_EDIT_CONSOLE,
};

constexpr UINT WM_APP_PROGRESS = WM_APP + 1;
constexpr UINT WM_APP_LOG      = WM_APP + 2;
constexpr UINT WM_APP_DONE     = WM_APP + 3;

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring get_window_text_w(HWND h) {
    int len = GetWindowTextLengthW(h);
    if (len <= 0) return {};
    std::wstring w(static_cast<size_t>(len + 1), L'\0');
    GetWindowTextW(h, w.data(), len + 1);
    w.resize(static_cast<size_t>(len));
    return w;
}

void draw_round_rect(HDC hdc, int x, int y, int w, int h, int r, COLORREF fill, COLORREF border, int bw = 1) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, bw, border);
    HGDIOBJ old_b = SelectObject(hdc, br);
    HGDIOBJ old_p = SelectObject(hdc, pen);
    RoundRect(hdc, x, y, x + w, y + h, r, r);
    SelectObject(hdc, old_b);
    SelectObject(hdc, old_p);
    DeleteObject(br);
    DeleteObject(pen);
}

void fill_solid_rect(HDC hdc, int x, int y, int w, int h, COLORREF col) {
    RECT rc{x, y, x + w, y + h};
    HBRUSH br = CreateSolidBrush(col);
    FillRect(hdc, &rc, br);
    DeleteObject(br);
}

void draw_text_line(HDC hdc, const std::wstring& txt, int x, int y, int w, int h,
                    COLORREF col, HFONT font, UINT align = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, col);
    HGDIOBJ old_f = SelectObject(hdc, font);
    RECT rc{x, y, x + w, y + h};
    DrawTextW(hdc, txt.c_str(), static_cast<int>(txt.size()), &rc, align | DT_NOPREFIX);
    SelectObject(hdc, old_f);
}

void draw_badge(HDC hdc, const std::wstring& txt, int x, int y, int w, int h,
                COLORREF bg, COLORREF bd, COLORREF fg, HFONT font) {
    draw_round_rect(hdc, x, y, w, h, h / 2, bg, bd, 1);
    draw_text_line(hdc, txt, x, y, w, h, fg, font, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void draw_brand_emblem(HDC hdc, int x, int y, int sz) {
    draw_round_rect(hdc, x, y, sz, sz, 11, RGB(0x1b, 0x2a, 0x4a), RGB(0x38, 0xbd, 0xf8), 2);
    HPEN wpen = CreatePen(PS_SOLID, 3, RGB(0x60, 0xa5, 0xfa));
    HGDIOBJ oldp = SelectObject(hdc, wpen);
    MoveToEx(hdc, x + 9,  y + 15, nullptr);
    LineTo(hdc,   x + 13, y + 30);
    LineTo(hdc,   x + 17, y + 20);
    LineTo(hdc,   x + 21, y + 30);
    LineTo(hdc,   x + 25, y + 15);
    SelectObject(hdc, oldp);
    DeleteObject(wpen);

    HPEN apen = CreatePen(PS_SOLID, 3, RGB(0x34, 0xd3, 0x99));
    oldp = SelectObject(hdc, apen);
    MoveToEx(hdc, x + 28, y + 22, nullptr);
    LineTo(hdc,   x + 36, y + 22);
    MoveToEx(hdc, x + 32, y + 18, nullptr);
    LineTo(hdc,   x + 36, y + 22);
    LineTo(hdc,   x + 32, y + 26);
    SelectObject(hdc, oldp);
    DeleteObject(apen);
}

struct DumpStatus {
    int kind = 0; // 0=none, 1=ok, 2=warn
    std::wstring title;
    std::wstring detail;
};

DumpStatus detect_wii_dump(const std::wstring& path_w) {
    DumpStatus st;
    if (path_w.empty()) {
        st.kind = 0;
        st.title = L"No game selected";
        st.detail = L"Choose an extracted Wii game folder, .dol, .elf, or .iso.";
        return st;
    }
    std::error_code ec;
    fs::path p(path_w);
    if (!fs::exists(p, ec)) {
        st.kind = 0;
        st.title = L"No game selected";
        st.detail = L"Choose an extracted Wii game folder, .dol, .elf, or .iso.";
        return st;
    }
    if (fs::is_regular_file(p, ec)) {
        std::wstring ext = p.extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
        if (ext == L".dol" || ext == L".elf" || ext == L".rel" || ext == L".iso" || ext == L".wbfs" || ext == L".gcm") {
            double mb = static_cast<double>(fs::file_size(p, ec)) / (1024.0 * 1024.0);
            std::wostringstream oss;
            oss << L"Image file  •  " << std::fixed << std::setprecision(1) << mb << L" MB";
            st.kind = 1;
            st.title = L"Detected: " + p.filename().wstring();
            st.detail = oss.str();
            return st;
        }
        st.kind = 2;
        st.title = L"Selected file: " + p.filename().wstring();
        st.detail = L"Expected .dol, .elf, .iso, .wbfs, or an extracted Wii folder.";
        return st;
    }

    fs::path boot_cands[] = { p / "DATA" / "sys" / "boot.bin", p / "sys" / "boot.bin" };
    fs::path dol_cands[]  = { p / "DATA" / "sys" / "main.dol", p / "sys" / "main.dol", p / "main.dol" };
    fs::path files_cands[] = { p / "DATA" / "files", p / "files" };

    fs::path boot, dol;
    for (const auto& c : boot_cands) if (fs::is_regular_file(c, ec)) { boot = c; break; }
    for (const auto& c : dol_cands)  if (fs::is_regular_file(c, ec)) { dol = c; break; }
    bool has_files = false;
    for (const auto& c : files_cands) if (fs::is_directory(c, ec)) { has_files = true; break; }

    if (!boot.empty()) {
        std::ifstream ifs(boot, std::ios::binary);
        char buf[0x60] = {};
        if (ifs.read(buf, sizeof(buf)) || ifs.gcount() >= 0x40) {
            std::string gid(buf, 6);
            while (!gid.empty() && (gid.back() == '\0' || gid.back() == ' ')) gid.pop_back();
            std::string title;
            for (int i = 0x20; i < 0x60 && buf[i] != '\0'; ++i) title.push_back(buf[i]);
            while (!title.empty() && title.back() == ' ') title.pop_back();

            std::wostringstream det;
            bool first = true;
            if (!dol.empty()) {
                double mb = static_cast<double>(fs::file_size(dol, ec)) / (1024.0 * 1024.0);
                det << L"main.dol (" << std::fixed << std::setprecision(1) << mb << L" MB)";
                first = false;
            }
            if (has_files) {
                if (!first) det << L"  •  ";
                det << L"files/ ready";
                first = false;
            }
            if (first) det << L"boot.bin found";

            st.kind = dol.empty() ? 2 : 1;
            st.title = L"Detected: " + utf8_to_wide(title.empty() ? "Wii Title" : title) +
                       L" (" + utf8_to_wide(gid.empty() ? "WII" : gid) + L")";
            st.detail = det.str();
            return st;
        }
    }
    if (!dol.empty()) {
        double mb = static_cast<double>(fs::file_size(dol, ec)) / (1024.0 * 1024.0);
        std::wostringstream det;
        det << L"main.dol (" << std::fixed << std::setprecision(1) << mb << L" MB)";
        if (has_files) det << L"  •  files/ ready";
        st.kind = 1;
        st.title = L"Detected Wii DOL in " + p.filename().wstring();
        st.detail = det.str();
        return st;
    }

    st.kind = 2;
    st.title = L"No main.dol found in folder";
    st.detail = L"Select a folder containing DATA\\sys\\main.dol or main.dol.";
    return st;
}

fs::path get_exe_dir() {
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return fs::path(buf).parent_path();
    return fs::current_path();
}

std::string ensure_embedded_runtime(const std::string& explicit_dir, std::string& err) {
    std::error_code ec;
    if (!explicit_dir.empty() && fs::exists(recomp::utf8_path(explicit_dir), ec)) return explicit_dir;
    fs::path local_rt = get_exe_dir() / "runtime";
    if (fs::exists(local_rt / "include" / "wii_runtime.h", ec)) return recomp::path_to_utf8(local_rt);

    wchar_t tmp_buf[MAX_PATH] = {};
    DWORD tn = GetTempPathW(MAX_PATH, tmp_buf);
    fs::path rt_tmp = (tn > 0 ? fs::path(tmp_buf) : fs::temp_directory_path(ec)) / "wii_recompiler_runtime";
    if (!recomp_embedded::extract_runtime_to(rt_tmp, &err)) {
        return {};
    }
    return recomp::path_to_utf8(rt_tmp);
}

std::wstring detect_default_input_w() {
    std::error_code ec;
    fs::path cands[] = { fs::current_path(ec), get_exe_dir(), get_exe_dir().parent_path() };
    for (const auto& p : cands) {
        if (p.empty()) continue;
        if (fs::is_regular_file(p / "DATA" / "sys" / "main.dol", ec) ||
            fs::is_regular_file(p / "main.dol", ec)) {
            return p.wstring();
        }
    }
    wchar_t user[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"USERPROFILE", user, MAX_PATH) > 0) return user;
    return L"C:\\";
}

bool pick_folder_dialog(HWND owner, const wchar_t* title, std::wstring& out_path) {
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return false;
    wchar_t buf[MAX_PATH] = {};
    bool ok = SHGetPathFromIDListW(pidl, buf) != FALSE;
    CoTaskMemFree(pidl);
    if (ok) out_path = buf;
    return ok;
}

void paint_main_window(HWND hwnd, HDC hdc_out);

bool save_hwnd_bmp(HWND hwnd, const fs::path& out_bmp) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return false;

    UpdateWindow(hwnd);
    HDC hdc_win = GetDC(hwnd);
    HDC hdc_mem = CreateCompatibleDC(hdc_win);
    HBITMAP hbm = CreateCompatibleBitmap(hdc_win, w, h);
    HGDIOBJ old = SelectObject(hdc_mem, hbm);

    // Capture the real live client-area pixels rendered by WM_PAINT + WM_DRAWITEM
    BitBlt(hdc_mem, 0, 0, w, h, hdc_win, 0, 0, SRCCOPY);

    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(bih);
    bih.biWidth = w;
    bih.biHeight = h;
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    bih.biCompression = BI_RGB;
    int stride = ((w * 3 + 3) & ~3);
    DWORD img_sz = static_cast<DWORD>(stride * h);
    std::vector<uint8_t> pixels(img_sz);
    GetDIBits(hdc_mem, hbm, 0, static_cast<UINT>(h), pixels.data(),
              reinterpret_cast<BITMAPINFO*>(&bih), DIB_RGB_COLORS);

    BITMAPFILEHEADER bfh{};
    bfh.bfType = 0x4D42;
    bfh.bfOffBits = sizeof(bfh) + sizeof(bih);
    bfh.bfSize = bfh.bfOffBits + img_sz;

    std::error_code ec;
    fs::create_directories(out_bmp.parent_path(), ec);
    std::ofstream ofs(out_bmp, std::ios::binary | std::ios::trunc);
    bool ok = false;
    if (ofs) {
        ofs.write(reinterpret_cast<const char*>(&bfh), sizeof(bfh));
        ofs.write(reinterpret_cast<const char*>(&bih), sizeof(bih));
        ofs.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(img_sz));
        ok = static_cast<bool>(ofs);
    }

    SelectObject(hdc_mem, old);
    DeleteObject(hbm);
    DeleteDC(hdc_mem);
    ReleaseDC(hwnd, hdc_win);
    return ok;
}

int run_cli_mode(const std::vector<std::string>& args) {
    // Attach to parent console only when stdout is not already redirected
    HANDLE h_out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h_out == nullptr || h_out == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* fp = nullptr;
            freopen_s(&fp, "CONOUT$", "w", stdout);
            freopen_s(&fp, "CONOUT$", "w", stderr);
        }
    }

    auto print_help = []() {
        std::cout <<
            "Wii Static Recompiler CLI — Windows Edition (PowerPC 750CL -> C -> Native Windows x86_64)\n"
            "Usage:\n"
            "  WiiRecomp-Windows-x86_64.exe --cli <command> [options]\n\n"
            "Commands:\n"
            "  analyze     Scan input dump, detect headers/endianness, recover CFG\n"
            "  generate    Analyze dump and emit modular C sources, runtime, Makefile & build_windows.bat\n"
            "  compile     Compile generated C project in --output to native Windows .exe\n"
            "  build-all   Run analyze -> generate -> compile end-to-end\n\n"
            "Options:\n"
            "  --input <path>        Input game dump directory or file\n"
            "  --output <path>       Output directory for C sources & Windows .exe\n"
            "  --cc <compiler>       gcc | clang (default: gcc)\n"
            "  --opt <flag>          -O1 | -O2 | -O3 (default: -O2)\n"
            "  --win-sdl2-dir <path> Path to MinGW-w64 SDL2 prefix\n"
            "  --runtime-dir <path>  Override embedded runtime directory\n"
            "  --copy-assets         Copy files/ instead of NTFS junction\n"
            "  --no-comments         Omit disassembly comments\n";
    };

    if (args.empty() || args[0] == "-h" || args[0] == "--help") {
        print_help();
        return 0;
    }

    std::string cmd = args[0];
    recomp::PipelineConfig cfg;
    cfg.lift.target_platform = recomp::TargetPlatform::Windows;
    std::string rt_override;

    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto next = [&](std::string& dst) -> bool {
            if (i + 1 >= args.size()) {
                std::cerr << "Missing value for option: " << a << "\n";
                return false;
            }
            dst = args[++i];
            return true;
        };
        if (a == "--input") { if (!next(cfg.scan.input_dir)) return 1; }
        else if (a == "--output") { if (!next(cfg.lift.output_dir)) return 1; }
        else if (a == "--cc") { if (!next(cfg.lift.compiler)) return 1; }
        else if (a == "--opt") { if (!next(cfg.lift.opt_level)) return 1; }
        else if (a == "--win-sdl2-dir") { if (!next(cfg.lift.win_sdl2_dir)) return 1; }
        else if (a == "--runtime-dir") { if (!next(rt_override)) return 1; }
        else if (a == "--copy-assets") { cfg.force_copy_assets = true; }
        else if (a == "--no-comments") { cfg.lift.emit_disassembly_comments = false; }
        else if (a == "-h" || a == "--help") { print_help(); return 0; }
        else { std::cerr << "Unknown option: " << a << "\n"; return 1; }
    }

    std::string err;
    cfg.lift.runtime_source_dir = ensure_embedded_runtime(rt_override, err);
    if (cfg.lift.runtime_source_dir.empty()) {
        std::cerr << "[Error] " << err << "\n";
        return 1;
    }

    auto log_cb = [](const std::string& m) { std::cout << m << std::endl; };
    auto prog_cb = [](int pct, const std::string& st) {
        std::cout << "[PROGRESS " << pct << "%] " << st << std::endl;
    };

    if (cmd == "analyze") {
        if (cfg.scan.input_dir.empty()) { std::cerr << "Error: --input required\n"; return 1; }
        recomp::AnalysisSummary s;
        if (!recomp::RecompilerPipeline::analyze(cfg, s, err, log_cb, prog_cb)) {
            std::cerr << "[Error] " << err << "\n"; return 1;
        }
        return 0;
    }
    if (cmd == "generate") {
        if (cfg.scan.input_dir.empty() || cfg.lift.output_dir.empty()) {
            std::cerr << "Error: --input and --output required\n"; return 1;
        }
        recomp::AnalysisSummary s;
        if (!recomp::RecompilerPipeline::analyze(cfg, s, err, log_cb, prog_cb)) {
            std::cerr << "[Error] " << err << "\n"; return 1;
        }
        recomp::LiftResult lr;
        if (!recomp::RecompilerPipeline::generate_c(cfg, s, lr, err, log_cb, prog_cb)) {
            std::cerr << "[Error] " << err << "\n"; return 1;
        }
        return 0;
    }
    if (cmd == "compile") {
        if (cfg.lift.output_dir.empty()) { std::cerr << "Error: --output required\n"; return 1; }
        std::string bp;
        if (!recomp::RecompilerPipeline::compile_native(cfg, cfg.lift.output_dir,
                                                        cfg.lift.target_binary_name, bp, err, log_cb, prog_cb)) {
            std::cerr << "[Error] " << err << "\n"; return 1;
        }
        return 0;
    }
    if (cmd == "build-all") {
        if (cfg.scan.input_dir.empty() || cfg.lift.output_dir.empty()) {
            std::cerr << "Error: --input and --output required\n"; return 1;
        }
        recomp::AnalysisSummary s;
        if (!recomp::RecompilerPipeline::analyze(cfg, s, err, log_cb, prog_cb)) {
            std::cerr << "[Error] " << err << "\n"; return 1;
        }
        recomp::LiftResult lr;
        if (!recomp::RecompilerPipeline::generate_c(cfg, s, lr, err, log_cb, prog_cb)) {
            std::cerr << "[Error] " << err << "\n"; return 1;
        }
        std::string bp;
        if (!recomp::RecompilerPipeline::compile_native(cfg, cfg.lift.output_dir,
                                                        cfg.lift.target_binary_name, bp, err, log_cb, prog_cb)) {
            std::cerr << "[Error] " << err << "\n"; return 1;
        }
        return 0;
    }
    print_help();
    return 1;
}

struct AppState {
    HWND hwnd = nullptr;
    HFONT f_title = nullptr;
    HFONT f_sub = nullptr;
    HFONT f_bold = nullptr;
    HFONT f_norm = nullptr;
    HFONT f_small = nullptr;
    HFONT f_badge = nullptr;
    HFONT f_metric = nullptr;
    HFONT f_mono = nullptr;

    HBRUSH br_bg = nullptr;
    HBRUSH br_card = nullptr;
    HBRUSH br_input = nullptr;

    int active_tab = 0;
    int progress_pct = 0;
    std::wstring status_text = L"Ready to recompile.";
    DumpStatus dump_status;
    int count_saves = 0;
    int count_cheats = 0;
    int count_mods = 0;
    std::wstring out_dir_w;

    std::atomic<bool> building{false};
    std::thread worker;
    std::mutex log_mu;
    std::wstring log_buffer;

    // Controls
    HWND b_tab_build = nullptr, b_tab_qol = nullptr, b_tab_con = nullptr;
    HWND e_in = nullptr, b_in = nullptr, e_out = nullptr, b_out = nullptr;
    HWND c_cc = nullptr, c_opt = nullptr, e_sdl2 = nullptr, b_sdl2 = nullptr;
    HWND b_primary = nullptr, b_launch = nullptr, b_open_out = nullptr, b_show_con = nullptr;
    HWND b_open_saves = nullptr, b_open_cheats = nullptr, b_open_mods = nullptr, b_refresh_qol = nullptr;
    HWND b_copy_log = nullptr, b_clear_log = nullptr, e_console = nullptr;

    bool smoke_test = false;
    fs::path shot_dir;
};

AppState g_app;

void append_console_line(const std::wstring& line) {
    if (!g_app.e_console) return;
    int len = GetWindowTextLengthW(g_app.e_console);
    if (len > 200000) {
        SetWindowTextW(g_app.e_console, L"");
        len = 0;
    }
    SendMessageW(g_app.e_console, EM_SETSEL, len, len);
    std::wstring out = line + L"\r\n";
    SendMessageW(g_app.e_console, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(out.c_str()));
}

void refresh_qol_counts() {
    g_app.out_dir_w = get_window_text_w(g_app.e_out);
    g_app.count_saves = 0;
    g_app.count_cheats = 0;
    g_app.count_mods = 0;
    std::error_code ec;
    fs::path out(g_app.out_dir_w);
    bool s_ok = false, c_ok = false, m_ok = false;
    if (!g_app.out_dir_w.empty() && fs::is_directory(out, ec)) {
        fs::path sd = out / "savestates";
        if (fs::is_directory(sd, ec)) {
            s_ok = true;
            for (const auto& e : fs::directory_iterator(sd, ec))
                if (e.is_regular_file(ec) && e.path().extension() == ".wst") ++g_app.count_saves;
        }
        fs::path cd = out / "cheats";
        if (fs::is_directory(cd, ec)) {
            c_ok = true;
            for (const auto& e : fs::directory_iterator(cd, ec))
                if (e.is_regular_file(ec) && e.path().extension() == ".txt") ++g_app.count_cheats;
        }
        fs::path md = out / "mods";
        if (fs::is_directory(md, ec)) {
            m_ok = true;
            for (const auto& e : fs::directory_iterator(md, ec))
                if (e.is_directory(ec)) ++g_app.count_mods;
        }
    }
    EnableWindow(g_app.b_open_saves, s_ok);
    EnableWindow(g_app.b_open_cheats, c_ok);
    EnableWindow(g_app.b_open_mods, m_ok);
}

void refresh_buttons() {
    bool busy = g_app.building.load();
    std::error_code ec;
    fs::path out(get_window_text_w(g_app.e_out));
    bool out_ok = !out.empty() && fs::is_directory(out, ec);
    bool exe_ok = out_ok && fs::is_regular_file(out / "recompiled_wii_app.exe", ec);
    EnableWindow(g_app.b_primary, !busy);
    SetWindowTextW(g_app.b_primary, busy ? L"Building Standalone Game (.exe)…" : L"Build Standalone Game (.exe)");
    EnableWindow(g_app.b_launch, !busy && exe_ok);
    EnableWindow(g_app.b_open_out, !busy && out_ok);
    InvalidateRect(g_app.b_primary, nullptr, FALSE);
    InvalidateRect(g_app.b_launch, nullptr, FALSE);
    InvalidateRect(g_app.b_open_out, nullptr, FALSE);
}

void switch_tab(int idx) {
    g_app.active_tab = idx;
    auto show = [](HWND h, bool v) { if (h) ShowWindow(h, v ? SW_SHOW : SW_HIDE); };
    bool b0 = (idx == 0), b1 = (idx == 1), b2 = (idx == 2);

    show(g_app.e_in, b0); show(g_app.b_in, b0);
    show(g_app.e_out, b0); show(g_app.b_out, b0);
    show(g_app.c_cc, b0); show(g_app.c_opt, b0);
    show(g_app.e_sdl2, b0); show(g_app.b_sdl2, b0);
    show(g_app.b_primary, b0); show(g_app.b_launch, b0);
    show(g_app.b_open_out, b0); show(g_app.b_show_con, b0);

    show(g_app.b_open_saves, b1); show(g_app.b_open_cheats, b1);
    show(g_app.b_open_mods, b1); show(g_app.b_refresh_qol, b1);

    show(g_app.b_copy_log, b2); show(g_app.b_clear_log, b2);
    show(g_app.e_console, b2);

    if (b1) refresh_qol_counts();
    InvalidateRect(g_app.b_tab_build, nullptr, FALSE);
    InvalidateRect(g_app.b_tab_qol, nullptr, FALSE);
    InvalidateRect(g_app.b_tab_con, nullptr, FALSE);
    InvalidateRect(g_app.hwnd, nullptr, TRUE);
    UpdateWindow(g_app.hwnd);
}

std::wstring get_toolchain_line() {
    bool has_gcc = (SearchPathW(nullptr, L"x86_64-w64-mingw32-gcc.exe", nullptr, 0, nullptr, nullptr) > 0) ||
                   (SearchPathW(nullptr, L"gcc.exe", nullptr, 0, nullptr, nullptr) > 0) ||
                   fs::exists(L"C:\\msys64\\mingw64\\bin\\gcc.exe");
    bool has_make = (SearchPathW(nullptr, L"mingw32-make.exe", nullptr, 0, nullptr, nullptr) > 0) ||
                    (SearchPathW(nullptr, L"make.exe", nullptr, 0, nullptr, nullptr) > 0) ||
                    fs::exists(L"C:\\msys64\\mingw64\\bin\\mingw32-make.exe");
    if (has_gcc && has_make) {
        return L"Toolchain  •  MinGW-w64 GCC & Make: Ready  •  Builds native Windows x86_64 .exe";
    }
    return L"Toolchain  •  Embedded runtime ready  •  Install MSYS2 MinGW-w64 to compile .exe on Windows";
}

void start_build_thread() {
    if (g_app.building.load()) return;
    std::wstring in_dir_w = get_window_text_w(g_app.e_in);
    std::wstring out_dir_w = get_window_text_w(g_app.e_out);
    std::wstring sdl2_dir_w = get_window_text_w(g_app.e_sdl2);
    int cc_idx = static_cast<int>(SendMessageW(g_app.c_cc, CB_GETCURSEL, 0, 0));
    int opt_idx = static_cast<int>(SendMessageW(g_app.c_opt, CB_GETCURSEL, 0, 0));
    std::string cc = (cc_idx == 1) ? "clang" : "gcc";
    std::string opt = (opt_idx == 1) ? "-O3" : ((opt_idx == 2) ? "-O1" : "-O2");

    std::error_code ec;
    if (in_dir_w.empty() || !fs::exists(fs::path(in_dir_w), ec)) {
        MessageBoxW(g_app.hwnd, L"Please select a valid Extracted Wii Game Folder.", L"Invalid Input", MB_ICONWARNING);
        return;
    }
    if (out_dir_w.empty()) {
        MessageBoxW(g_app.hwnd, L"Please select a valid Output Folder.", L"Invalid Output", MB_ICONWARNING);
        return;
    }
    fs::create_directories(fs::path(out_dir_w), ec);
    std::string in_dir = wide_to_utf8(in_dir_w);
    std::string out_dir = wide_to_utf8(out_dir_w);
    std::string sdl2_dir = wide_to_utf8(sdl2_dir_w);

    g_app.building.store(true);
    g_app.progress_pct = 2;
    g_app.status_text = L"Extracting embedded runtime & scanning dump…";
    refresh_buttons();
    InvalidateRect(g_app.hwnd, nullptr, FALSE);

    if (g_app.worker.joinable()) g_app.worker.join();
    g_app.worker = std::thread([in_dir, out_dir, sdl2_dir, cc, opt]() {
        auto post_log = [](const std::string& msg) {
            auto* s = new std::wstring(utf8_to_wide(msg));
            PostMessageW(g_app.hwnd, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(s));
        };
        auto post_prog = [](int pct, const std::string& st) {
            auto* s = new std::wstring(utf8_to_wide(st));
            PostMessageW(g_app.hwnd, WM_APP_PROGRESS, static_cast<WPARAM>(pct), reinterpret_cast<LPARAM>(s));
        };

        std::string err;
        std::string rt = ensure_embedded_runtime("", err);
        if (rt.empty()) {
            post_log("[Error] " + err);
            PostMessageW(g_app.hwnd, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(new std::wstring(utf8_to_wide(err))));
            return;
        }

        recomp::PipelineConfig cfg;
        cfg.scan.input_dir = in_dir;
        cfg.lift.output_dir = out_dir;
        cfg.lift.runtime_source_dir = rt;
        cfg.lift.compiler = cc;
        cfg.lift.opt_level = opt;
        cfg.lift.target_platform = recomp::TargetPlatform::Windows;
        cfg.lift.win_sdl2_dir = sdl2_dir;

        recomp::AnalysisSummary summary;
        if (!recomp::RecompilerPipeline::analyze(cfg, summary, err, post_log,
                [&](int p, const std::string& s) { post_prog((p * 35) / 100, s); })) {
            post_log("[Error] " + err);
            PostMessageW(g_app.hwnd, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(new std::wstring(utf8_to_wide(err))));
            return;
        }
        recomp::LiftResult lift_res;
        if (!recomp::RecompilerPipeline::generate_c(cfg, summary, lift_res, err, post_log,
                [&](int p, const std::string& s) { post_prog(35 + (p * 35) / 100, s); })) {
            post_log("[Error] " + err);
            PostMessageW(g_app.hwnd, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(new std::wstring(utf8_to_wide(err))));
            return;
        }
        std::string bin_path;
        if (!recomp::RecompilerPipeline::compile_native(cfg, out_dir, cfg.lift.target_binary_name, bin_path, err, post_log,
                [&](int p, const std::string& s) { post_prog(70 + (p * 30) / 100, s); })) {
            post_log("[Error] " + err);
            PostMessageW(g_app.hwnd, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(new std::wstring(utf8_to_wide(err))));
            return;
        }
        post_prog(100, "Build complete: " + bin_path);
        PostMessageW(g_app.hwnd, WM_APP_DONE, 1, reinterpret_cast<LPARAM>(new std::wstring(utf8_to_wide(bin_path))));
    });
}

void paint_main_window(HWND hwnd, HDC hdc_out) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int W = rc.right - rc.left;
    int H = rc.bottom - rc.top;

    HDC hdc = CreateCompatibleDC(hdc_out);
    HBITMAP hbm = CreateCompatibleBitmap(hdc_out, W, H);
    HGDIOBJ old_bm = SelectObject(hdc, hbm);

    // Canvas background
    fill_solid_rect(hdc, 0, 0, W, H, COL_BG);

    // Header Bar
    draw_round_rect(hdc, 20, 16, W - 40, 72, 12, COL_HEADER_L, COL_BORDER, 1);
    draw_brand_emblem(hdc, 36, 30, 44);
    draw_text_line(hdc, L"Wii Static Recompiler", 94, 26, 340, 28, COL_TEXT_BRIGHT, g_app.f_title);
    draw_text_line(hdc, L"PowerPC 750CL / Broadway  →  Native Windows x86_64 (.exe)", 94, 54, 410, 20, COL_TEXT_DIM, g_app.f_sub);

    // Header badges
    int bx = W - 36;
    auto push_badge = [&](const std::wstring& txt, int bw, COLORREF bg, COLORREF bd, COLORREF fg) {
        bx -= bw;
        draw_badge(hdc, txt, bx, 40, bw, 24, bg, bd, fg, g_app.f_badge);
        bx -= 6;
    };
    push_badge(L"QoL Suite", 74, RGB(0x12, 0x2d, 0x20), RGB(0x24, 0x6b, 0x42), COL_GREEN);
    push_badge(L"HD OpenGL", 78, RGB(0x10, 0x2a, 0x36), RGB(0x1e, 0x6c, 0x88), COL_CYAN);
    push_badge(L"C++20", 54, RGB(0x10, 0x2a, 0x36), RGB(0x1e, 0x6c, 0x88), COL_CYAN);
    push_badge(L"Windows Edition", 112, RGB(0x16, 0x2a, 0x4a), RGB(0x2d, 0x5a, 0xa6), COL_BLUE);

    // Tab pane body
    draw_round_rect(hdc, 20, 134, W - 40, H - 154, 10, COL_CARD_PANE, COL_BORDER, 1);

    if (g_app.active_tab == 0) {
        // Detection banner
        COLORREF dbg = (g_app.dump_status.kind == 1) ? COL_GREEN_BG : ((g_app.dump_status.kind == 2) ? COL_WARN_BG : COL_CARD);
        COLORREF dbd = (g_app.dump_status.kind == 1) ? COL_GREEN_BD : ((g_app.dump_status.kind == 2) ? COL_WARN_BD : COL_BORDER);
        COLORREF ddot = (g_app.dump_status.kind == 1) ? COL_GREEN : ((g_app.dump_status.kind == 2) ? COL_WARN : COL_TEXT_DIM);
        draw_round_rect(hdc, 36, 150, W - 72, 58, 10, dbg, dbd, 1);
        draw_text_line(hdc, L"●", 52, 150, 20, 58, ddot, g_app.f_title);
        draw_text_line(hdc, g_app.dump_status.title, 74, 159, W - 210, 22, COL_TEXT_BRIGHT, g_app.f_bold);
        draw_text_line(hdc, g_app.dump_status.detail, 74, 181, W - 210, 18, COL_TEXT_DIM, g_app.f_small);
        std::wstring ptxt = (g_app.dump_status.kind == 1) ? L"VERIFIED" : ((g_app.dump_status.kind == 2) ? L"CHECK PATH" : L"EMPTY");
        draw_badge(hdc, ptxt, W - 140, 167, 88, 24,
                   (g_app.dump_status.kind == 1) ? RGB(0x19, 0x38, 0x28) : RGB(0x36, 0x28, 0x12),
                   (g_app.dump_status.kind == 1) ? RGB(0x2e, 0xa0, 0x43) : RGB(0x9e, 0x6a, 0x03),
                   (g_app.dump_status.kind == 1) ? COL_GREEN : COL_WARN, g_app.f_badge);

        // Paths card
        draw_round_rect(hdc, 36, 220, W - 72, 98, 10, COL_CARD, COL_BORDER, 1);
        draw_text_line(hdc, L"Game Dump Folder", 54, 236, 130, 26, COL_TEXT_LABEL, g_app.f_bold);
        draw_round_rect(hdc, 190, 233, W - 344, 32, 6, COL_INPUT, COL_BORDER, 1);
        draw_text_line(hdc, L"Output Folder", 54, 276, 130, 26, COL_TEXT_LABEL, g_app.f_bold);
        draw_round_rect(hdc, 190, 273, W - 344, 32, 6, COL_INPUT, COL_BORDER, 1);

        // Build Configuration card (NO Target Platform dropdown!)
        draw_round_rect(hdc, 36, 330, W - 72, 108, 10, COL_CARD, COL_BORDER, 1);
        draw_text_line(hdc, L"Compiler", 54, 342, 140, 18, COL_TEXT_LABEL, g_app.f_bold);
        draw_text_line(hdc, L"Optimization", 214, 342, 160, 18, COL_TEXT_LABEL, g_app.f_bold);
        draw_text_line(hdc, L"MinGW-w64 SDL2 Prefix (optional)", 404, 342, 260, 18, COL_TEXT_LABEL, g_app.f_bold);
        draw_round_rect(hdc, 404, 364, W - 558, 30, 6, COL_INPUT, COL_BORDER, 1);
        draw_text_line(hdc, get_toolchain_line(), 54, 404, W - 110, 22, COL_TEXT_DIM, g_app.f_small);

        // Pipeline Progress card
        draw_round_rect(hdc, 36, 450, W - 72, 84, 10, COL_CARD, COL_BORDER, 1);
        const wchar_t* stages[4] = { L"1. Scan", L"2. Lift", L"3. Compile", L"4. Package" };
        int th[4] = { 25, 55, 85, 100 };
        int sw = (W - 108 - 24) / 4;
        for (int i = 0; i < 4; ++i) {
            int lo = (i == 0) ? 0 : th[i - 1];
            int hi = th[i];
            COLORREF sbg = RGB(0x0d, 0x12, 0x1c), sbd = RGB(0x24, 0x2f, 0x42), sfg = RGB(0x6f, 0x7f, 0x98);
            if (g_app.progress_pct >= hi) {
                sbg = RGB(0x13, 0x2c, 0x20); sbd = RGB(0x2e, 0xa0, 0x43); sfg = COL_GREEN;
            } else if (g_app.progress_pct > lo) {
                sbg = RGB(0x14, 0x28, 0x47); sbd = COL_BORDER_HI; sfg = COL_BLUE;
            }
            draw_round_rect(hdc, 54 + i * (sw + 8), 462, sw, 22, 6, sbg, sbd, 1);
            draw_text_line(hdc, stages[i], 54 + i * (sw + 8), 462, sw, 22, sfg, g_app.f_badge, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        // Progress bar
        int px = 54, py = 492, pw = W - 108, ph = 18;
        draw_round_rect(hdc, px, py, pw, ph, 6, COL_INPUT, COL_BORDER, 1);
        if (g_app.progress_pct > 0) {
            int fw = std::max(8, (pw - 2) * std::min(100, g_app.progress_pct) / 100);
            draw_round_rect(hdc, px + 1, py + 1, fw, ph - 2, 5, RGB(0x23, 0x86, 0x36), RGB(0x38, 0xbd, 0xf8), 1);
        }
        std::wstring p_lbl = std::to_wstring(g_app.progress_pct) + L"%";
        draw_text_line(hdc, p_lbl, px, py, pw, ph, COL_TEXT_BRIGHT, g_app.f_badge, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        draw_text_line(hdc, g_app.status_text, 54, 513, W - 108, 18, COL_TEXT_LABEL, g_app.f_small);
    } else if (g_app.active_tab == 1) {
        draw_text_line(hdc, L"Inspect and open your output folder's Save States, Gecko Cheats, and Mods directories.",
                       38, 150, W - 76, 22, COL_TEXT_DIM, g_app.f_small);

        int cw = (W - 72 - 24) / 3;
        struct CardInfo { const wchar_t* title; int count; const wchar_t* desc; };
        CardInfo cards[3] = {
            { L"Save States",  g_app.count_saves,  L"WST1 sparse-page snapshots (8 slots)" },
            { L"Gecko Cheats", g_app.count_cheats, L"Built-in RFEP01/RFEE01 + custom .txt" },
            { L"Mods",         g_app.count_mods,   L"Asset/sys overrides & patch folders" },
        };
        for (int i = 0; i < 3; ++i) {
            int cx = 36 + i * (cw + 12);
            draw_round_rect(hdc, cx, 182, cw, 154, 10, COL_CARD, COL_BORDER, 1);
            draw_text_line(hdc, cards[i].title, cx + 16, 196, cw - 32, 22, COL_TEXT_BRIGHT, g_app.f_bold);
            draw_text_line(hdc, std::to_wstring(cards[i].count), cx + 16, 222, cw - 32, 34, RGB(0x58, 0xa6, 0xff), g_app.f_metric);
            draw_text_line(hdc, cards[i].desc, cx + 16, 260, cw - 32, 26, COL_TEXT_DIM, g_app.f_small);
        }

        draw_round_rect(hdc, 36, 354, W - 72, 206, 10, COL_CARD, COL_BORDER, 1);
        draw_text_line(hdc, L"In-Game QoL & Display Hotkeys", 54, 368, 360, 24, COL_TEXT_BRIGHT, g_app.f_bold);
        const std::pair<const wchar_t*, const wchar_t*> hk[5] = {
            { L"F9 / L1+R1+Options", L"Open tabbed QoL Menu (SAVES / CHEATS / MODS / SYSTEM)" },
            { L"F5 / F6 / F7",       L"Quick Save / Cycle Slot / Quick Load (8 slots)" },
            { L"F1",                 L"Cycle dynamic controller / keyboard prompt HUD" },
            { L"F2 / F3 / F4",       L"Toggle HD post-processing shader, supersampling & view" },
            { L"F11 / Alt+Enter",    L"Toggle fullscreen presentation" },
        };
        for (int i = 0; i < 5; ++i) {
            int hy = 402 + i * 30;
            draw_round_rect(hdc, 54, hy, 180, 24, 5, COL_INPUT, RGB(0x30, 0x3b, 0x50), 1);
            draw_text_line(hdc, hk[i].first, 62, hy, 164, 24, COL_BLUE, g_app.f_mono);
            draw_text_line(hdc, hk[i].second, 250, hy, W - 310, 24, COL_TEXT, g_app.f_norm);
        }
        std::wstring pinfo = L"Output directory: " + (g_app.out_dir_w.empty() ? L"(not set)" : g_app.out_dir_w);
        draw_text_line(hdc, pinfo, 38, 578, W - 210, 24, COL_TEXT_DIM, g_app.f_small);
    } else {
        draw_text_line(hdc, L"Live Build & Runtime Console", 38, 152, 320, 24, COL_TEXT_BRIGHT, g_app.f_bold);
    }

    BitBlt(hdc_out, 0, 0, W, H, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, old_bm);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

void draw_owner_button(const DRAWITEMSTRUCT* dis) {
    int id = dis->CtlID;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    RECT r = dis->rcItem;
    int w = r.right - r.left, h = r.bottom - r.top;

    COLORREF bg = COL_BTN_SEC, bd = COL_BTN_BD, fg = COL_TEXT;
    HFONT font = g_app.f_bold;

    if (id == ID_TAB_BUILD || id == ID_TAB_QOL || id == ID_TAB_CONSOLE) {
        int tab_idx = (id == ID_TAB_BUILD) ? 0 : ((id == ID_TAB_QOL) ? 1 : 2);
        bool sel = (g_app.active_tab == tab_idx);
        bg = sel ? RGB(0x1b, 0x24, 0x34) : COL_CARD;
        bd = sel ? RGB(0x2f, 0x45, 0x68) : RGB(0x22, 0x2c, 0x3c);
        fg = sel ? COL_BLUE : COL_TEXT_DIM;
    } else if (id == ID_BTN_PRIMARY) {
        bg = disabled ? COL_BTN_DIS : (g_app.building.load() ? COL_DANGER_BTN : (pressed ? RGB(0x15, 0x58, 0xc9) : COL_BLUE_BTN));
        bd = disabled ? RGB(0x22, 0x2b, 0x3b) : (g_app.building.load() ? RGB(0xf8, 0x51, 0x49) : RGB(0x38, 0xbd, 0xf8));
        fg = disabled ? COL_BTN_DISTXT : RGB(0xff, 0xff, 0xff);
        font = g_app.f_title;
    } else if (id == ID_BTN_LAUNCH) {
        bg = disabled ? COL_BTN_DIS : (pressed ? RGB(0x1f, 0x44, 0x33) : COL_GREEN_BTN);
        bd = disabled ? RGB(0x22, 0x2b, 0x3b) : RGB(0x2e, 0xa0, 0x43);
        fg = disabled ? COL_BTN_DISTXT : RGB(0x7e, 0xe7, 0x87);
    } else {
        if (disabled) { bg = COL_BTN_DIS; bd = RGB(0x22, 0x2b, 0x3b); fg = COL_BTN_DISTXT; }
        else if (pressed) { bg = RGB(0x2b, 0x36, 0x4c); }
    }

    draw_round_rect(dis->hDC, 0, 0, w, h, (id >= ID_TAB_BUILD && id <= ID_TAB_CONSOLE) ? 8 : 7, bg, bd, 1);
    std::wstring txt = get_window_text_w(dis->hwndItem);
    draw_text_line(dis->hDC, txt, 4, 0, w - 8, h, fg, font, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_app.hwnd = hwnd;
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
            DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));

            g_app.br_bg = CreateSolidBrush(COL_BG);
            g_app.br_card = CreateSolidBrush(COL_CARD);
            g_app.br_input = CreateSolidBrush(COL_INPUT);

            g_app.f_title  = CreateFontW(-19, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            g_app.f_sub    = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            g_app.f_bold   = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            g_app.f_norm   = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            g_app.f_small  = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            g_app.f_badge  = CreateFontW(-11, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            g_app.f_metric = CreateFontW(-28, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            g_app.f_mono   = CreateFontW(-12, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Consolas");

            auto mk_btn = [&](int id, const wchar_t* text, int x, int y, int w, int h) -> HWND {
                HWND b = CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                       x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(id)), nullptr, nullptr);
                SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.f_bold), TRUE);
                return b;
            };

            g_app.b_tab_build = mk_btn(ID_TAB_BUILD, L"Build & Launch", 24, 100, 148, 34);
            g_app.b_tab_qol   = mk_btn(ID_TAB_QOL, L"Saves, Cheats & Mods", 178, 100, 184, 34);
            g_app.b_tab_con   = mk_btn(ID_TAB_CONSOLE, L"Build Console", 368, 100, 138, 34);

            std::wstring def_in = detect_default_input_w();
            std::wstring def_out = (fs::path(def_in) / "recomp_output").wstring();

            g_app.e_in = CreateWindowW(L"EDIT", def_in.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                       200, 240, WIN_W - 364, 20, hwnd, reinterpret_cast<HMENU>(ID_EDIT_INPUT), nullptr, nullptr);
            SendMessageW(g_app.e_in, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.f_norm), TRUE);
            g_app.b_in = mk_btn(ID_BTN_BROWSE_IN, L"Browse…", WIN_W - 144, 233, 90, 32);

            g_app.e_out = CreateWindowW(L"EDIT", def_out.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                        200, 280, WIN_W - 364, 20, hwnd, reinterpret_cast<HMENU>(ID_EDIT_OUTPUT), nullptr, nullptr);
            SendMessageW(g_app.e_out, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.f_norm), TRUE);
            g_app.b_out = mk_btn(ID_BTN_BROWSE_OUT, L"Browse…", WIN_W - 144, 273, 90, 32);

            g_app.c_cc = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                       54, 364, 144, 140, hwnd, reinterpret_cast<HMENU>(ID_COMBO_CC), nullptr, nullptr);
            SendMessageW(g_app.c_cc, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.f_norm), TRUE);
            SendMessageW(g_app.c_cc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"GCC (MinGW-w64)"));
            SendMessageW(g_app.c_cc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Clang"));
            SendMessageW(g_app.c_cc, CB_SETCURSEL, 0, 0);

            g_app.c_opt = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                        214, 364, 174, 140, hwnd, reinterpret_cast<HMENU>(ID_COMBO_OPT), nullptr, nullptr);
            SendMessageW(g_app.c_opt, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.f_norm), TRUE);
            SendMessageW(g_app.c_opt, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"-O2 (Recommended)"));
            SendMessageW(g_app.c_opt, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"-O3 (Max Speed)"));
            SendMessageW(g_app.c_opt, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"-O1 (Fast Build)"));
            SendMessageW(g_app.c_opt, CB_SETCURSEL, 0, 0);

            g_app.e_sdl2 = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                         414, 370, WIN_W - 578, 19, hwnd, reinterpret_cast<HMENU>(ID_EDIT_SDL2), nullptr, nullptr);
            SendMessageW(g_app.e_sdl2, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.f_norm), TRUE);
            SendMessageW(g_app.e_sdl2, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Auto-detect (MSYS2/PATH)"));
            g_app.b_sdl2 = mk_btn(ID_BTN_BROWSE_SDL2, L"Browse…", WIN_W - 144, 364, 90, 30);

            g_app.b_primary  = mk_btn(ID_BTN_PRIMARY, L"Build Standalone Game (.exe)", 36, 546, WIN_W - 72, 44);
            int sw3 = (WIN_W - 72 - 140 - 20) / 2;
            g_app.b_launch   = mk_btn(ID_BTN_LAUNCH, L"Launch Game (.exe)", 36, 598, sw3, 34);
            g_app.b_open_out = mk_btn(ID_BTN_OPEN_OUT, L"Open Output Folder", 36 + sw3 + 10, 598, sw3, 34);
            g_app.b_show_con = mk_btn(ID_BTN_SHOW_CONSOLE, L"Show Console", WIN_W - 176, 598, 140, 34);

            // Tab 1 buttons
            int cw = (WIN_W - 72 - 24) / 3;
            g_app.b_open_saves  = mk_btn(ID_BTN_OPEN_SAVES, L"Open savestates/", 52, 290, cw - 32, 32);
            g_app.b_open_cheats = mk_btn(ID_BTN_OPEN_CHEATS, L"Open cheats/", 52 + cw + 12, 290, cw - 32, 32);
            g_app.b_open_mods   = mk_btn(ID_BTN_OPEN_MODS, L"Open mods/", 52 + 2 * (cw + 12), 290, cw - 32, 32);
            g_app.b_refresh_qol = mk_btn(ID_BTN_REFRESH_QOL, L"Refresh Counts", WIN_W - 180, 574, 144, 32);

            // Tab 2 controls
            g_app.b_copy_log  = mk_btn(ID_BTN_COPY_LOG, L"Copy Log", WIN_W - 234, 148, 96, 30);
            g_app.b_clear_log = mk_btn(ID_BTN_CLEAR_LOG, L"Clear", WIN_W - 128, 148, 90, 30);
            g_app.e_console = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                                            38, 188, WIN_W - 76, WIN_H - 224, hwnd, reinterpret_cast<HMENU>(ID_EDIT_CONSOLE), nullptr, nullptr);
            SendMessageW(g_app.e_console, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.f_mono), TRUE);
            SendMessageW(g_app.e_console, EM_SETLIMITTEXT, 0x7FFFFFFE, 0);

            g_app.dump_status = detect_wii_dump(def_in);
            switch_tab(0);
            refresh_qol_counts();
            refresh_buttons();
            append_console_line(L"[WiiRecomp Windows Edition] Ready (embedded runtime included).");

            if (g_app.smoke_test || !g_app.shot_dir.empty()) {
                SetTimer(hwnd, 1, 500, nullptr);
            }
            return 0;
        }
        case WM_TIMER: {
            if (wp == 1) {
                KillTimer(hwnd, 1);
                if (!g_app.shot_dir.empty()) {
                    save_hwnd_bmp(hwnd, g_app.shot_dir / "gui_win_build.bmp");
                    switch_tab(1);
                    SetTimer(hwnd, 2, 350, nullptr);
                    return 0;
                }
                if (g_app.smoke_test) {
                    std::string err;
                    std::string rt = ensure_embedded_runtime("", err);
                    if (rt.empty()) {
                        std::cerr << "WIN_GUI_SMOKE_FAIL rt_err=" << err << std::endl;
                        PostQuitMessage(1);
                        return 0;
                    }
                    std::cout << "WIN_GUI_SMOKE_OK rt=" << rt
                              << " title=" << wide_to_utf8(g_app.dump_status.title) << std::endl;
                    DestroyWindow(hwnd);
                }
            } else if (wp == 2) {
                KillTimer(hwnd, 2);
                if (!g_app.shot_dir.empty()) {
                    save_hwnd_bmp(hwnd, g_app.shot_dir / "gui_win_qol.bmp");
                    std::cout << "WIN_GUI_SHOTS_OK dir=" << g_app.shot_dir.string() << std::endl;
                }
                if (g_app.smoke_test) {
                    std::string err;
                    std::string rt = ensure_embedded_runtime("", err);
                    if (rt.empty()) {
                        std::cerr << "WIN_GUI_SMOKE_FAIL rt_err=" << err << std::endl;
                        PostQuitMessage(1);
                        return 0;
                    }
                    std::cout << "WIN_GUI_SMOKE_OK rt=" << rt
                              << " title=" << wide_to_utf8(g_app.dump_status.title) << std::endl;
                    DestroyWindow(hwnd);
                }
            }
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            int code = HIWORD(wp);
            if (id == ID_TAB_BUILD) { switch_tab(0); return 0; }
            if (id == ID_TAB_QOL) { switch_tab(1); return 0; }
            if (id == ID_TAB_CONSOLE) { switch_tab(2); return 0; }
            if (id == ID_BTN_SHOW_CONSOLE) { switch_tab(2); return 0; }
            if (id == ID_EDIT_INPUT && code == EN_CHANGE) {
                g_app.dump_status = detect_wii_dump(get_window_text_w(g_app.e_in));
                RECT r{30, 145, WIN_W - 30, 215};
                InvalidateRect(hwnd, &r, FALSE);
                return 0;
            }
            if (id == ID_EDIT_OUTPUT && code == EN_CHANGE) {
                refresh_buttons();
                refresh_qol_counts();
                return 0;
            }
            if (id == ID_BTN_BROWSE_IN) {
                std::wstring p;
                if (pick_folder_dialog(hwnd, L"Select Extracted Wii Game Folder", p)) SetWindowTextW(g_app.e_in, p.c_str());
                return 0;
            }
            if (id == ID_BTN_BROWSE_OUT) {
                std::wstring p;
                if (pick_folder_dialog(hwnd, L"Select Output Folder", p)) SetWindowTextW(g_app.e_out, p.c_str());
                return 0;
            }
            if (id == ID_BTN_BROWSE_SDL2) {
                std::wstring p;
                if (pick_folder_dialog(hwnd, L"Select MinGW-w64 SDL2 Prefix Folder", p)) SetWindowTextW(g_app.e_sdl2, p.c_str());
                return 0;
            }
            if (id == ID_BTN_PRIMARY) { start_build_thread(); return 0; }
            if (id == ID_BTN_LAUNCH) {
                std::wstring out = get_window_text_w(g_app.e_out);
                fs::path exe = fs::path(out) / "recompiled_wii_app.exe";
                ShellExecuteW(hwnd, L"open", exe.c_str(), L"--trace", out.c_str(), SW_SHOWNORMAL);
                return 0;
            }
            if (id == ID_BTN_OPEN_OUT) {
                std::wstring out = get_window_text_w(g_app.e_out);
                ShellExecuteW(hwnd, L"explore", out.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            if (id == ID_BTN_OPEN_SAVES || id == ID_BTN_OPEN_CHEATS || id == ID_BTN_OPEN_MODS) {
                const wchar_t* sub = (id == ID_BTN_OPEN_SAVES) ? L"savestates" : ((id == ID_BTN_OPEN_CHEATS) ? L"cheats" : L"mods");
                std::wstring p = (fs::path(get_window_text_w(g_app.e_out)) / sub).wstring();
                ShellExecuteW(hwnd, L"explore", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            if (id == ID_BTN_REFRESH_QOL) { refresh_qol_counts(); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
            if (id == ID_BTN_CLEAR_LOG) { SetWindowTextW(g_app.e_console, L""); return 0; }
            if (id == ID_BTN_COPY_LOG) {
                std::wstring txt = get_window_text_w(g_app.e_console);
                if (OpenClipboard(hwnd)) {
                    EmptyClipboard();
                    SIZE_T bytes = (txt.size() + 1) * sizeof(wchar_t);
                    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
                    if (hg) {
                        memcpy(GlobalLock(hg), txt.c_str(), bytes);
                        GlobalUnlock(hg);
                        SetClipboardData(CF_UNICODETEXT, hg);
                    }
                    CloseClipboard();
                }
                return 0;
            }
            break;
        }
        case WM_APP_LOG: {
            std::unique_ptr<std::wstring> s(reinterpret_cast<std::wstring*>(lp));
            if (s) append_console_line(*s);
            return 0;
        }
        case WM_APP_PROGRESS: {
            std::unique_ptr<std::wstring> s(reinterpret_cast<std::wstring*>(lp));
            g_app.progress_pct = static_cast<int>(wp);
            if (s) g_app.status_text = *s;
            RECT r{30, 445, WIN_W - 30, 540};
            InvalidateRect(hwnd, &r, FALSE);
            return 0;
        }
        case WM_APP_DONE: {
            std::unique_ptr<std::wstring> s(reinterpret_cast<std::wstring*>(lp));
            g_app.building.store(false);
            if (wp == 1) {
                g_app.progress_pct = 100;
                g_app.status_text = L"Build complete! Standalone Windows .exe ready.";
                refresh_qol_counts();
                refresh_buttons();
            } else {
                g_app.status_text = L"Build failed. See Build Console for details.";
                refresh_buttons();
                switch_tab(2);
                if (s && !s->empty()) {
                    MessageBoxW(hwnd, s->c_str(), L"Build Failed", MB_ICONERROR);
                }
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_DRAWITEM: {
            draw_owner_button(reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
            return TRUE;
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, COL_TEXT);
            SetBkColor(hdc, COL_INPUT);
            return reinterpret_cast<LRESULT>(g_app.br_input);
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            HWND ctl = reinterpret_cast<HWND>(lp);
            SetTextColor(hdc, COL_TEXT);
            if (ctl == g_app.e_console) {
                SetBkColor(hdc, COL_INPUT);
                return reinterpret_cast<LRESULT>(g_app.br_input);
            }
            SetBkColor(hdc, COL_CARD);
            return reinterpret_cast<LRESULT>(g_app.br_card);
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PRINTCLIENT:
            paint_main_window(hwnd, reinterpret_cast<HDC>(wp));
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            paint_main_window(hwnd, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY: {
            if (g_app.worker.joinable()) g_app.worker.join();
            for (HFONT f : {g_app.f_title, g_app.f_sub, g_app.f_bold, g_app.f_norm, g_app.f_small, g_app.f_badge, g_app.f_metric, g_app.f_mono})
                if (f) DeleteObject(f);
            for (HBRUSH b : {g_app.br_bg, g_app.br_card, g_app.br_input})
                if (b) DeleteObject(b);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int nCmdShow) {
    std::setlocale(LC_ALL, ".UTF8");
    SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int argc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.push_back(wide_to_utf8(wargv[i]));
    if (wargv) LocalFree(wargv);

    if (!args.empty()) {
        const std::string& first = args[0];
        if (first == "--cli") {
            std::vector<std::string> rest(args.begin() + 1, args.end());
            return run_cli_mode(rest);
        }
        if (first == "--help" || first == "-h" || first == "analyze" ||
            first == "generate" || first == "compile" || first == "build-all") {
            return run_cli_mode(args);
        }
        for (size_t i = 0; i < args.size(); ++i) {
            if (args[i] == "--smoke-test") g_app.smoke_test = true;
            else if (args[i] == "--screenshot-dir" && i + 1 < args.size()) g_app.shot_dir = args[++i];
        }
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hIconSm = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"WiiRecompWinWnd";
    wc.hbrBackground = nullptr;
    RegisterClassExW(&wc);

    RECT adj{0, 0, WIN_W, WIN_H};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&adj, style, FALSE);

    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"Wii Static Recompiler — Windows",
        style, CW_USEDEFAULT, CW_USEDEFAULT,
        adj.right - adj.left, adj.bottom - adj.top,
        nullptr, nullptr, hInst, nullptr);
    if (!hwnd) return 1;

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}
