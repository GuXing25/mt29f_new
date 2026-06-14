#include "flash_core.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace {

// Feature Register 地址。MT29F 使用 GET/SET FEATURES 访问这些 1 字节寄存器。
const std::uint8_t FEATURE_BLOCK_LOCK = 0xA0;
const std::uint8_t FEATURE_CONFIG = 0xB0;
const std::uint8_t FEATURE_STATUS = 0xC0;
const std::uint8_t FEATURE_DIE_SELECT = 0xD0;

// Status Register(C0h) 位定义。
// OIP 表示内部操作进行中，WEL 表示写使能锁存；
// P_FAIL/E_FAIL 分别记录最近一次 program/erase 失败；
// ECC_MASK 预留 ECC 结果位，CRBSY 用于 cache read busy。
const std::uint8_t STATUS_CRBSY = 0x80;
const std::uint8_t STATUS_ECC_MASK = 0x70;
const std::uint8_t STATUS_P_FAIL = 0x08;
const std::uint8_t STATUS_E_FAIL = 0x04;
const std::uint8_t STATUS_WEL = 0x02;
const std::uint8_t STATUS_OIP = 0x01;

// Block Lock Register(A0h) 中和硬件写保护相关的位。
const std::uint8_t BLOCK_LOCK_BRWD = 0x80;
const std::uint8_t BLOCK_LOCK_WP_HOLD_DISABLE = 0x02;

// Configuration Register(B0h) 位定义。CFG[2:0] 用于切换普通阵列、OTP/参数页等模式。
const std::uint8_t CONFIG_CFG2 = 0x80;
const std::uint8_t CONFIG_CFG1 = 0x40;
const std::uint8_t CONFIG_LOT_EN = 0x20;
const std::uint8_t CONFIG_ECC_EN = 0x10;
const std::uint8_t CONFIG_CFG0 = 0x02;

// 日志中把 double 微秒值四舍五入成整数，方便观察事件时间线。
long long us(double value)
{
    return static_cast<long long>(value + 0.5);
}

