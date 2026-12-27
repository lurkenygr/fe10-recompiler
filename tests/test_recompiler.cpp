#include "recomp/pipeline.hpp"
#include "recomp/ppc_decoder.hpp"
#include "recomp/dump_scanner.hpp"
#include "recomp/cfg_builder.hpp"
#include "recomp/lifter.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::cerr << "CHECK FAILED at line " << __LINE__ << ": " #cond << std::endl; \
        std::exit(1); \
    } \
} while (0)

namespace fs = std::filesystem;

namespace {

void push_be32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}

// PPC instruction encoders for synthetic test DOL
constexpr uint32_t insn_addi(uint32_t rd, uint32_t ra, int16_t imm) {
    return (14u << 26) | (rd << 21) | (ra << 16) | (static_cast<uint16_t>(imm));
}
constexpr uint32_t insn_addis(uint32_t rd, uint32_t ra, int16_t imm) {
    return (15u << 26) | (rd << 21) | (ra << 16) | (static_cast<uint16_t>(imm));
}
constexpr uint32_t insn_add(uint32_t rd, uint32_t ra, uint32_t rb, bool rc = false) {
    return (31u << 26) | (rd << 21) | (ra << 16) | (rb << 11) | (266u << 1) | (rc ? 1u : 0u);
}
constexpr uint32_t insn_mulli(uint32_t rd, uint32_t ra, int16_t imm) {
    return (7u << 26) | (rd << 21) | (ra << 16) | (static_cast<uint16_t>(imm));
}
constexpr uint32_t insn_ori(uint32_t ra, uint32_t rs, uint16_t imm) {
    return (24u << 26) | (rs << 21) | (ra << 16) | imm;
}
constexpr uint32_t insn_cmplwi(uint32_t ra, uint16_t imm) {
    return (10u << 26) | (0u << 21) | (ra << 16) | imm;
}
constexpr uint32_t insn_rlwinm(uint32_t ra, uint32_t rs, uint32_t sh, uint32_t mb, uint32_t me) {
    return (21u << 26) | (rs << 21) | (ra << 16) | (sh << 11) | (mb << 6) | (me << 1);
}
constexpr uint32_t insn_lwz(uint32_t rd, int16_t d, uint32_t ra) {
    return (32u << 26) | (rd << 21) | (ra << 16) | (static_cast<uint16_t>(d));
}
constexpr uint32_t insn_stw(uint32_t rs, int16_t d, uint32_t ra) {
    return (36u << 26) | (rs << 21) | (ra << 16) | (static_cast<uint16_t>(d));
}
constexpr uint32_t insn_stwu(uint32_t rs, int16_t d, uint32_t ra) {
    return (37u << 26) | (rs << 21) | (ra << 16) | (static_cast<uint16_t>(d));
}
constexpr uint32_t insn_lwzx(uint32_t rd, uint32_t ra, uint32_t rb) {
    return (31u << 26) | (rd << 21) | (ra << 16) | (rb << 11) | (23u << 1);
}
constexpr uint32_t insn_mflr(uint32_t rd) {
    return (31u << 26) | (rd << 21) | (8u << 16) | (339u << 1);
}
constexpr uint32_t insn_mtlr(uint32_t rs) {
    return (31u << 26) | (rs << 21) | (8u << 16) | (467u << 1);
}
constexpr uint32_t insn_mtctr(uint32_t rs) {
    return (31u << 26) | (rs << 21) | (9u << 16) | (467u << 1);
}
constexpr uint32_t insn_mtsrr0(uint32_t rs) {
    return (31u << 26) | (rs << 21) | (26u << 16) | (467u << 1);
}
constexpr uint32_t insn_blr() { return 0x4E800020u; }
constexpr uint32_t insn_rfi() { return (19u << 26) | (50u << 1); }
constexpr uint32_t insn_bctr() { return 0x4E800420u; }
constexpr uint32_t insn_bctrl() { return 0x4E800421u; }
constexpr uint32_t insn_bl(uint32_t pc, uint32_t target) {
    int32_t disp = static_cast<int32_t>(target) - static_cast<int32_t>(pc);
    return (18u << 26) | (static_cast<uint32_t>(disp) & 0x03FFFFFCu) | 1u;
}
constexpr uint32_t insn_b(uint32_t pc, uint32_t target) {
    int32_t disp = static_cast<int32_t>(target) - static_cast<int32_t>(pc);
    return (18u << 26) | (static_cast<uint32_t>(disp) & 0x03FFFFFCu);
}
constexpr uint32_t insn_bgt(uint32_t pc, uint32_t target) {
    // BO=12 (branch if CR bit == 1), BI=1 (CR0 GT)
    int32_t disp = static_cast<int32_t>(target) - static_cast<int32_t>(pc);
    return (16u << 26) | (12u << 21) | (1u << 16) | (static_cast<uint32_t>(disp) & 0xFFFCu);
}

