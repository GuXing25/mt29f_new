#include "flash_test.h"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <vector>

namespace {

// Feature Register 地址，和 FlashCore 中的寄存器实现保持一致。
const std::uint8_t FEATURE_BLOCK_LOCK = 0xA0;
const std::uint8_t FEATURE_CONFIG = 0xB0;
const std::uint8_t FEATURE_STATUS = 0xC0;

// 简单断言工具：打印十六进制 got/expected，并把结果折叠进总的 ok 标志。
bool expect_equal(const char* label, std::uint32_t got, std::uint32_t expected)
{
    const bool ok = got == expected;
    std::cout << (ok ? "[OK] " : "[FAIL] ") << label
              << " got=0x" << std::hex << std::uppercase << got
              << " expected=0x" << expected << std::dec << "\n";
    return ok;
}

// 检查读回 buffer 是否全部等于同一个期望字节，适合验证整段 program/read 数据。
bool expect_all(const char* label,
                const std::vector<std::uint8_t>& data,
                std::uint8_t expected)
{
    const bool ok = std::all_of(data.begin(), data.end(),
                                [expected](std::uint8_t value) {
                                    return value == expected;
                                });
    std::cout << (ok ? "[OK] " : "[FAIL] ") << label
              << " expected byte=0x" << std::hex << std::uppercase
              << static_cast<int>(expected) << std::dec << "\n";
    return ok;
}

// 打印一行短十六进制预览，避免测试日志输出完整 page。
void print_hex_line(const char* label, const std::vector<std::uint8_t>& data)
{
    std::cout << label << "\n";
    const std::size_t n = std::min<std::size_t>(data.size(), 16);
    for (std::size_t i = 0; i < n; ++i) {
        std::cout << std::right << std::hex << std::uppercase << std::setw(2)
                  << std::setfill('0') << static_cast<int>(data[i]) << ' ';
    }
    std::cout << std::dec << std::setfill(' ') << "\n";
}

} // namespace

