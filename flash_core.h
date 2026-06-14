#ifndef FLASH_CORE_H
#define FLASH_CORE_H

#include "flash_event.h"
#include "flash_hardware.h"

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

class FlashCore {
public:
    FlashCore(FlashChip& chip, const FlashConfig& cfg);
    ~FlashCore();

    // 执行一条抽象 Flash 命令，是所有读写擦、寄存器访问和等待事件的统一入口。
    void execute(FlashEvent& event);

    double get_time() const;
    bool is_busy() const;

    // 读取 Feature Register 的当前值。address 对应 A0h/B0h/C0h/D0h。
    std::uint8_t feature(std::uint8_t address) const;
    std::uint8_t status() const;

private:
    // 当前正在模拟的内部操作类型，用于 reset 时选择不同 tRST 时序。
    enum class ActiveOperation {
        NONE,
        READ,
        PROGRAM,
        ERASE,
        CACHE_READ,
        RESET
    };

    FlashChip& chip_;
    FlashConfig cfg_;

    // 用后端文件保存完整 NAND 阵列，避免把数百 MiB 内容常驻内存。
    std::fstream storage_;

    // MT29F 的读写路径包含 cache register 和 data register 两级寄存器。
    // PAGE READ 把阵列页装入 cache register；cache random read 会先装入 data register。
    std::vector<std::uint8_t> cache_register_;
    std::vector<std::uint8_t> data_register_;
    bool cache_valid_ = false;
    bool data_register_valid_ = false;
    std::uint32_t cache_page_ = 0;
    std::uint32_t data_register_page_ = 0;
    bool program_buffer_dirty_ = false;
    bool program_load_ecc_area_violation_ = false;

    // 仿真时钟采用同步推进模型：命令执行时直接把 current_time_us_ 增加相应时序。
    double current_time_us_ = 0.0;
    ActiveOperation active_operation_ = ActiveOperation::NONE;

    // Feature Registers：A0h block lock、B0h configuration、C0h status、D0h die select。
    std::uint8_t block_lock_reg_ = 0;
    std::uint8_t config_reg_ = 0;
    std::uint8_t status_reg_ = 0;
    std::uint8_t die_select_reg_ = 0;

    // OTP/参数页/唯一 ID 模式相关状态。cfg_mode()==2 时 row address 0/1/2..11
    // 分别映射到唯一 ID、参数页和 10 个 OTP 页。
    bool otp_locked_ = false;
    bool permanent_lock_disabled_ = false;
    std::vector<std::vector<std::uint8_t> > otp_pages_;
    std::vector<int> otp_program_count_;

    void init_storage();
    void close_storage();
    void initialize_power_up_state();
    void reset_volatile_state(bool power_cycle);

    // 上电时扫描每个 block 第一页 spare 区的坏块标记，并同步到 Block::factory_bad。
    void scan_bad_blocks();

    // 阵列地址换算工具。
    std::uint64_t array_size_bytes() const;
    std::uint64_t page_offset(std::uint32_t page_addr) const;
    std::uint32_t block_of_page(std::uint32_t page_addr) const;
    std::uint32_t page_in_block(std::uint32_t page_addr) const;

    void read_storage_page(std::uint32_t page_addr, std::vector<std::uint8_t>& out);
    void write_storage_page(std::uint32_t page_addr, const std::vector<std::uint8_t>& in);
    void erase_storage_block(std::uint32_t block_addr);

    // 根据当前 CFG 模式选择真实阵列、参数页、唯一 ID 或 OTP 页作为读源。
    void load_read_source_page(std::uint32_t page_addr, std::vector<std::uint8_t>& out);
    void build_parameter_page(std::vector<std::uint8_t>& out) const;
    void build_unique_id_page(std::vector<std::uint8_t>& out) const;

    // 时序和忙闲状态维护。
    void advance_time(double delta_us);
    void set_busy(double duration_us, ActiveOperation operation, bool crbsy = false);
    void clear_busy(bool clear_crbsy);
    double page_read_time() const;
    double program_time() const;
    double erase_time() const;
    double rcbsy_time() const;
    double reset_time() const;

    // 状态寄存器和保护检查辅助函数。
    bool require_wel(const char* op_name);
    void set_wel(bool enabled);
    void clear_fail_bits(bool clear_program, bool clear_erase);
    void set_program_fail();
    void set_erase_fail();
    void set_ecc_status(std::uint8_t ecc);
    int cfg_mode() const;
    bool ecc_enabled() const;
    bool hardware_blocks_lock_changes() const;
    bool is_volatile_locked(std::uint32_t block_addr) const;
    bool is_block_protected(std::uint32_t block_addr) const;
    bool touches_ecc_area(std::uint16_t column, std::size_t length) const;

    // 各类命令处理函数。命令语义集中在这里，FTL 和 FlashEvent 只负责封装输入。
    void handle_reset();
    void handle_get_features(FlashEvent& event);
    void handle_set_features(FlashEvent& event);
    void handle_read_id(FlashEvent& event);
    void handle_write_enable();
    void handle_write_disable();
    void handle_page_read(FlashEvent& event);
    void handle_read_page_cache_random(FlashEvent& event);
    void handle_read_page_cache_last();
    void handle_read_from_cache(FlashEvent& event);
    void handle_program_load(FlashEvent& event, bool random_load, bool quad_load);
    void handle_program_execute(FlashEvent& event);
    void handle_block_erase(FlashEvent& event);
    void handle_permanent_block_lock(FlashEvent& event);
    void handle_wait(FlashEvent& event);

    void print_data_preview(const std::string& label,
                            const std::vector<std::uint8_t>& data,
                            std::size_t length) const;
};

#endif