void write_synthetic_dol(const fs::path& dol_path, const fs::path& map_path) {
    // Layout:
    // .text0 at 0x80004000 (code)
    // .data0 at 0x80010000 (contains jump table of 4 cases + callback pointer)
    const uint32_t text_addr = 0x80004000u;
    const uint32_t data_addr = 0x80010000u;

    // Function 1 (entry): 0x80004000
    //   stwu r1, -16(r1)
    //   mflr r0
    //   stw  r0, 20(r1)
    //   li   r3, 2            (switch index = 2 -> case 2 yields 30)
    //   bl   switch_fn        (0x80004038)
    //   lis  r4, 0x8000       (call indirect_fn via bctrl!)
    //   ori  r4, r4, 0x40A0
    //   mtctr r4
    //   mr/save r3 in r5 -> addi r5, r3, 0
    //   bctrl                 (indirect_fn takes r3=30, adds 12 -> 42!)
    //   lwz  r0, 20(r1)
    //   mtlr r0
    //   addi r1, r1, 16
    //   blr
    //
    // Function 2 (switch_fn): 0x80004038
    //   cmplwi r3, 3
    //   bgt  default_case     (0x80004088)
    //   rlwinm r4, r3, 2, 0, 29
    //   lis  r5, 0x8001
    //   lwzx r6, r5, r4
    //   mtctr r6
    //   bctr
    //   case0 (0x80004054): li r3, 10; b end_sw
    //   case1 (0x8000405C): li r3, 20; b end_sw
    //   case2 (0x80004064): li r3, 30; b end_sw
    //   case3 (0x8000406C): li r3, 40; b end_sw
    //   default (0x80004074): li r3, 99
    //   end_sw (0x80004078): blr
    //
    // Function 3 (indirect_fn): 0x800040A0 (placed at 0x800040A0 with NOP padding)
    //   stwu r1, -16(r1)
    //   addi r3, r3, 12
    //   addi r1, r1, 16
    //   blr

    std::vector<uint32_t> words;
    auto pc_here = [&]() { return text_addr + static_cast<uint32_t>(words.size() * 4); };

    // entry @ 0x80004000
    words.push_back(insn_stwu(1, -16, 1));        // 0x80004000
    words.push_back(insn_mflr(0));                // 0x80004004
    words.push_back(insn_stw(0, 20, 1));          // 0x80004008
    words.push_back(insn_addi(3, 0, 2));          // 0x8000400C: r3 = 2
    words.push_back(insn_bl(pc_here(), 0x80004038u)); // 0x80004010: bl switch_fn
    words.push_back(insn_addis(4, 0, static_cast<int16_t>(0x8000))); // 0x80004014
    words.push_back(insn_ori(4, 4, 0x40A0u));     // 0x80004018: r4 = 0x800040A0
    words.push_back(insn_mtctr(4));               // 0x8000401C
    words.push_back(insn_bctrl());                // 0x80004020: bctrl -> r3 = 30 + 12 = 42
    words.push_back(insn_lwz(0, 20, 1));          // 0x80004024
    words.push_back(insn_mtlr(0));                // 0x80004028
    words.push_back(insn_addi(1, 1, 16));         // 0x8000402C
    words.push_back(insn_blr());                  // 0x80004030
    words.push_back(0x60000000u);                 // 0x80004034: nop

    CHECK(pc_here() == 0x80004038u);
    // switch_fn @ 0x80004038
    words.push_back(insn_cmplwi(3, 3));           // 0x80004038
    words.push_back(insn_bgt(pc_here(), 0x80004074u)); // 0x8000403C
    words.push_back(insn_rlwinm(4, 3, 2, 0, 29)); // 0x80004040
    words.push_back(insn_addis(5, 0, static_cast<int16_t>(0x8001))); // 0x80004044
    words.push_back(insn_lwzx(6, 5, 4));          // 0x80004048
    words.push_back(insn_mtctr(6));               // 0x8000404C
    words.push_back(insn_bctr());                 // 0x80004050

    CHECK(pc_here() == 0x80004054u);
    words.push_back(insn_addi(3, 0, 10));         // 0x80004054: case 0
    words.push_back(insn_b(pc_here(), 0x80004078u));
    CHECK(pc_here() == 0x8000405Cu);
    words.push_back(insn_addi(3, 0, 20));         // 0x8000405C: case 1
    words.push_back(insn_b(pc_here(), 0x80004078u));
    CHECK(pc_here() == 0x80004064u);
    words.push_back(insn_addi(3, 0, 30));         // 0x80004064: case 2
    words.push_back(insn_b(pc_here(), 0x80004078u));
    CHECK(pc_here() == 0x8000406Cu);
    words.push_back(insn_addi(3, 0, 40));         // 0x8000406C: case 3
    words.push_back(insn_b(pc_here(), 0x80004078u));
    CHECK(pc_here() == 0x80004074u);
    words.push_back(insn_addi(3, 0, 99));         // 0x80004074: default
    CHECK(pc_here() == 0x80004078u);
    words.push_back(insn_blr());                  // 0x80004078

    while (pc_here() < 0x800040A0u) {
        words.push_back(0x60000000u);
    }
    CHECK(pc_here() == 0x800040A0u);
    // indirect_fn @ 0x800040A0 (reachable via bctrl + vtable/prologue scan!)
    // Also writes an unlifted PPC routine into .data0/MEM1 or calls dynamic stub in .data0 at 0x80010014:
    //   addi r3, r3, 8 -> 42 + 8 = 50 (0x32), blr!
    // Wait: we put dynamic code at 0x80010014 inside .data0 (not scanned as Code section!)
    // and jump to it via bctrl to prove the interpreter dispatch fallback works!
    words.push_back(insn_stwu(1, -16, 1));
    words.push_back(insn_mflr(0));
    words.push_back(insn_stw(0, 20, 1));
    words.push_back(insn_addi(3, 3, 12));         // 30 + 12 = 42
    words.push_back(insn_addis(7, 0, static_cast<int16_t>(0x8001)));
    words.push_back(insn_ori(7, 7, 0x0014u));     // 0x80010014 in .data0 (unlifted!)
    words.push_back(insn_mtctr(7));
    words.push_back(insn_bctrl());                // triggers interpreter fallback -> r3 = 42 + 8 = 50!
    words.push_back(insn_lwz(0, 20, 1));
    words.push_back(insn_mtlr(0));
    words.push_back(insn_addi(1, 1, 16));
    words.push_back(insn_blr());

    std::vector<uint8_t> text_bytes;
    for (uint32_t w : words) push_be32(text_bytes, w);

    std::vector<uint8_t> data_bytes;
    push_be32(data_bytes, 0x80004054u); // +0x00
    push_be32(data_bytes, 0x8000405Cu); // +0x04
    push_be32(data_bytes, 0x80004064u); // +0x08
    push_be32(data_bytes, 0x8000406Cu); // +0x0C
    push_be32(data_bytes, 0x800040A0u); // +0x10 (vtable ptr)
    // Unlifted dynamic PPC code at 0x80010014:
    push_be32(data_bytes, insn_addi(3, 3, 8)); // +0x14: r3 += 8
    push_be32(data_bytes, insn_blr());         // +0x18: blr

    uint32_t text_off = 0x100u;
    uint32_t data_off = text_off + static_cast<uint32_t>(text_bytes.size());

    std::vector<uint8_t> dol(0x100, 0);
    auto set_be32 = [&](size_t off, uint32_t v) {
        dol[off + 0] = static_cast<uint8_t>((v >> 24) & 0xFF);
        dol[off + 1] = static_cast<uint8_t>((v >> 16) & 0xFF);
        dol[off + 2] = static_cast<uint8_t>((v >> 8) & 0xFF);
        dol[off + 3] = static_cast<uint8_t>(v & 0xFF);
    };
    set_be32(0x00, text_off);
    set_be32(0x1C, data_off);
    set_be32(0x48, text_addr);
    set_be32(0x64, data_addr);
    set_be32(0x90, static_cast<uint32_t>(text_bytes.size()));
    set_be32(0xAC, static_cast<uint32_t>(data_bytes.size()));
    set_be32(0xD8, 0x80020000u);
    set_be32(0xDC, 0x1000u);
    set_be32(0xE0, text_addr);

    dol.insert(dol.end(), text_bytes.begin(), text_bytes.end());
    dol.insert(dol.end(), data_bytes.begin(), data_bytes.end());

    std::ofstream ofs(dol_path, std::ios::binary);
    ofs.write(reinterpret_cast<const char*>(dol.data()), static_cast<std::streamsize>(dol.size()));

    std::ofstream mfs(map_path);
    mfs << ".text section layout\n";
    mfs << "  80004000 00000038 80004000 0 __start_test\n";
    mfs << "  80004038 00000044 80004038 0 switch_dispatch_test\n";
    mfs << "  800040A0 00000030 800040A0 0 indirect_target_fn\n";
}