bool run_flash_test(FTL& ftl, const FlashConfig& cfg)
{
    bool ok = true;
    std::cout << "\n=== Run MT29F2G01 Simulation ===\n";

    // 1. 基础识别和上电默认寄存器：确认模型启动在全片锁定、ECC 开启状态。
    std::vector<std::uint8_t> id(2, 0x00);
    ftl.read_id(id);
    print_hex_line("[数据] READ ID:", id);
    ok &= expect_equal("Manufacturer ID", id[0], 0x2C);
    ok &= expect_equal("Device ID", id[1], 0x24);

    const std::uint8_t a0_default = ftl.get_features(FEATURE_BLOCK_LOCK);
    const std::uint8_t b0_default = ftl.get_features(FEATURE_CONFIG);
    ok &= expect_equal("A0h default block lock", a0_default, cfg.block_lock_default);
    ok &= expect_equal("B0h default configuration", b0_default, cfg.config_default);

    const std::uint32_t test_block = 64;
    const std::uint32_t test_page = test_block * cfg.pages_per_block;
    const std::uint32_t second_page = test_page + 1;

    // 2. 默认块保护生效：未解锁时尝试 program，应该置 P_Fail。
    std::vector<std::uint8_t> probe(16, 0x11);
    ftl.write_enable();
    ftl.program_load(0, probe);
    ftl.program_execute(test_page);
    ok &= expect_equal("Locked block program sets P_Fail",
                       static_cast<std::uint8_t>(ftl.get_features(FEATURE_STATUS) & 0x08),
                       0x08);

    // 3. 解锁后进行块擦除，再写入一整段数据并读回。
    ftl.set_features(FEATURE_BLOCK_LOCK, 0x00);
    ok &= expect_equal("A0h unlock all blocks", ftl.get_features(FEATURE_BLOCK_LOCK), 0x00);

    ftl.write_enable();
    ftl.block_erase(test_block);

    std::vector<std::uint8_t> data256(256, 0x5A);
    ftl.write_enable();
    ftl.program_load(0, data256);
    ftl.program_execute(test_page);

    ftl.page_read(test_page);
    std::vector<std::uint8_t> read256(256, 0x00);
    ftl.read_from_cache(0, read256, EventType::READ_FROM_CACHE_X1);
    ok &= expect_all("Program/read 0x5A", read256, 0x5A);

    // 4. Random Program Load 模拟 partial program，NAND 写入只能从 1 变 0，
    // 因此 0x5A & 0xF0 应读回 0x50。
    std::vector<std::uint8_t> patch16(16, 0xF0);
    ftl.write_enable();
    ftl.program_load(0, patch16, true);
    ftl.program_execute(test_page);
    ftl.page_read(test_page);
    std::vector<std::uint8_t> patched16(16, 0x00);
    ftl.read_from_cache(0, patched16, EventType::READ_FROM_CACHE_X1);
    ok &= expect_all("Random partial program uses NAND old&new", patched16, 0x50);

    // 5. ECC 开启时禁止用户写入 0x840..0x87F 的 ECC spare 区，应置 P_Fail。
    std::vector<std::uint8_t> ecc_area(16, 0x00);
    ftl.write_enable();
    ftl.program_load(0x840, ecc_area);
    ftl.program_execute(second_page);
    ok &= expect_equal("ECC spare write prohibition sets P_Fail",
                       static_cast<std::uint8_t>(ftl.get_features(FEATURE_STATUS) & 0x08),
                       0x08);

    // 6. 验证 x4 program load 和 quad IO cache read 的基本数据通路。
    std::vector<std::uint8_t> quad_data(128, 0x3C);
    ftl.write_enable();
    ftl.program_load(0, quad_data, false, true);
    ftl.program_execute(second_page);

    ftl.page_read(second_page);
    std::vector<std::uint8_t> quad_read(128, 0x00);
    ftl.read_from_cache(0, quad_read, EventType::READ_FROM_CACHE_QUAD_IO);
    ok &= expect_all("x4 program/read", quad_read, 0x3C);

    // 7. 验证 cache read pipeline：random 先把下一页放进 data register，
    // last 再把 data register 转移到 cache register。
    ftl.page_read(test_page);
    std::vector<std::uint8_t> cache_before_random(16, 0x00);
    ftl.read_from_cache(0, cache_before_random, EventType::READ_FROM_CACHE_X1);
    ok &= expect_all("Cache before random read", cache_before_random, 0x50);

    ftl.read_page_cache_random(second_page);
    ftl.read_page_cache_last();
    std::vector<std::uint8_t> cache_after_last(16, 0x00);
    ftl.read_from_cache(0, cache_after_last, EventType::READ_FROM_CACHE_X1);
    ok &= expect_all("READ PAGE CACHE LAST exposes next page", cache_after_last, 0x3C);

    // 8. CFG[2:0]=010 进入参数/唯一 ID/OTP 模式，page 1 应返回 ONFI 参数页。
    ftl.set_features(FEATURE_CONFIG, 0x50);
    ftl.page_read(1);
    std::vector<std::uint8_t> signature(4, 0x00);
    ftl.read_from_cache(0, signature, EventType::READ_FROM_CACHE_X1);
    ok &= expect_equal("Parameter page signature O", signature[0], 0x4F);
    ok &= expect_equal("Parameter page signature N", signature[1], 0x4E);
    ok &= expect_equal("Parameter page signature F", signature[2], 0x46);
    ok &= expect_equal("Parameter page signature I", signature[3], 0x49);

    // 9. OTP 页同样遵循 NAND 与写入规则和 partial program 次数限制。
    std::vector<std::uint8_t> otp_data(32, 0xA5);
    ftl.write_enable();
    ftl.program_load(0, otp_data);
    ftl.program_execute(2);
    ftl.page_read(2);
    std::vector<std::uint8_t> otp_read(32, 0x00);
    ftl.read_from_cache(0, otp_read, EventType::READ_FROM_CACHE_X1);
    ok &= expect_all("OTP page program/read", otp_read, 0xA5);

    // 10. Reset 只清 CFG 模式位，A0h 块锁寄存器保持当前值。
    ftl.set_features(FEATURE_CONFIG, 0x10);
    ftl.reset();
    ok &= expect_equal("A0h remains unlocked after reset",
                       ftl.get_features(FEATURE_BLOCK_LOCK),
                       0x00);
    ok &= expect_equal("B0h keeps ECC and clears CFG after reset",
                       ftl.get_features(FEATURE_CONFIG),
                       0x10);

    return ok;
}
