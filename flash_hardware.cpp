#include "flash_hardware.h"

#include <stdexcept>

Block::Block() = default;

Block::Block(int block_id, const FlashConfig& cfg)
    : id(block_id),
      // 本模型用 block 编号最低位划分 plane，保持 2-plane 器件的基本归属信息。
      plane(block_id & 1),
      pages(static_cast<std::size_t>(cfg.pages_per_block))
{
}

void Block::erase(const FlashConfig& cfg)
{
    // 擦除后所有页重新回到 ERASED，partial program 次数也清零。
    pages.assign(static_cast<std::size_t>(cfg.pages_per_block), Page());
}

bool Block::can_program_page(int page_in_block, int max_partial_programs) const
{
    // 先做元数据层面的限制检查；字节级 NAND 只能 1->0 的规则在 FlashCore 中处理。
    if (page_in_block < 0 || page_in_block >= static_cast<int>(pages.size())) {
        return false;
    }
    const Page& page = pages[static_cast<std::size_t>(page_in_block)];
    if (page.status == PageStatus::BAD) {
        return false;
    }
    return page.program_count < max_partial_programs;
}

void Block::note_program(int page_in_block)
{
    // 只有 FlashCore 确认真正写入成功后才调用该函数。
    Page& page = pages[static_cast<std::size_t>(page_in_block)];
    page.status = PageStatus::PROGRAMMED;
    ++page.program_count;
}

FlashChip::FlashChip(const FlashConfig& config)
    : cfg(config)
{
    // 这里只初始化块/页元数据，避免在内存中分配整片 NAND 阵列内容。
    blocks.reserve(static_cast<std::size_t>(cfg.blocks));
    for (int i = 0; i < cfg.blocks; ++i) {
        blocks.push_back(Block(i, cfg));
    }
}

bool FlashChip::valid_block(std::uint32_t block_addr) const
{
    return block_addr < blocks.size();
}

bool FlashChip::valid_page(std::uint32_t page_addr) const
{
    // row address 在这个模型中等价于全片线性 page index。
    return page_addr < static_cast<std::uint32_t>(cfg.total_pages);
}

std::uint32_t FlashChip::block_of_page(std::uint32_t page_addr) const
{
    return page_addr / static_cast<std::uint32_t>(cfg.pages_per_block);
}

std::uint32_t FlashChip::page_in_block(std::uint32_t page_addr) const
{
    return page_addr % static_cast<std::uint32_t>(cfg.pages_per_block);
}

Block& FlashChip::block(std::uint32_t block_addr)
{
    if (!valid_block(block_addr)) {
        throw std::out_of_range("block address out of range");
    }
    return blocks[static_cast<std::size_t>(block_addr)];
}

const Block& FlashChip::block(std::uint32_t block_addr) const
{
    if (!valid_block(block_addr)) {
        throw std::out_of_range("block address out of range");
    }
    return blocks[static_cast<std::size_t>(block_addr)];
}

const char* page_status_name(PageStatus status)
{
    switch (status) {
    case PageStatus::ERASED:
        return "ERASED";
    case PageStatus::PROGRAMMED:
        return "PROGRAMMED";
    case PageStatus::BAD:
        return "BAD";
    }
    return "UNKNOWN";
}

const char* chip_state_name(ChipState state)
{
    switch (state) {
    case ChipState::IDLE:
        return "IDLE";
    case ChipState::BUSY:
        return "BUSY";
    case ChipState::DATA_READY:
        return "DATA_READY";
    }
    return "UNKNOWN";
}