void test_decoder() {
    std::cout << "[Test 1] Testing PowerPC 750CL & Paired Singles decoder..." << std::endl;

    auto d1 = recomp::PpcDecoder::decode(0x80004000u, 0x9421FFF0u); // stwu r1, -16(r1)
    CHECK(d1.id == recomp::PpcInsnId::STWU && d1.rd == 1 && d1.ra == 1 && d1.simm == -16);

    auto d2 = recomp::PpcDecoder::decode(0x80004004u, 0x7C0802A6u); // mflr r0
    CHECK(d2.id == recomp::PpcInsnId::MFSPR && d2.rd == 0 && d2.spr == 8);

    auto d3 = recomp::PpcDecoder::decode(0x80004008u, 0x4E800020u); // blr
    CHECK(d3.id == recomp::PpcInsnId::BCLR && d3.is_return());

    auto d4 = recomp::PpcDecoder::decode(0x8000400Cu, 0x10011094u); // ps_sum0
    CHECK(d4.id == recomp::PpcInsnId::PS_SUM0);

    auto d5 = recomp::PpcDecoder::decode(0x80004010u, 0x10085420u); // ps_merge00
    CHECK(d5.id == recomp::PpcInsnId::PS_MERGE00);

    auto d6 = recomp::PpcDecoder::decode(0x80004014u, 0x10061FECu); // dcbz_l
    CHECK(d6.id == recomp::PpcInsnId::DCBZ_L);

    auto d7 = recomp::PpcDecoder::decode(0x80004018u, (56u << 26) | (2u << 21) | (3u << 16) | (1u << 15) | (4u << 12) | 8u);
    CHECK(d7.id == recomp::PpcInsnId::PSQ_L && d7.rd == 2 && d7.ra == 3 && d7.ps_w == 1 && d7.ps_i == 4 && d7.simm == 8);

    std::cout << "  -> Decoder assertions passed." << std::endl;
}

