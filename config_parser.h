#ifndef CONFIG_PARSER_H
#define CONFIG_PARSER_H

#include <cstdint>
#include <string>

// MT29F2G01ABAGDWB-IT:G SPI NAND 的模型配置。
// 这些字段集中描述仿真器真正使用的阵列组织、时序、上电默认状态和约束参数；
// 它们不是完整数据手册的逐项复刻，而是 FlashCore 执行命令时的行为边界。
struct FlashConfig {
    // 芯片名称和后端阵列文件。storage_file 用普通二进制文件模拟整片 NAND。
    std::string chip_name = "MT29F2G01ABAGDWB-IT:G";
    std::string storage_file = "mt29f_new_storage.bin";

    // 页/块/plane 几何参数。page_size = main_size + spare_size。
    int page_size = 2176;          // 2048-byte data area + 128-byte spare area
    int main_size = 2048;
    int spare_size = 128;
    int pages_per_block = 64;
    int planes = 2;
    int blocks_per_plane = 1024;
    int blocks = 2048;
    int total_pages = 131072;

    // NAND 可靠性和限制参数。
    // bad_block_marker_column 指向 spare 区坏块标记位置；
    // max_partial_programs 限制同一页擦除后最多追加编程的次数。
    int bad_block_marker_column = 2048;
    int max_partial_programs = 4;
    int guaranteed_valid_blocks = 8;
    int max_bad_blocks = 40;
    int max_permanent_lock_blocks = 48;

    // 接口频率和关键操作时序，单位为微秒。
    // use_max_time=true 时，读/写/擦除/cache busy 等路径使用最大时序。
    double f_clock_mhz = 133.0;
    double f_dual_quad_io_mhz = 108.0;
    double t_power_init_us = 1250.0;
    double t_write_inhibit_guard_us = 250.0;
    double t_read_ecc_off_us = 25.0;
    double t_read_ecc_on_us = 46.0;
    double t_read_ecc_on_max_us = 70.0;
    double t_prog_ecc_off_us = 200.0;
    double t_prog_ecc_on_us = 220.0;
    double t_prog_max_us = 600.0;
    double t_erase_us = 2000.0;
    double t_erase_max_us = 10000.0;
    double t_rcbsy_ecc_off_us = 5.0;
    double t_rcbsy_ecc_on_us = 40.0;
    double t_rcbsy_ecc_on_max_us = 50.0;
    double t_reset_read_ecc_off_us = 30.0;
    double t_reset_prog_ecc_off_us = 35.0;
    double t_reset_erase_ecc_off_us = 525.0;
    double t_reset_read_ecc_on_us = 75.0;
    double t_reset_prog_ecc_on_us = 80.0;
    double t_reset_erase_ecc_on_us = 570.0;

    // 运行策略开关。
    // reset_storage_on_start=true 会在启动时重新创建全 0xFF 阵列文件，便于可重复测试。
    bool ecc_enable = true;
    bool use_max_time = false;
    bool reset_storage_on_start = true;
    bool wp_pin_low = false;

    // Feature Register 的上电默认值。
    // A0h 默认全片锁定；B0h 默认 ECC 开启且 CFG[2:0]=000；D0h 用于 die select。
    std::uint8_t block_lock_default = 0x7C; // BP[3:0]=1111, TB=1, all blocks locked
    std::uint8_t config_default = 0x10;     // ECC_EN=1, CFG[2:0]=000 normal mode
    std::uint8_t die_select_default = 0x00;
};

// 读取文本配置并补齐 page_size、blocks、total_pages 等派生字段。
// 未识别键会被忽略，方便配置文件为未来模型扩展预留字段。
FlashConfig load_config(const std::string& filename);

// 打印启动配置快照，便于确认仿真当前使用的是哪组几何和时序参数。
void print_config(const FlashConfig& cfg, const std::string& filename);

#endif
