#ifndef FTL_H
#define FTL_H

#include "flash_core.h"

#include <cstdint>
#include <vector>

class FTL {
public:
    FTL(FlashCore& core, const FlashConfig& cfg);

    // 当前 FTL 是命令适配层，不做逻辑地址映射或磨损均衡；
    // 它把测试代码中的函数调用封装成 FlashEvent，再交给 FlashCore 执行。
    void submit(FlashEvent& event);
    double time_us() const;

    void wait_us(std::uint32_t us);
    void reset();
    void write_enable();
    void write_disable();

    void read_id(std::vector<std::uint8_t>& out);
    std::uint8_t get_features(std::uint8_t feature_address);
    void set_features(std::uint8_t feature_address, std::uint8_t value);

    void page_read(std::uint32_t page_addr);
    void read_page_cache_random(std::uint32_t page_addr);
    void read_page_cache_last();

    // 从 cache register 的 column 位置读出数据；
    // read_type 用于区分 x1/x2/x4/dual IO/quad IO 等主机接口形态。
    void read_from_cache(std::uint16_t column,
                         std::vector<std::uint8_t>& out,
                         EventType read_type = EventType::READ_FROM_CACHE_X1);

    // 将数据装入 cache register。random_load=true 时不会清空旧 cache，
    // 因此可模拟同一页中的随机列追加写入。
    void program_load(std::uint16_t column,
                      const std::vector<std::uint8_t>& data,
                      bool random_load = false,
                      bool quad_load = false);
    void program_execute(std::uint32_t page_addr);
    void block_erase(std::uint32_t block_addr);
    void permanent_block_lock(std::uint32_t group_or_row_addr);

private:
    FlashCore& core_;
    const FlashConfig& cfg_;
};

#endif