void test_endianness_detection() {
    std::cout << "[Test 2] Testing endianness detection on raw PPC binaries..." << std::endl;
    std::vector<uint32_t> code = {
        0x9421FFE0u, // stwu r1, -32(r1)
        0x7C0802A6u, // mflr r0
        0x90010024u, // stw r0, 36(r1)
        0x38600001u, // li r3, 1
        0x4E800020u  // blr
    };
    std::vector<uint8_t> be_bytes, le_bytes, bs16_bytes;
    for (uint32_t w : code) {
        push_be32(be_bytes, w);
        le_bytes.push_back(static_cast<uint8_t>(w & 0xFF));
        le_bytes.push_back(static_cast<uint8_t>((w >> 8) & 0xFF));
        le_bytes.push_back(static_cast<uint8_t>((w >> 16) & 0xFF));
        le_bytes.push_back(static_cast<uint8_t>((w >> 24) & 0xFF));
        bs16_bytes.push_back(static_cast<uint8_t>((w >> 16) & 0xFF));
        bs16_bytes.push_back(static_cast<uint8_t>((w >> 24) & 0xFF));
        bs16_bytes.push_back(static_cast<uint8_t>(w & 0xFF));
        bs16_bytes.push_back(static_cast<uint8_t>((w >> 8) & 0xFF));
    }
    CHECK(recomp::DumpScanner::detect_ppc_endianness(be_bytes) == recomp::Endianness::BigEndian);
    CHECK(recomp::DumpScanner::detect_ppc_endianness(le_bytes) == recomp::Endianness::LittleEndian);
    CHECK(recomp::DumpScanner::detect_ppc_endianness(bs16_bytes) == recomp::Endianness::ByteSwapped16);
    std::cout << "  -> Endianness detection assertions passed." << std::endl;
}