// ONFI 参数页使用小端字段，这两个工具负责安全写入 16/32 位值。
void put_le16(std::vector<std::uint8_t>& out, std::size_t pos, std::uint16_t value)
{
    if (pos + 1 >= out.size()) {
        return;
    }
    out[pos] = static_cast<std::uint8_t>(value & 0xFF);
    out[pos + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
}

void put_le32(std::vector<std::uint8_t>& out, std::size_t pos, std::uint32_t value)
{
    if (pos + 3 >= out.size()) {
        return;
    }
    out[pos] = static_cast<std::uint8_t>(value & 0xFF);
    out[pos + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    out[pos + 2] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
    out[pos + 3] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
}

} // namespace

FlashCore::FlashCore(FlashChip& chip, const FlashConfig& cfg)
    : chip_(chip),
      cfg_(cfg),
      // cache/data register 大小等于完整页大小，包含 main + spare。
      cache_register_(static_cast<std::size_t>(cfg.page_size), 0xFF),
      data_register_(static_cast<std::size_t>(cfg.page_size), 0xFF),
      block_lock_reg_(cfg.block_lock_default),
      config_reg_(cfg.config_default),
      die_select_reg_(cfg.die_select_default),
      otp_pages_(10, std::vector<std::uint8_t>(static_cast<std::size_t>(cfg.page_size), 0xFF)),
      otp_program_count_(10, 0)
{
    // 构造时完成三件事：挂载/创建阵列文件、扫描坏块、执行上电初始化。
    init_storage();
    scan_bad_blocks();
    initialize_power_up_state();
}

FlashCore::~FlashCore()
{
    close_storage();
}

void FlashCore::close_storage()
{
    // 显式 flush，避免仿真结束时最近一次写页还停留在文件缓冲中。
    if (storage_.is_open()) {
        storage_.flush();
        storage_.close();
    }
}

std::uint64_t FlashCore::array_size_bytes() const
{
    // 完整阵列大小 = 总页数 * 每页(main+spare)字节数。
    return static_cast<std::uint64_t>(cfg_.total_pages) *
           static_cast<std::uint64_t>(cfg_.page_size);
}

std::uint64_t FlashCore::page_offset(std::uint32_t page_addr) const
{
    return static_cast<std::uint64_t>(page_addr) *
           static_cast<std::uint64_t>(cfg_.page_size);
}

std::uint32_t FlashCore::block_of_page(std::uint32_t page_addr) const
{
    return chip_.block_of_page(page_addr);
}

std::uint32_t FlashCore::page_in_block(std::uint32_t page_addr) const
{
    return chip_.page_in_block(page_addr);
}

void FlashCore::init_storage()
{
    if (cfg_.reset_storage_on_start) {
        // 测试场景默认重建阵列文件，让每次运行都从擦除态 0xFF 开始。
        std::remove(cfg_.storage_file.c_str());
    }

    std::ifstream probe(cfg_.storage_file.c_str(), std::ios::binary | std::ios::ate);
    const bool needs_create =
        !probe.good() ||
        static_cast<std::uint64_t>(probe.tellg()) != array_size_bytes();
    probe.close();

    if (needs_create) {
        // 新建文件时按块写入 0xFF，代表 NAND 擦除态。
        std::cout << "[信息] 创建 MT29F 存储文件: " << cfg_.storage_file
                  << " (" << array_size_bytes() << " bytes)\n";
        std::ofstream out(cfg_.storage_file.c_str(),
                          std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            throw std::runtime_error("cannot create storage file");
        }

        const std::size_t chunk_size = 1024 * 1024;
        std::vector<std::uint8_t> ff(chunk_size, 0xFF);
        std::uint64_t remaining = array_size_bytes();
        while (remaining > 0) {
            const std::size_t n =
                static_cast<std::size_t>(std::min<std::uint64_t>(remaining, chunk_size));
            out.write(reinterpret_cast<const char*>(ff.data()),
                      static_cast<std::streamsize>(n));
            remaining -= n;
        }
        out.close();
    }

    storage_.open(cfg_.storage_file.c_str(),
                  std::ios::binary | std::ios::in | std::ios::out);
    if (!storage_.is_open()) {
        throw std::runtime_error("cannot open storage file");
    }
    std::cout << "[信息] 存储文件已挂载: " << cfg_.storage_file << "\n";
}

void FlashCore::scan_bad_blocks()
{
    // Micron NAND 通过 spare 区坏块标记识别出厂坏块。
    // 本模型扫描每个 block 第一页的 bad_block_marker_column，非 0xFF 则视为坏块。
    int bad_count = 0;
    std::uint8_t marker = 0xFF;

    for (int block = 0; block < cfg_.blocks; ++block) {
        const std::uint32_t first_page =
            static_cast<std::uint32_t>(block * cfg_.pages_per_block);
        const std::uint64_t offset =
            page_offset(first_page) + static_cast<std::uint64_t>(cfg_.bad_block_marker_column);

        storage_.clear();
        storage_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        storage_.read(reinterpret_cast<char*>(&marker), 1);
        if (!storage_) {
            throw std::runtime_error("bad block scan failed");
        }

        if (marker != 0xFF) {
            chip_.block(static_cast<std::uint32_t>(block)).factory_bad = true;
            ++bad_count;
            std::cout << "[硬件(MT29F)] 检测到坏块: Block=" << block
                      << ", marker=0x" << std::hex << std::uppercase
                      << static_cast<int>(marker) << std::dec << "\n";
        }
    }

    std::cout << "[信息] MT29F 坏块扫描完成: bad_blocks=" << bad_count
              << ", guaranteed_valid_first_blocks=" << cfg_.guaranteed_valid_blocks << "\n";
}

void FlashCore::initialize_power_up_state()
{
    // 上电后器件会经历 tINIT，并把 block0/page0 自动装入 cache register。
    std::cout << "[时间] 初始时间: " << us(current_time_us_) << "us\n";
    reset_volatile_state(true);
    load_read_source_page(0, cache_register_);
    cache_valid_ = true;
    cache_page_ = 0;
    set_busy(cfg_.t_power_init_us, ActiveOperation::RESET);
    std::cout << "[硬件(MT29F)] 上电初始化完成，默认自动加载 Block=0, Page=0 到 Cache Register\n";
    std::cout << "[时间] 当前时间: " << us(current_time_us_) << "us\n";
}

void FlashCore::reset_volatile_state(bool power_cycle)
{
    // power_cycle=true 表示真正上电，寄存器回到配置默认值；
    // 普通 RESET 只清除易失操作状态，并保留 block lock 等寄存器设置。
    status_reg_ = 0;
    if (power_cycle) {
        block_lock_reg_ = cfg_.block_lock_default;
        config_reg_ = cfg_.config_default;
        die_select_reg_ = cfg_.die_select_default;
        permanent_lock_disabled_ = false;
        otp_locked_ = false;
    } else {
        config_reg_ &= static_cast<std::uint8_t>(~(CONFIG_CFG2 | CONFIG_CFG1 | CONFIG_CFG0));
    }
    cache_valid_ = false;
    data_register_valid_ = false;
    cache_page_ = 0;
    data_register_page_ = 0;
    program_buffer_dirty_ = false;
    program_load_ecc_area_violation_ = false;
    std::fill(cache_register_.begin(), cache_register_.end(), 0xFF);
    std::fill(data_register_.begin(), data_register_.end(), 0xFF);
}

void FlashCore::read_storage_page(std::uint32_t page_addr,
                                  std::vector<std::uint8_t>& out)
{
    // 从后端文件读取一个完整页，包括 main 和 spare。
    if (!chip_.valid_page(page_addr)) {
        throw std::out_of_range("page address out of range");
    }
    out.assign(static_cast<std::size_t>(cfg_.page_size), 0xFF);
    storage_.clear();
    storage_.seekg(static_cast<std::streamoff>(page_offset(page_addr)), std::ios::beg);
    storage_.read(reinterpret_cast<char*>(out.data()),
                  static_cast<std::streamsize>(out.size()));
    if (!storage_) {
        throw std::runtime_error("read page from storage failed");
    }
}

void FlashCore::write_storage_page(std::uint32_t page_addr,
                                   const std::vector<std::uint8_t>& in)
{
    // 写入完整页。NAND 的 1->0 约束不在这里做，而在 PROGRAM EXECUTE 前合成数据。
    if (!chip_.valid_page(page_addr)) {
        throw std::out_of_range("page address out of range");
    }
    storage_.clear();
    storage_.seekp(static_cast<std::streamoff>(page_offset(page_addr)), std::ios::beg);
    storage_.write(reinterpret_cast<const char*>(in.data()),
                   static_cast<std::streamsize>(cfg_.page_size));
    storage_.flush();
    if (!storage_) {
        throw std::runtime_error("write page to storage failed");
    }
}

void FlashCore::erase_storage_block(std::uint32_t block_addr)
{
    // 块擦除把该块内所有页都恢复为 0xFF。
    std::vector<std::uint8_t> ff(static_cast<std::size_t>(cfg_.page_size), 0xFF);
    const std::uint32_t first_page =
        block_addr * static_cast<std::uint32_t>(cfg_.pages_per_block);
    for (int i = 0; i < cfg_.pages_per_block; ++i) {
        write_storage_page(first_page + static_cast<std::uint32_t>(i), ff);
    }
}

void FlashCore::load_read_source_page(std::uint32_t page_addr,
                                      std::vector<std::uint8_t>& out)
{
    // CFG[2:0]=010 时，row address 不再指向普通阵列，而映射到特殊只读/OTP 空间：
    // 0 -> Unique ID，1 -> Parameter Page，2..11 -> OTP pages。
    if (cfg_mode() == 2) {
        if (page_addr == 0) {
            build_unique_id_page(out);
            return;
        }
        if (page_addr == 1) {
            build_parameter_page(out);
            return;
        }
        if (page_addr >= 2 && page_addr <= 11) {
            out = otp_pages_[static_cast<std::size_t>(page_addr - 2)];
            return;
        }
        out.assign(static_cast<std::size_t>(cfg_.page_size), 0xFF);
        return;
    }

    read_storage_page(page_addr, out);
}

void FlashCore::build_unique_id_page(std::vector<std::uint8_t>& out) const
{
    // 构造最小 Unique ID 页：每 16 字节 ID 后跟 16 字节反码，重复多份以便测试读取。
    out.assign(static_cast<std::size_t>(cfg_.page_size), 0xFF);
    const std::uint8_t uid[16] = {
        0x4D, 0x54, 0x32, 0x39, 0x46, 0x32, 0x47, 0x30,
        0x31, 0x41, 0x42, 0x41, 0x47, 0x44, 0x57, 0x42
    };
    for (int copy = 0; copy < 16; ++copy) {
        const std::size_t base = static_cast<std::size_t>(copy * 32);
        for (int i = 0; i < 16; ++i) {
            out[base + static_cast<std::size_t>(i)] = uid[i];
            out[base + static_cast<std::size_t>(16 + i)] =
                static_cast<std::uint8_t>(~uid[i]);
        }
    }
}

void FlashCore::build_parameter_page(std::vector<std::uint8_t>& out) const
{
    // 构造简化 ONFI Parameter Page。
    // 只填充仿真器关心的签名、厂商、型号、几何和若干时序/限制字段。
    out.assign(static_cast<std::size_t>(cfg_.page_size), 0x00);
    out[0] = 0x4F;
    out[1] = 0x4E;
    out[2] = 0x46;
    out[3] = 0x49;
    out[8] = 0x06;
    const char* maker = "MICRON      ";
    for (std::size_t i = 0; i < 12; ++i) {
        out[32 + i] = static_cast<std::uint8_t>(maker[i]);
    }
    const char* model = "MT29F2G01ABAGDWB   ";
    for (std::size_t i = 0; i < 20; ++i) {
        out[44 + i] = static_cast<std::uint8_t>(model[i]);
    }
    out[64] = 0x2C;
    put_le32(out, 80, static_cast<std::uint32_t>(cfg_.main_size));
    put_le16(out, 84, static_cast<std::uint16_t>(cfg_.spare_size));
    put_le32(out, 86, 512);
    put_le16(out, 90, 32);
    put_le32(out, 92, static_cast<std::uint32_t>(cfg_.pages_per_block));
    put_le32(out, 96, static_cast<std::uint32_t>(cfg_.blocks));
    out[100] = 1;
    out[102] = 1;
    put_le16(out, 103, static_cast<std::uint16_t>(cfg_.max_bad_blocks));
    out[110] = static_cast<std::uint8_t>(cfg_.max_partial_programs);
    put_le16(out, 133, static_cast<std::uint16_t>(cfg_.t_prog_max_us));
    put_le16(out, 135, static_cast<std::uint16_t>(cfg_.t_erase_max_us));
    put_le16(out, 137, static_cast<std::uint16_t>(cfg_.t_read_ecc_on_max_us));
    out[248] = 8;
}

void FlashCore::advance_time(double delta_us)
{
    // 本模型不异步调度事件；每条命令执行时同步推进仿真时间。
    current_time_us_ += delta_us;
    chip_.current_time_us = current_time_us_;
}

void FlashCore::set_busy(double duration_us, ActiveOperation operation, bool crbsy)
{
    // 置忙、推进时间、清忙在同一函数中完成，表示命令调用返回时操作已经结束。
    // crbsy=true 时同时设置 cache-read busy 位，结束时再清除。
    chip_.busy = true;
    chip_.state = ChipState::BUSY;
    active_operation_ = operation;
    status_reg_ |= STATUS_OIP;
    if (crbsy) {
        status_reg_ |= STATUS_CRBSY;
    }
    advance_time(duration_us);
    clear_busy(crbsy);
}

void FlashCore::clear_busy(bool clear_crbsy)
{
    // 操作完成后清 OIP；是否清 CRBSY 由命令路径决定。
    chip_.busy = false;
    chip_.state = ChipState::DATA_READY;
    active_operation_ = ActiveOperation::NONE;
    status_reg_ &= static_cast<std::uint8_t>(~STATUS_OIP);
    if (clear_crbsy) {
        status_reg_ &= static_cast<std::uint8_t>(~STATUS_CRBSY);
    }
}

double FlashCore::page_read_time() const
{
    // ECC 开关会影响 PAGE READ 从阵列搬运到 cache register 的耗时。
    if (!ecc_enabled()) {
        return cfg_.t_read_ecc_off_us;
    }
    return cfg_.use_max_time ? cfg_.t_read_ecc_on_max_us : cfg_.t_read_ecc_on_us;
}

double FlashCore::program_time() const
{
    // program 耗时同时受 ECC 和 use_max_time 策略影响。
    if (cfg_.use_max_time) {
        return cfg_.t_prog_max_us;
    }
    return ecc_enabled() ? cfg_.t_prog_ecc_on_us : cfg_.t_prog_ecc_off_us;
}

double FlashCore::erase_time() const
{
    // 块擦除没有 ECC on/off 分支，只在典型/最大值之间切换。
    return cfg_.use_max_time ? cfg_.t_erase_max_us : cfg_.t_erase_us;
}

double FlashCore::rcbsy_time() const
{
    // cache random/last 的 CRBSY 时序同样受 ECC 影响。
    if (!ecc_enabled()) {
        return cfg_.t_rcbsy_ecc_off_us;
    }
    return cfg_.use_max_time ? cfg_.t_rcbsy_ecc_on_max_us : cfg_.t_rcbsy_ecc_on_us;
}

double FlashCore::reset_time() const
{
    // RESET 在读、写、擦期间触发时有不同 tRST；active_operation_ 保存这个上下文。
    if (ecc_enabled()) {
        if (active_operation_ == ActiveOperation::PROGRAM) {
            return cfg_.t_reset_prog_ecc_on_us;
        }
        if (active_operation_ == ActiveOperation::ERASE) {
            return cfg_.t_reset_erase_ecc_on_us;
        }
        return cfg_.t_reset_read_ecc_on_us;
    }
    if (active_operation_ == ActiveOperation::PROGRAM) {
        return cfg_.t_reset_prog_ecc_off_us;
    }
    if (active_operation_ == ActiveOperation::ERASE) {
        return cfg_.t_reset_erase_ecc_off_us;
    }
    return cfg_.t_reset_read_ecc_off_us;
}

bool FlashCore::require_wel(const char* op_name)
{
    // MT29F 写/擦/锁定/OTP 编程前必须先 WRITE ENABLE。
    if ((status_reg_ & STATUS_WEL) != 0) {
        return true;
    }
    std::cout << "[错误] " << op_name << " 失败: WEL=0，需要先执行 WRITE ENABLE(06h)\n";
    return false;
}

void FlashCore::set_wel(bool enabled)
{
    if (enabled) {
        status_reg_ |= STATUS_WEL;
    } else {
        status_reg_ &= static_cast<std::uint8_t>(~STATUS_WEL);
    }
}

void FlashCore::clear_fail_bits(bool clear_program, bool clear_erase)
{
    // 数据手册中失败位通常保留到下一次同类操作开始；这里按命令类型显式清理。
    if (clear_program) {
        status_reg_ &= static_cast<std::uint8_t>(~STATUS_P_FAIL);
    }
    if (clear_erase) {
        status_reg_ &= static_cast<std::uint8_t>(~STATUS_E_FAIL);
    }
}

void FlashCore::set_program_fail()
{
    status_reg_ |= STATUS_P_FAIL;
}

void FlashCore::set_erase_fail()
{
    status_reg_ |= STATUS_E_FAIL;
}

void FlashCore::set_ecc_status(std::uint8_t ecc)
{
    // ECC 状态占用 C0h[6:4]，当前模型主要保留框架，正常读固定写 0。
    status_reg_ &= static_cast<std::uint8_t>(~STATUS_ECC_MASK);
    status_reg_ |= static_cast<std::uint8_t>((ecc << 4) & STATUS_ECC_MASK);
}

int FlashCore::cfg_mode() const
{
    // CFG[2:0] 在寄存器中不是连续低三位：CFG2=bit7, CFG1=bit6, CFG0=bit1。
    return ((config_reg_ & CONFIG_CFG2) ? 4 : 0) |
           ((config_reg_ & CONFIG_CFG1) ? 2 : 0) |
           ((config_reg_ & CONFIG_CFG0) ? 1 : 0);
}

bool FlashCore::ecc_enabled() const
{
    return (config_reg_ & CONFIG_ECC_EN) != 0;
}

bool FlashCore::hardware_blocks_lock_changes() const
{
    // 当 WP# 拉低且 BRWD=1，同时未禁用 WP#/HOLD#，A0h 块锁寄存器不可修改。
    return cfg_.wp_pin_low &&
           (block_lock_reg_ & BLOCK_LOCK_BRWD) != 0 &&
           (block_lock_reg_ & BLOCK_LOCK_WP_HOLD_DISABLE) == 0;
}

bool FlashCore::is_volatile_locked(std::uint32_t block_addr) const
{
    // A0h 的 BP[3:0] 和 TB 位决定从顶部或底部保护多少块。
    // bp==0 表示无保护；bp>10 在本模型中归为全片保护。
    const int bp = (block_lock_reg_ >> 3) & 0x0F;
    if (bp == 0) {
        return false;
    }
    if (bp > 10) {
        return true;
    }

    const std::uint32_t count = static_cast<std::uint32_t>(1u << bp);
    const bool bottom = (block_lock_reg_ & 0x04) != 0;
    if (bottom) {
        return block_addr < count;
    }
    return block_addr >= static_cast<std::uint32_t>(cfg_.blocks) - count;
}

bool FlashCore::is_block_protected(std::uint32_t block_addr) const
{
    // 坏块、永久锁定块和当前 A0h 覆盖的易失锁定块都不可 program/erase。
    if (!chip_.valid_block(block_addr)) {
        return true;
    }
    const Block& block = chip_.block(block_addr);
    return block.factory_bad || block.permanent_locked || is_volatile_locked(block_addr);
}

bool FlashCore::touches_ecc_area(std::uint16_t column, std::size_t length) const
{
    // ECC 开启时，0x840..0x87F 被视为内部 ECC spare 区，用户写入会导致 P_FAIL。
    if (length == 0) {
        return false;
    }
    const std::size_t start = column;
    const std::size_t end = start + length - 1;
    return start <= 0x87F && end >= 0x840;
}

void FlashCore::execute(FlashEvent& event)
{
    // 命令分发层只根据 EventType 调用对应处理函数；
    // 所有状态检查和副作用都留在具体 handler 中，方便逐个命令对照数据手册。
    event.print_info();
    switch (event.type()) {
    case EventType::RESET_DEVICE:
        handle_reset();
        break;
    case EventType::GET_FEATURES:
        handle_get_features(event);
        break;
    case EventType::SET_FEATURES:
        handle_set_features(event);
        break;
    case EventType::READ_ID:
        handle_read_id(event);
        break;
    case EventType::WRITE_ENABLE:
        handle_write_enable();
        break;
    case EventType::WRITE_DISABLE:
        handle_write_disable();
        break;
    case EventType::PAGE_READ:
        handle_page_read(event);
        break;
    case EventType::READ_PAGE_CACHE_RANDOM:
        handle_read_page_cache_random(event);
        break;
    case EventType::READ_PAGE_CACHE_LAST:
        handle_read_page_cache_last();
        break;
    case EventType::READ_FROM_CACHE_X1:
    case EventType::READ_FROM_CACHE_X2:
    case EventType::READ_FROM_CACHE_X4:
    case EventType::READ_FROM_CACHE_DUAL_IO:
    case EventType::READ_FROM_CACHE_QUAD_IO:
        handle_read_from_cache(event);
        break;
    case EventType::PROGRAM_LOAD_X1:
        handle_program_load(event, false, false);
        break;
    case EventType::PROGRAM_LOAD_X4:
        handle_program_load(event, false, true);
        break;
    case EventType::PROGRAM_LOAD_RANDOM_X1:
        handle_program_load(event, true, false);
        break;
    case EventType::PROGRAM_LOAD_RANDOM_X4:
        handle_program_load(event, true, true);
        break;
    case EventType::PROGRAM_EXECUTE:
        handle_program_execute(event);
        break;
    case EventType::BLOCK_ERASE:
        handle_block_erase(event);
        break;
    case EventType::PERMANENT_BLOCK_LOCK:
        handle_permanent_block_lock(event);
        break;
    case EventType::WAIT_US:
        handle_wait(event);
        break;
    }
}

void FlashCore::handle_reset()
{
    // RESET 不等价于重新上电：A0h block lock 保持，B0h 的 CFG 模式位清零，
    // 然后重新装载 block0/page0 作为默认 cache 内容。
    const double duration = reset_time();
    reset_volatile_state(false);
    load_read_source_page(0, cache_register_);
    cache_valid_ = true;
    cache_page_ = 0;
    set_busy(duration, ActiveOperation::RESET);
    std::cout << "[硬件(MT29F)] Reset 完成: CFG[2:0] 清零，Block Lock 保持，Block0/Page0 已加载\n";
    std::cout << "[时间] Reset 完成，当前时间: " << us(current_time_us_) << "us\n";
}

void FlashCore::handle_get_features(FlashEvent& event)
{
    // GET FEATURES 返回指定寄存器当前值；未建模地址由 feature() 返回 0。
    const std::uint8_t value = feature(event.feature_address());
    if (event.output_buffer() != nullptr && event.output_length() > 0) {
        event.output_buffer()[0] = value;
    }
    std::cout << "[硬件(MT29F)] GET FEATURES 0x"
              << std::hex << std::uppercase << static_cast<int>(event.feature_address())
              << " -> 0x" << std::right << std::setw(2) << std::setfill('0')
              << static_cast<int>(value) << std::dec << std::setfill(' ') << "\n";
}

void FlashCore::handle_set_features(FlashEvent& event)
{
    // SET FEATURES 修改 A0h/B0h/D0h。当前模型没有要求 SET FEATURES 前必须 WEL，
    // 因为测试更关注寄存器语义；若需要更贴近硬件，可在这里补 require_wel。
    const std::uint8_t addr = event.feature_address();
    const std::uint8_t value = event.feature_value();

    if (addr == FEATURE_BLOCK_LOCK) {
        // A0h 受 LOT_EN 和硬件 WP# 约束；被锁住时忽略写入。
        if ((config_reg_ & CONFIG_LOT_EN) != 0) {
            std::cout << "[错误] SET FEATURES(A0h) 失败: LOT_EN=1，块锁状态被软件锁定\n";
            return;
        }
        if (hardware_blocks_lock_changes()) {
            std::cout << "[错误] SET FEATURES(A0h) 失败: BRWD=1 且 WP#=LOW\n";
            return;
        }
        block_lock_reg_ = value;
        std::cout << "[硬件(MT29F)] Block Lock Register(A0h)=0x"
                  << std::hex << std::uppercase << static_cast<int>(block_lock_reg_)
                  << std::dec << "\n";
    } else if (addr == FEATURE_CONFIG) {
        // B0h 只保留模型支持的位。CFG=7 被用作禁用后续永久锁定的控制路径。
        config_reg_ = static_cast<std::uint8_t>(value & 0xF2);
        if (cfg_mode() == 7) {
            permanent_lock_disabled_ = true;
        }
        std::cout << "[硬件(MT29F)] Configuration Register(B0h)=0x"
                  << std::hex << std::uppercase << static_cast<int>(config_reg_)
                  << std::dec << " (CFG=" << cfg_mode()
                  << ", ECC=" << (ecc_enabled() ? "ON" : "OFF") << ")\n";
    } else if (addr == FEATURE_DIE_SELECT) {
        // 2Gb 单 die 场景下只保留 D0h bit6，当前不改变地址空间。
        die_select_reg_ = static_cast<std::uint8_t>(value & 0x40);
        std::cout << "[硬件(MT29F)] Die Select Register(D0h)=0x"
                  << std::hex << std::uppercase << static_cast<int>(die_select_reg_)
                  << std::dec << "\n";
    } else {
        std::cout << "[警告] SET FEATURES 未建模地址: 0x"
                  << std::hex << std::uppercase << static_cast<int>(addr)
                  << std::dec << "\n";
    }
}

void FlashCore::handle_read_id(FlashEvent& event)
{
    // MT29F2G01ABAGDWB-IT:G 的简化 READ ID 返回 manufacturer/device 两字节。
    const std::uint8_t id[2] = {0x2C, 0x24};
    const std::size_t n = std::min<std::size_t>(event.output_length(), 2);
    if (event.output_buffer() != nullptr) {
        std::memcpy(event.output_buffer(), id, n);
    }
    std::cout << "[硬件(MT29F)] READ ID: 2C 24\n";
}

void FlashCore::handle_write_enable()
{
    // WEL 是一次性锁存位，成功 program/erase/protect 后会自动清除。
    set_wel(true);
    std::cout << "[硬件(MT29F)] WRITE ENABLE 完成: WEL=1\n";
}

void FlashCore::handle_write_disable()
{
    // 主机也可以显式清除 WEL，防止后续误写。
    set_wel(false);
    std::cout << "[硬件(MT29F)] WRITE DISABLE 完成: WEL=0\n";
}

void FlashCore::handle_page_read(FlashEvent& event)
{
    // PAGE READ 是两阶段读的第一阶段：把 row address 对应的页搬进 cache register。
    // 普通模式需要检查 row address；特殊 CFG 模式下 row 会映射到参数/OTP 空间。
    const std::uint32_t page_addr = event.address();
    if (cfg_mode() != 2 && !chip_.valid_page(page_addr)) {
        std::cout << "[错误] PAGE READ 失败: row address 越界 " << page_addr << "\n";
        return;
    }

    set_ecc_status(0);
    // 读源可能是普通阵列、Unique ID、Parameter Page 或 OTP 页。
    load_read_source_page(page_addr, cache_register_);
    cache_valid_ = true;
    cache_page_ = page_addr;
    data_register_ = cache_register_;
    // 同步 data_register_ 便于后续 cache pipeline 从一个已知状态开始。
    data_register_valid_ = true;
    data_register_page_ = page_addr;

    set_busy(page_read_time(), ActiveOperation::READ);

    std::cout << "[硬件(MT29F)] PAGE READ 完成: Block="
              << (cfg_mode() == 2 ? 0 : block_of_page(page_addr))
              << ", Page=" << (cfg_mode() == 2 ? page_addr : page_in_block(page_addr))
              << ", Cache Register 有效\n";
    std::cout << "[时间] 阵列到 Cache 完成，当前时间: " << us(current_time_us_) << "us\n";
}

void FlashCore::handle_read_page_cache_random(FlashEvent& event)
{
    // Cache Random Read 的关键点：下一页先进入 data register，
    // cache register 继续保持上一页，直到 READ PAGE CACHE LAST 才切换。
    const std::uint32_t page_addr = event.address();
    if (!chip_.valid_page(page_addr)) {
        std::cout << "[错误] READ PAGE CACHE RANDOM 失败: row address 越界\n";
        return;
    }

    load_read_source_page(page_addr, data_register_);
    data_register_valid_ = true;
    data_register_page_ = page_addr;
    set_busy(rcbsy_time(), ActiveOperation::CACHE_READ, true);

    std::cout << "[硬件(MT29F)] READ PAGE CACHE RANDOM 完成: next row="
              << page_addr << ", Data Register 有效，Cache 保持上一页\n";
}

void FlashCore::handle_read_page_cache_last()
{
    // Last 命令把 data register 推到 cache register，使主机能读到 pipeline 中的下一页。
    if (!data_register_valid_) {
        std::cout << "[警告] READ PAGE CACHE LAST: Data Register 无效，Cache 输出 FF\n";
        std::fill(cache_register_.begin(), cache_register_.end(), 0xFF);
        cache_valid_ = true;
        return;
    }

    cache_register_ = data_register_;
    cache_page_ = data_register_page_;
    cache_valid_ = true;
    set_busy(rcbsy_time(), ActiveOperation::CACHE_READ);

    std::cout << "[硬件(MT29F)] READ PAGE CACHE LAST 完成: Data Register -> Cache Register\n";
}

void FlashCore::handle_read_from_cache(FlashEvent& event)
{
    // READ FROM CACHE 是两阶段读的第二阶段，只从 cache register 的 column 偏移返回数据。
    if (event.output_buffer() == nullptr || event.output_length() == 0) {
        return;
    }

    std::vector<std::uint8_t> out(event.output_length(), 0xFF);
    if (cache_valid_) {
        // column 越过页尾时保持 0xFF；页内范围按请求长度截断。
        const std::size_t column = event.column();
        if (column < cache_register_.size()) {
            const std::size_t n =
                std::min<std::size_t>(out.size(), cache_register_.size() - column);
            std::copy(cache_register_.begin() + static_cast<std::ptrdiff_t>(column),
                      cache_register_.begin() + static_cast<std::ptrdiff_t>(column + n),
                      out.begin());
        }
    } else {
        std::cout << "[警告] Cache Register 无效，读出 FF\n";
    }

    std::memcpy(event.output_buffer(), out.data(), out.size());
    std::cout << "[硬件(MT29F)] READ FROM CACHE: Column=" << event.column()
              << ", Len=" << out.size() << "\n";
    print_data_preview("[数据] MT29F读取内容", out, out.size());
}

void FlashCore::handle_program_load(FlashEvent& event, bool random_load, bool quad_load)
{
    // Program Load 只写 cache register，不会立即改动阵列文件。
    // 真正落盘由后续 PROGRAM EXECUTE 完成，因此这里需要 WEL 但不清 WEL。
    if (!require_wel("PROGRAM LOAD")) {
        return;
    }

    if (event.column() >= static_cast<std::uint16_t>(cfg_.page_size)) {
        std::cout << "[错误] PROGRAM LOAD 失败: Column 越界\n";
        return;
    }

    if (!random_load) {
        // 普通 Program Load 从全 0xFF buffer 开始；Random Load 保留现有 cache 内容。
        std::fill(cache_register_.begin(), cache_register_.end(), 0xFF);
        program_load_ecc_area_violation_ = false;
    }

    const std::size_t column = event.column();
    // 超出页尾的数据被截断，模拟主机只写入当前 cache register 的有效范围。
    const std::size_t n = std::min<std::size_t>(
        event.payload().size(),
        cache_register_.size() - column);

    std::copy(event.payload().begin(),
              event.payload().begin() + static_cast<std::ptrdiff_t>(n),
              cache_register_.begin() + static_cast<std::ptrdiff_t>(column));

    if (ecc_enabled() && touches_ecc_area(event.column(), n)) {
        // MT29F 在 ECC 开启时限制用户直接写内部 ECC spare 区。
        // 这里只记录违规，等 PROGRAM EXECUTE 时统一置 P_FAIL。
        program_load_ecc_area_violation_ = true;
        std::cout << "[警告] ECC 开启时写入 0x840..0x87F ECC 区，PROGRAM EXECUTE 将失败\n";
    }

    cache_valid_ = true;
    program_buffer_dirty_ = true;
    std::cout << "[硬件(MT29F)] "
              << (quad_load ? "x4 " : "x1 ")
              << (random_load ? "PROGRAM LOAD RANDOM" : "PROGRAM LOAD")
              << ": Column=" << column << ", Len=" << n << "\n";
    print_data_preview("[数据] Program Load 内容", event.payload(), n);
}

void FlashCore::handle_program_execute(FlashEvent& event)
{
    // PROGRAM EXECUTE 是写路径的第二阶段：把 cache register 写入 row address 指向的位置。
    if (!require_wel("PROGRAM EXECUTE")) {
        return;
    }
    clear_fail_bits(true, false);

    const std::uint32_t page_addr = event.address();
    if (cfg_mode() == 2) {
        // OTP/参数模式下，只有 row 2..11 对应可编程 OTP 页；
        // row 0/1 分别是 Unique ID 和 Parameter Page，不允许编程。
        if (page_addr < 2 || page_addr > 11 || otp_locked_) {
            std::cout << "[错误] OTP PROGRAM 失败: 只允许未锁定 OTP Page 02h..0Bh\n";
            set_program_fail();
            set_wel(false);
            return;
        }
        const std::size_t idx = static_cast<std::size_t>(page_addr - 2);
        if (otp_program_count_[idx] >= cfg_.max_partial_programs) {
            std::cout << "[错误] OTP PROGRAM 失败: 超过 partial program 限制\n";
            set_program_fail();
            set_wel(false);
            return;
        }
        for (std::size_t i = 0; i < cache_register_.size(); ++i) {
            // NAND program 只能把 bit 从 1 写成 0，不能从 0 恢复到 1。
            otp_pages_[idx][i] = static_cast<std::uint8_t>(otp_pages_[idx][i] & cache_register_[i]);
        }
        ++otp_program_count_[idx];
        set_busy(program_time(), ActiveOperation::PROGRAM);
        set_wel(false);
        std::cout << "[硬件(MT29F)] OTP PROGRAM 完成: OTP Page="
                  << page_addr << ", partial_count=" << otp_program_count_[idx] << "\n";
        return;
    }

    if (!chip_.valid_page(page_addr)) {
        std::cout << "[错误] PROGRAM EXECUTE 失败: row address 越界 " << page_addr << "\n";
        set_program_fail();
        set_wel(false);
        return;
    }

    const std::uint32_t block_addr = block_of_page(page_addr);
    const int page_idx = static_cast<int>(page_in_block(page_addr));
    Block& block = chip_.block(block_addr);

    // program 前依次检查块保护、坏块/永久锁定、partial program 次数和 ECC spare 违规。
    if (is_block_protected(block_addr)) {
        std::cout << "[错误] PROGRAM EXECUTE 失败: Block 被锁定、永久保护或坏块 | Block="
                  << block_addr << "\n";
        set_program_fail();
        set_wel(false);
        return;
    }

    if (!block.can_program_page(page_idx, cfg_.max_partial_programs)) {
        std::cout << "[错误] PROGRAM EXECUTE 失败: 超过单页 partial program 限制 | Block="
                  << block_addr << ", Page=" << page_idx << "\n";
        set_program_fail();
        set_wel(false);
        return;
    }

    if (program_load_ecc_area_violation_) {
        std::cout << "[错误] PROGRAM EXECUTE 失败: ECC 开启时禁止写入 ECC spare 区\n";
        set_program_fail();
        set_wel(false);
        return;
    }

    std::vector<std::uint8_t> old_data;
    read_storage_page(page_addr, old_data);
    std::vector<std::uint8_t> programmed(old_data.size(), 0xFF);
    for (std::size_t i = 0; i < programmed.size(); ++i) {
        // 真实 NAND 不允许直接 0->1，故写入结果是旧数据与 cache 数据按位与。
        programmed[i] = static_cast<std::uint8_t>(old_data[i] & cache_register_[i]);
    }
    write_storage_page(page_addr, programmed);
    // 字节写入成功后再更新页元数据，避免失败路径污染 program_count。
    block.note_program(page_idx);
    cache_page_ = page_addr;
    cache_valid_ = true;
    program_buffer_dirty_ = false;
    program_load_ecc_area_violation_ = false;

    set_busy(program_time(), ActiveOperation::PROGRAM);
    set_wel(false);

    std::cout << "[硬件(MT29F)] PROGRAM EXECUTE 完成: Block="
              << block_addr << ", Plane=" << block.plane
              << ", Page=" << page_idx
              << ", partial_count=" << block.pages[static_cast<std::size_t>(page_idx)].program_count
              << "\n";
    std::cout << "[时间] 编程操作完成，当前时间: " << us(current_time_us_) << "us\n";
}

void FlashCore::handle_block_erase(FlashEvent& event)
{
    // BLOCK ERASE 可接受 block address；若传入值超过 block 数，则按 row address 反推 block。
    if (!require_wel("BLOCK ERASE")) {
        return;
    }
    clear_fail_bits(false, true);

    const std::uint32_t block_addr =
        event.address() < static_cast<std::uint32_t>(cfg_.blocks)
            ? event.address()
            : block_of_page(event.address());

    // 擦除失败路径置 E_FAIL，成功后清 WEL 并重置该块所有页元数据。
    if (!chip_.valid_block(block_addr)) {
        std::cout << "[错误] BLOCK ERASE 失败: Block 越界 " << block_addr << "\n";
        set_erase_fail();
        set_wel(false);
        return;
    }
    if (is_block_protected(block_addr)) {
        std::cout << "[错误] BLOCK ERASE 失败: Block 被锁定、永久保护或坏块 | Block="
                  << block_addr << "\n";
        set_erase_fail();
        set_wel(false);
        return;
    }

    erase_storage_block(block_addr);
    chip_.block(block_addr).erase(cfg_);
    set_busy(erase_time(), ActiveOperation::ERASE);
    set_wel(false);

    std::cout << "[硬件(MT29F)] BLOCK ERASE 完成: Block=" << block_addr
              << ", Plane=" << chip_.block(block_addr).plane << "\n";
    std::cout << "[时间] 擦除操作完成，当前时间: " << us(current_time_us_) << "us\n";
}

void FlashCore::handle_permanent_block_lock(FlashEvent& event)
{
    // Permanent Block Lock 以 4 个 block 为一组。被永久锁定后，后续 program/erase 会失败。
    if (!require_wel("PERMANENT BLOCK LOCK")) {
        return;
    }
    clear_fail_bits(true, false);

    if (permanent_lock_disabled_) {
        std::cout << "[警告] Permanent Block Lock 已禁用，PROTECT 命令被忽略\n";
        set_wel(false);
        return;
    }

    std::uint32_t group = event.address() < 12
        ? event.address()
        : ((event.address() >> 8) & 0x0F);
    if (group >= 12) {
        std::cout << "[错误] PERMANENT BLOCK LOCK 失败: Group 越界\n";
        set_program_fail();
        set_wel(false);
        return;
    }

    const std::uint32_t first = group * 4;
    for (std::uint32_t i = 0; i < 4; ++i) {
        // 当前配置只允许前若干组永久锁定，测试中主要验证保护标志是否生效。
        chip_.block(first + i).permanent_locked = true;
    }
    set_busy(program_time(), ActiveOperation::PROGRAM);
    set_wel(false);
    std::cout << "[硬件(MT29F)] Permanent Lock 完成: Group=" << group
              << " Blocks=" << first << ".." << first + 3 << "\n";
}

void FlashCore::handle_wait(FlashEvent& event)
{
    // 测试辅助：不改变寄存器，只推进仿真时钟。
    advance_time(static_cast<double>(event.address()));
    std::cout << "[时间] 等待 " << event.address()
              << "us，当前时间: " << us(current_time_us_) << "us\n";
}

void FlashCore::print_data_preview(const std::string& label,
                                   const std::vector<std::uint8_t>& data,
                                   std::size_t length) const
{
    // 日志只打印前 16 字节，避免 2KiB+ 页内容淹没测试输出。
    const std::size_t n = std::min<std::size_t>(length, 16);
    std::cout << label << " (" << length << " bytes):\n";
    for (std::size_t i = 0; i < n; ++i) {
        std::cout << std::right << std::hex << std::uppercase << std::setw(2)
                  << std::setfill('0') << static_cast<int>(data[i]) << ' ';
    }
    std::cout << std::dec << std::setfill(' ') << "\n";
}

double FlashCore::get_time() const
{
    return current_time_us_;
}

bool FlashCore::is_busy() const
{
    return chip_.busy;
}

std::uint8_t FlashCore::feature(std::uint8_t address) const
{
    // 未建模 Feature 地址返回 0，便于测试未知地址时得到确定结果。
    switch (address) {
    case FEATURE_BLOCK_LOCK:
        return block_lock_reg_;
    case FEATURE_CONFIG:
        return config_reg_;
    case FEATURE_STATUS:
        return status_reg_;
    case FEATURE_DIE_SELECT:
        return die_select_reg_;
    default:
        return 0x00;
    }
}

std::uint8_t FlashCore::status() const
{
    return status_reg_;
}
