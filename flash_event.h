#ifndef FLASH_EVENT_H
#define FLASH_EVENT_H

#include "config_parser.h"

#include <cstddef>
#include <cstdint>
#include <vector>

enum class EventType {
    // 复位、Feature Register 和器件识别命令。
    RESET_DEVICE,
    GET_FEATURES,
    SET_FEATURES,
    READ_ID,

    // 写/擦/锁定等会修改介质或寄存器状态的命令，需要先由 WRITE_ENABLE 置位 WEL。
    WRITE_ENABLE,
    WRITE_DISABLE,

    // 读路径：PAGE_READ 将阵列页搬到 cache register；
    // RANDOM/LAST 组合模拟 cache read pipeline；
    // READ_FROM_CACHE_* 再从 cache register 通过不同 IO 模式读回主机。
    PAGE_READ,
    READ_PAGE_CACHE_RANDOM,
    READ_PAGE_CACHE_LAST,
    READ_FROM_CACHE_X1,
    READ_FROM_CACHE_X2,
    READ_FROM_CACHE_X4,
    READ_FROM_CACHE_DUAL_IO,
    READ_FROM_CACHE_QUAD_IO,

    // 写路径：PROGRAM_LOAD* 只装载 cache register；
    // PROGRAM_EXECUTE 才把 cache register 的内容写入阵列或 OTP 区。
    PROGRAM_LOAD_X1,
    PROGRAM_LOAD_X4,
    PROGRAM_LOAD_RANDOM_X1,
    PROGRAM_LOAD_RANDOM_X4,
    PROGRAM_EXECUTE,

    // 块擦除、永久块锁定和测试用等待事件。
    BLOCK_ERASE,
    PERMANENT_BLOCK_LOCK,
    WAIT_US
};

class FlashEvent {
public:
    // 一个 FlashEvent 表示一次抽象后的 SPI NAND 命令。
    // address 按命令不同可表示 row address、block address 或等待时间；
    // column 表示 cache register 内偏移；
    // buffer 对读命令是输出缓冲区，对 program load 命令会被复制为 payload。
    FlashEvent(EventType type,
               std::uint32_t address,
               double start_time_us,
               const FlashConfig& cfg,
               std::uint8_t* buffer = nullptr,
               std::size_t length = 0,
               std::uint16_t column = 0,
               std::uint8_t feature_address = 0,
               std::uint8_t feature_value = 0);

    EventType type() const;
    std::uint32_t address() const;
    std::uint16_t column() const;
    std::uint8_t feature_address() const;
    std::uint8_t feature_value() const;
    double start_time_us() const;
    double duration_us() const;
    double end_time_us() const;

    std::uint8_t* output_buffer() const;
    std::size_t output_length() const;
    const std::vector<std::uint8_t>& payload() const;

    // 输出事件摘要，便于从日志中还原主机命令序列。
    void print_info() const;

private:
    EventType type_;
    std::uint32_t address_;
    std::uint16_t column_;
    std::uint8_t feature_address_;
    std::uint8_t feature_value_;
    double start_time_us_;
    double duration_us_;
    double end_time_us_;
    std::uint8_t* output_;
    std::size_t output_length_;

    // 写入命令必须复制 payload，避免调用方临时 buffer 生命周期结束后悬空。
    std::vector<std::uint8_t> payload_;
};

// 把事件类型转换成带 opcode 的可读名称。
const char* event_type_name(EventType type);

#endif