void test_end_to_end_pipeline() {
    std::cout << "[Test 3] Testing end-to-end DOL scan -> CFG + Jump Table -> C lift -> gcc/clang compile -> native x86_64 execution..." << std::endl;
    std::error_code ec;
    fs::path tmp_root = fs::temp_directory_path() / "wii_recomp_integration_test";
    fs::remove_all(tmp_root, ec);
    fs::path in_dir = tmp_root / "input";
    fs::path out_dir = tmp_root / "output";
    fs::create_directories(in_dir, ec);

    write_synthetic_dol(in_dir / "main.dol", in_dir / "test.map");

    recomp::PipelineConfig cfg;
    cfg.scan.input_dir = in_dir.string();
    cfg.lift.output_dir = out_dir.string();
#ifdef WII_RECOMP_RUNTIME_DIR
    cfg.lift.runtime_source_dir = WII_RECOMP_RUNTIME_DIR;
#else
    cfg.lift.runtime_source_dir = "runtime";
#endif
    cfg.lift.compiler = "gcc";
    cfg.lift.opt_level = "-O2";
    cfg.lift.target_binary_name = "test_wii_native";

    recomp::AnalysisSummary summary;
    std::string err;
    bool ok = recomp::RecompilerPipeline::analyze(cfg, summary, err, [](const std::string& m) {
        std::cout << "  " << m << std::endl;
    });
    CHECK(ok && err.empty());
    CHECK(summary.binary.entry_point == 0x80004000u);
    CHECK(summary.cfg.functions.size() == 3);
    CHECK(summary.cfg.total_jump_tables == 1);
    CHECK(summary.cfg.functions.at(0x80004038u).jump_tables.size() == 1);
    CHECK(summary.cfg.functions.at(0x80004038u).jump_tables[0].targets.size() == 4);

    recomp::LiftResult lift_res;
    ok = recomp::RecompilerPipeline::generate_c(cfg, summary, lift_res, err, [](const std::string& m) {
        std::cout << "  " << m << std::endl;
    });
    CHECK(ok && err.empty());
    CHECK(fs::exists(out_dir / "Makefile"));
    CHECK(fs::exists(out_dir / "CMakeLists.txt"));

    std::string bin_path;
    ok = recomp::RecompilerPipeline::compile_native(cfg, out_dir.string(), cfg.lift.target_binary_name,
                                                    bin_path, err, [](const std::string& m) {
                                                        std::cout << "  " << m << std::endl;
                                                    });
    CHECK(ok && err.empty());
    CHECK(fs::exists(bin_path));

    // Verify ELF64 x86_64 header
    {
        std::ifstream bfs(bin_path, std::ios::binary);
        uint8_t ehdr[20] = {};
        bfs.read(reinterpret_cast<char*>(ehdr), sizeof(ehdr));
        CHECK(ehdr[0] == 0x7F && ehdr[1] == 'E' && ehdr[2] == 'L' && ehdr[3] == 'F');
        CHECK(ehdr[4] == 2); // ELFCLASS64
        uint16_t e_machine = static_cast<uint16_t>(ehdr[18] | (ehdr[19] << 8));
        CHECK(e_machine == 62); // EM_X86_64
    }

    // Execute native compiled binary in headless mode!
    // Expected: switch(2)->30 -> bctrl indirect_fn(30)->42 -> bctrl dynamic(42)->50 (0x32), fallbacks=1!
    std::string run_cmd = "cd \"" + tmp_root.string() + "\" && \"" + bin_path + "\" --headless --trace > \"" + (tmp_root / "run.log").string() + "\" 2>&1";
    int rc = std::system(run_cmd.c_str());
    CHECK(rc == 0);

    std::ifstream rlog(tmp_root / "run.log");
    std::stringstream ss;
    ss << rlog.rdbuf();
    std::string log_str = ss.str();
    std::cout << "  Native run output: " << log_str;
    CHECK(log_str.find("r3=0x00000032") != std::string::npos);
    CHECK(log_str.find("fallbacks=1") != std::string::npos);

    fs::remove_all(tmp_root, ec);
    std::cout << "  -> End-to-end compile, jump-table dispatch, indirect bctrl, and interpreter fallback passed (r3 == 50 = 0x32)!" << std::endl;
}

