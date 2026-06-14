#ifndef FLASH_HARDWARE_H
#define FLASH_HARDWARE_H

#include "config_parser.h"

#include <cstdint>
#include <vector>

enum class PageStatus {
    // 这里只记录页的元状态；真实页内容保存在 FlashCore 管理的 storage_file 中。
    ERASED,
    PROGRAMMED,
    BAD
};

struct Page {
    PageStatus status = PageStatus::ERASED;

    // 同一页在一次擦除周期内的追加编程次数，用于实现 partial program 限制。
    int program_count = 0;
};

struct Block {
    int id = 0;

    // 简化 plane 归属：偶数/奇数 block 分属两个 plane，主要用于日志和边界表达。
    int plane = 0;
    bool factory_bad = false;
    bool permanent_locked = false;
    std::vector<Page> pages;

    Block();
    Block(int block_id, const FlashConfig& cfg);

    // 擦除成功后重置页元数据；阵列字节擦为 0xFF 的动作在 FlashCore 中完成。
    void erase(const FlashConfig& cfg);

    // 检查页是否存在、是否坏页、以及是否超过 partial program 次数。
    bool can_program_page(int page_in_block, int max_partial_programs) const;

    // 编程成功后记录页已经写过，并累加 partial program 计数。
    void note_program(int page_in_block);
};

enum class ChipState {
    IDLE,
    BUSY,
    DATA_READY
};

struct FlashChip {
    FlashConfig cfg;

    // FlashChip 保存“硬件状态元数据”：块/页状态、坏块、永久锁定和忙闲状态。
    // 这样可以避免把 272MiB 阵列内容常驻内存。
    std::vector<Block> blocks;
    ChipState state = ChipState::IDLE;
    bool busy = false;
    double current_time_us = 0.0;

    explicit FlashChip(const FlashConfig& config);

    // 地址边界检查和 row->block/page 转换，供 FlashCore 保持地址语义一致。
    bool valid_block(std::uint32_t block_addr) const;
    bool valid_page(std::uint32_t page_addr) const;
    std::uint32_t block_of_page(std::uint32_t page_addr) const;
    std::uint32_t page_in_block(std::uint32_t page_addr) const;
    Block& block(std::uint32_t block_addr);
    const Block& block(std::uint32_t block_addr) const;
};

const char* page_status_name(PageStatus status);
const char* chip_state_name(ChipState state);

#endif
