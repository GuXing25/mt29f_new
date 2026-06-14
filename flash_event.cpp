#include "flash_event.h"

#include <iostream>

namespace {

// Program Load 类命令携带主机写入的数据，需要在事件创建时复制 payload。
bool is_payload_command(EventType type)
{
    switch (type) {
    case EventType::PROGRAM_LOAD_X1:
    case EventType::PROGRAM_LOAD_X4:
    case EventType::PROGRAM_LOAD_RANDOM_X1:
    case EventType::PROGRAM_LOAD_RANDOM_X4:
        return true;
    default:
        return false;
    }
}

// 根据事件类型给出本次命令的仿真耗时。
// 读/写/擦等核心时序最终由 FlashCore 再结合当前 ECC 开关确认；
// 这里的 duration 主要用于事件日志和 WAIT_US 这类简单事件。
double estimate_duration(EventType type, const FlashConfig& cfg, std::uint32_t address)
{
    switch (type) {
    case EventType::PAGE_READ:
        return cfg.ecc_enable
            ? (cfg.use_max_time ? cfg.t_read_ecc_on_max_us : cfg.t_read_ecc_on_us)
            : cfg.t_read_ecc_off_us;
    case EventType::READ_PAGE_CACHE_RANDOM:
    case EventType::READ_PAGE_CACHE_LAST:
        return cfg.ecc_enable
            ? (cfg.use_max_time ? cfg.t_rcbsy_ecc_on_max_us : cfg.t_rcbsy_ecc_on_us)
            : cfg.t_rcbsy_ecc_off_us;
    case EventType::PROGRAM_EXECUTE:
    case EventType::PERMANENT_BLOCK_LOCK:
        return cfg.use_max_time
            ? cfg.t_prog_max_us
            : (cfg.ecc_enable ? cfg.t_prog_ecc_on_us : cfg.t_prog_ecc_off_us);
    case EventType::BLOCK_ERASE:
        return cfg.use_max_time ? cfg.t_erase_max_us : cfg.t_erase_us;
    case EventType::RESET_DEVICE:
        return cfg.ecc_enable ? cfg.t_reset_read_ecc_on_us : cfg.t_reset_read_ecc_off_us;
    case EventType::WAIT_US:
        // WAIT_US 使用 address 字段承载等待时长，避免额外增加一个事件字段。
        return static_cast<double>(address);
    default:
        return 0.0;
    }
}

} // namespace

FlashEvent::FlashEvent(EventType type,
                       std::uint32_t address,
                       double start_time_us,
                       const FlashConfig& cfg,
                       std::uint8_t* buffer,
                       std::size_t length,
                       std::uint16_t column,
                       std::uint8_t feature_address,
                       std::uint8_t feature_value)
    : type_(type),
      address_(address),
      column_(column),
      feature_address_(feature_address),
      feature_value_(feature_value),
      start_time_us_(start_time_us),
      duration_us_(estimate_duration(type, cfg, address)),
      end_time_us_(start_time_us + duration_us_),
      output_(buffer),
      output_length_(length)
{
    // 写入类命令的 buffer 是输入数据；读命令的 buffer 是输出缓冲区。
    // 这里把两种用法拆开，避免 FlashCore 后续误把写入 payload 当成输出目标。
    if (buffer != nullptr && length > 0 && is_payload_command(type)) {
        payload_.assign(buffer, buffer + length);
        output_ = nullptr;
        output_length_ = 0;
    }
}

EventType FlashEvent::type() const { return type_; }
std::uint32_t FlashEvent::address() const { return address_; }
std::uint16_t FlashEvent::column() const { return column_; }
std::uint8_t FlashEvent::feature_address() const { return feature_address_; }
std::uint8_t FlashEvent::feature_value() const { return feature_value_; }
double FlashEvent::start_time_us() const { return start_time_us_; }
double FlashEvent::duration_us() const { return duration_us_; }
double FlashEvent::end_time_us() const { return end_time_us_; }
std::uint8_t* FlashEvent::output_buffer() const { return output_; }
std::size_t FlashEvent::output_length() const { return output_length_; }
const std::vector<std::uint8_t>& FlashEvent::payload() const { return payload_; }

void FlashEvent::print_info() const
{
    // 所有事件都打印 address/column/time，Feature 命令额外打印寄存器地址。
    std::cout << "[事件] " << event_type_name(type_)
              << " Addr=" << address_
              << " Col=" << column_;
    if (type_ == EventType::GET_FEATURES || type_ == EventType::SET_FEATURES) {
        std::cout << " Feature=0x" << std::hex << std::uppercase
                  << static_cast<int>(feature_address_) << std::dec;
    }
    std::cout << " Start=" << start_time_us_
              << " End=" << end_time_us_ << "us\n";
}

const char* event_type_name(EventType type)
{
    switch (type) {
    case EventType::RESET_DEVICE:
        return "RESET(FFh)";
    case EventType::GET_FEATURES:
        return "GET_FEATURES(0Fh)";
    case EventType::SET_FEATURES:
        return "SET_FEATURES(1Fh)";
    case EventType::READ_ID:
        return "READ_ID(9Fh)";
    case EventType::WRITE_ENABLE:
        return "WRITE_ENABLE(06h)";
    case EventType::WRITE_DISABLE:
        return "WRITE_DISABLE(04h)";
    case EventType::PAGE_READ:
        return "PAGE_READ(13h)";
    case EventType::READ_PAGE_CACHE_RANDOM:
        return "READ_PAGE_CACHE_RANDOM(30h)";
    case EventType::READ_PAGE_CACHE_LAST:
        return "READ_PAGE_CACHE_LAST(3Fh)";
    case EventType::READ_FROM_CACHE_X1:
        return "READ_FROM_CACHE_X1(03h/0Bh)";
    case EventType::READ_FROM_CACHE_X2:
        return "READ_FROM_CACHE_X2(3Bh)";
    case EventType::READ_FROM_CACHE_X4:
        return "READ_FROM_CACHE_X4(6Bh)";
    case EventType::READ_FROM_CACHE_DUAL_IO:
        return "READ_FROM_CACHE_DUAL_IO(BBh)";
    case EventType::READ_FROM_CACHE_QUAD_IO:
        return "READ_FROM_CACHE_QUAD_IO(EBh)";
    case EventType::PROGRAM_LOAD_X1:
        return "PROGRAM_LOAD_X1(02h)";
    case EventType::PROGRAM_LOAD_X4:
        return "PROGRAM_LOAD_X4(32h)";
    case EventType::PROGRAM_LOAD_RANDOM_X1:
        return "PROGRAM_LOAD_RANDOM_X1(84h)";
    case EventType::PROGRAM_LOAD_RANDOM_X4:
        return "PROGRAM_LOAD_RANDOM_X4(34h)";
    case EventType::PROGRAM_EXECUTE:
        return "PROGRAM_EXECUTE(10h)";
    case EventType::BLOCK_ERASE:
        return "BLOCK_ERASE(D8h)";
    case EventType::PERMANENT_BLOCK_LOCK:
        return "PERMANENT_BLOCK_LOCK(2Ch)";
    case EventType::WAIT_US:
        return "WAIT_US";
    }
    return "UNKNOWN";
}