void write_physical_dispatch_dol(const fs::path& data_root) {
    std::error_code ec;
    fs::create_directories(data_root / "sys", ec);
    fs::create_directories(data_root / "files", ec);

    // boot.bin (title/ID) + bi2.bin + fst.bin + sample asset
    std::vector<uint8_t> boot(0x440, 0);
    const char id[7] = "RTST01";
    const char title[] = "TestStandaloneGame";
    std::copy(id, id + 6, boot.begin());
    boot[0x18] = 0x5D; boot[0x19] = 0x1C; boot[0x1A] = 0x9E; boot[0x1B] = 0xA3;
    std::copy(title, title + sizeof(title), boot.begin() + 0x20);
    {
        std::ofstream bfs(data_root / "sys" / "boot.bin", std::ios::binary);
        bfs.write(reinterpret_cast<const char*>(boot.data()), static_cast<std::streamsize>(boot.size()));
    }
    {
        std::ofstream bi2(data_root / "sys" / "bi2.bin", std::ios::binary);
        bi2 << "BI2D";
        std::ofstream fst(data_root / "sys" / "fst.bin", std::ios::binary);
        fst << "FSTD";
        std::ofstream afs(data_root / "files" / "asset.bin", std::ios::binary);
        afs << "STANDALONE_ASSET_DATA";
    }

    const uint32_t text_addr = 0x80004000u;
    std::vector<uint32_t> words;
    auto pc_here = [&]() { return text_addr + static_cast<uint32_t>(words.size() * 4); };

    // entry @ 0x80004000: calls phys_helper @ 0x80004040 then phys_rfi_leaf @ 0x80004068
    words.push_back(insn_stwu(1, -16, 1));                 // 0x80004000
    words.push_back(insn_mflr(0));                         // 0x80004004
    words.push_back(insn_stw(0, 20, 1));                   // 0x80004008
    words.push_back(insn_bl(pc_here(), 0x80004040u));      // 0x8000400C -> r3 = 0x100
    words.push_back(insn_bl(pc_here(), 0x80004068u));      // 0x80004010 -> rfi to 0x000040A0 -> r3 = 0x123
    words.push_back(insn_lwz(0, 20, 1));                   // 0x80004014
    words.push_back(insn_mtlr(0));                         // 0x80004018
    words.push_back(insn_addi(1, 1, 16));                  // 0x8000401C
    words.push_back(insn_blr());                           // 0x80004020
    while (pc_here() < 0x80004040u) words.push_back(0x60000000u);

    // phys_helper @ 0x80004040: invokes physical MEM1 address 0x00004080 via bctrl
    CHECK(pc_here() == 0x80004040u);
    words.push_back(insn_stwu(1, -16, 1));                 // 0x80004040
    words.push_back(insn_mflr(0));                         // 0x80004044
    words.push_back(insn_stw(0, 20, 1));                   // 0x80004048
    words.push_back(insn_addi(4, 0, 0x4080));              // 0x8000404C: r4 = 0x00004080 (physical!)
    words.push_back(insn_mtctr(4));                        // 0x80004050
    words.push_back(insn_bctrl());                         // 0x80004054: -> 0x80004080 (r3 = 0x100)
    words.push_back(insn_lwz(0, 20, 1));                   // 0x80004058
    words.push_back(insn_mtlr(0));                         // 0x8000405C
    words.push_back(insn_addi(1, 1, 16));                  // 0x80004060
    words.push_back(insn_blr());                           // 0x80004064

    // phys_rfi_leaf @ 0x80004068: returns via rfi to physical MEM1 address 0x000040A0
    CHECK(pc_here() == 0x80004068u);
    words.push_back(insn_addi(5, 0, 0x40A0));              // 0x80004068: r5 = 0x000040A0 (physical!)
    words.push_back(insn_mtsrr0(5));                       // 0x8000406C
    words.push_back(insn_rfi());                           // 0x80004070: -> 0x800040A0 (r3 += 0x23 -> 0x123)
    while (pc_here() < 0x80004080u) words.push_back(0x60000000u);

    // phys_bctrl_target @ 0x80004080
    CHECK(pc_here() == 0x80004080u);
    words.push_back(insn_addi(3, 0, 0x100));               // 0x80004080
    words.push_back(insn_blr());                           // 0x80004084
    while (pc_here() < 0x800040A0u) words.push_back(0x60000000u);

    // phys_rfi_target @ 0x800040A0
    CHECK(pc_here() == 0x800040A0u);
    words.push_back(insn_addi(3, 3, 0x23));                // 0x800040A0 -> 0x123
    words.push_back(insn_blr());                           // 0x800040A4

    std::vector<uint8_t> text_bytes;
    for (uint32_t w : words) push_be32(text_bytes, w);

    std::vector<uint8_t> dol(0x100, 0);
    auto set_be32 = [&](size_t off, uint32_t v) {
        dol[off + 0] = static_cast<uint8_t>((v >> 24) & 0xFF);
        dol[off + 1] = static_cast<uint8_t>((v >> 16) & 0xFF);
        dol[off + 2] = static_cast<uint8_t>((v >> 8) & 0xFF);
        dol[off + 3] = static_cast<uint8_t>(v & 0xFF);
    };
    set_be32(0x00, 0x100u);
    set_be32(0x48, text_addr);
    set_be32(0x90, static_cast<uint32_t>(text_bytes.size()));
    set_be32(0xD8, 0x80020000u);
    set_be32(0xDC, 0x400u);
    set_be32(0xE0, text_addr);
    dol.insert(dol.end(), text_bytes.begin(), text_bytes.end());

    std::ofstream ofs(data_root / "sys" / "main.dol", std::ios::binary);
    ofs.write(reinterpret_cast<const char*>(dol.data()), static_cast<std::streamsize>(dol.size()));

    std::ofstream mfs(data_root / "test_phys.map");
    mfs << ".text section layout\n";
    mfs << "  80004000 00000040 80004000 0 __start_phys\n";
    mfs << "  80004040 00000028 80004040 0 phys_helper\n";
    mfs << "  80004068 00000018 80004068 0 phys_rfi_leaf\n";
    mfs << "  80004080 00000020 80004080 0 phys_bctrl_target\n";
    mfs << "  800040A0 00000020 800040A0 0 phys_rfi_target\n";
}

void test_physical_dispatch_and_standalone_packaging() {
    std::cout << "[Test 4] Testing physical address dispatch (bctrl/rfi), controls.ini, SDL bundling, and standalone execution..." << std::endl;
    std::error_code ec;
    fs::path tmp_root = fs::temp_directory_path() / "wii_recomp_standalone_test";
    fs::remove_all(tmp_root, ec);
    fs::path in_dir = tmp_root / "game_dump";
    fs::path out_dir = tmp_root / "standalone_out";

    write_physical_dispatch_dol(in_dir);

    recomp::PipelineConfig cfg;
    cfg.scan.input_dir = in_dir.string();
    cfg.scan.symbol_map_path = (in_dir / "test_phys.map").string();
    cfg.lift.output_dir = out_dir.string();
#ifdef WII_RECOMP_RUNTIME_DIR
    cfg.lift.runtime_source_dir = WII_RECOMP_RUNTIME_DIR;
#else
    cfg.lift.runtime_source_dir = "runtime";
#endif
    cfg.lift.compiler = "gcc";
    cfg.lift.opt_level = "-O2";
    cfg.lift.target_binary_name = "standalone_app";

    recomp::AnalysisSummary summary;
    std::string err;
    CHECK(recomp::RecompilerPipeline::analyze(cfg, summary, err) && err.empty());
    CHECK(summary.binary.game_id == "RTST01");

    recomp::LiftResult lift_res;
    CHECK(recomp::RecompilerPipeline::generate_c(cfg, summary, lift_res, err) && err.empty());

    std::string bin_path;
    CHECK(recomp::RecompilerPipeline::compile_native(cfg, out_dir.string(), cfg.lift.target_binary_name, bin_path, err) && err.empty());

    // Verify self-contained standalone output contents
    CHECK(fs::exists(bin_path));
    CHECK(fs::exists(out_dir / "game_image.bin"));
    CHECK(fs::exists(out_dir / "controls.ini"));
    CHECK(fs::exists(out_dir / "sys" / "boot.bin"));
    CHECK(fs::exists(out_dir / "sys" / "bi2.bin"));
    CHECK(fs::exists(out_dir / "sys" / "fst.bin"));
    CHECK(fs::exists(out_dir / "files" / "asset.bin"));
    CHECK(!fs::is_symlink(out_dir / "files")); // < 128 MiB dump must be copied directly
    CHECK(fs::exists(out_dir / "lib" / "libSDL2-2.0.so.0"));

    // Verify generated recomp_image.c contains no hardcoded host workspace paths
    {
        std::ifstream ifs(out_dir / "src" / "recomp_image.c");
        std::stringstream ss;
        ss << ifs.rdbuf();
        CHECK(ss.str().find(tmp_root.string()) == std::string::npos);
    }

    // Run standalone binary from neutral '/' directory to prove zero CWD or source dependencies
    std::string run_cmd = "cd / && \"" + bin_path + "\" --headless --trace > \"" + (tmp_root / "run.log").string() + "\" 2>&1";
    CHECK(std::system(run_cmd.c_str()) == 0);
    {
        std::ifstream rlog(tmp_root / "run.log");
        std::stringstream ss;
        ss << rlog.rdbuf();
        std::string log_str = ss.str();
        std::cout << "  Standalone physical-dispatch output: " << log_str;
        CHECK(log_str.find("r3=0x00000123") != std::string::npos);
        CHECK(log_str.find("fallbacks=0") != std::string::npos);
    }

    // Compile and run tiny runtime unit test verifying controls.ini parsing and 4-port SI PAD MMIO
    fs::path hw_test_c = tmp_root / "test_hw.c";
    fs::path hw_test_bin = tmp_root / "test_hw";
    {
        std::ofstream hfs(hw_test_c);
        hfs << "#include \"wii_hw.h\"\n"
            << "#include <assert.h>\n"
            << "#include <stdio.h>\n"
            << "int main(void) {\n"
            << "    WiiHwConfig cfg = {0};\n"
            << "    cfg.headless = 1;\n"
            << "    cfg.width = 640; cfg.height = 480;\n"
            << "    cfg.controls_ini_path = \"" << (out_dir / "controls.ini").string() << "\";\n"
            << "    wii_hw_init(&cfg);\n"
            << "    assert(wii_hw_load_controls_ini(cfg.controls_ini_path) == 1);\n"
            << "    assert(wii_hw_get_controller_count() >= 0);\n"
            << "    assert(wii_hw_get_wpad_buttons(0) == 0u);\n"
            << "    assert(wii_hw_get_classic_buttons(0) == 0u);\n"
            << "    wii_mmio_write32(NULL, 0xCC006480u, 0x00000000u);\n"
            << "    wii_mmio_write32(NULL, 0xCC006434u, 0x00000001u);\n"
            << "    assert(wii_mmio_read32(NULL, 0xCC006480u) == 0x09000000u);\n"
            << "    assert(wii_mmio_read32(NULL, 0xCC006404u) == 0x00008080u);\n"
            << "    assert(wii_mmio_read32(NULL, 0xCC006408u) == 0x80800000u);\n"
            << "    wii_hw_shutdown();\n"
            << "    printf(\"HW_CTRL_SI_OK\\n\");\n"
            << "    return 0;\n"
            << "}\n";
    }
    std::string cc_hw = "gcc -std=c11 -O2 -I\"" + (out_dir / "runtime" / "include").string() + "\" \"" +
                        hw_test_c.string() + "\" \"" + (out_dir / "build" / "runtime" / "src" / "wii_hw_sdl_gl.o").string() +
                        "\" \"" + (out_dir / "build" / "runtime" / "src" / "wii_memory.o").string() +
                        "\" \"" + (out_dir / "build" / "src" / "recomp_image.o").string() +
                        "\" $(pkg-config --libs sdl2 gl) -lm -lpthread -o \"" + hw_test_bin.string() + "\"";
    CHECK(std::system(cc_hw.c_str()) == 0);
    std::string run_hw = "cd \"" + tmp_root.string() + "\" && \"" + hw_test_bin.string() + "\" > \"" + (tmp_root / "hw.log").string() + "\" 2>&1";
    CHECK(std::system(run_hw.c_str()) == 0);
    {
        std::ifstream hlog(tmp_root / "hw.log");
        std::stringstream ss;
        ss << hlog.rdbuf();
        CHECK(ss.str().find("HW_CTRL_SI_OK") != std::string::npos);
    }

    fs::remove_all(tmp_root, ec);
    std::cout << "  -> Physical bctrl/rfi normalization, controls.ini, SI 4-port PAD, and standalone bundling passed!" << std::endl;
}

} // namespace

int main() {
    test_decoder();
    test_endianness_detection();
    test_end_to_end_pipeline();
    test_physical_dispatch_and_standalone_packaging();
    std::cout << "\nALL RECOMPILER TESTS PASSED!" << std::endl;
    return 0;
}
