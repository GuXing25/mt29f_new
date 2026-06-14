#include "ftl.h"

FTL::FTL(FlashCore& core, const FlashConfig& cfg)
    : core_(core), cfg_(cfg)
{
}

void FTL::submit(FlashEvent& event)
{
    // 统一入口，便于将来在 FTL 层加入队列、地址映射或统计逻辑。
    core_.execute(event);
}

double FTL::time_us() const
{
    return core_.get_time();
}

void FTL::wait_us(std::uint32_t us)
{
    // WAIT_US 是测试辅助命令，address 字段被用作等待时长。
    FlashEvent event(EventType::WAIT_US, us, core_.get_time(), cfg_);
    submit(event);
}

void FTL::reset()
{
    FlashEvent event(EventType::RESET_DEVICE, 0, core_.get_time(), cfg_);
    submit(event);
}

void FTL::write_enable()
{
    FlashEvent event(EventType::WRITE_ENABLE, 0, core_.get_time(), cfg_);
    submit(event);
}

void FTL::write_disable()
{
    FlashEvent event(EventType::WRITE_DISABLE, 0, core_.get_time(), cfg_);
    submit(event);
}

void FTL::read_id(std::vector<std::uint8_t>& out)
{
    // READ ID 直接把结果写入调用方提供的输出 vector。
    FlashEvent event(EventType::READ_ID,
                     0,
                     core_.get_time(),
                     cfg_,
                     out.data(),
                     out.size());
    submit(event);
}

std::uint8_t FTL::get_features(std::uint8_t feature_address)
{
    // GET FEATURES 只返回 1 字节寄存器值，因此使用栈上 value 作为输出缓冲区。
    std::uint8_t value = 0;
    FlashEvent event(EventType::GET_FEATURES,
                     0,
                     core_.get_time(),
                     cfg_,
                     &value,
                     1,
                     0,
                     feature_address);
    submit(event);
    return value;
}

void FTL::set_features(std::uint8_t feature_address, std::uint8_t value)
{
    // SET FEATURES 不使用 payload；寄存器地址和值放在事件的 feature 字段里。
    FlashEvent event(EventType::SET_FEATURES,
                     0,
                     core_.get_time(),
                     cfg_,
                     nullptr,
                     0,
                     0,
                     feature_address,
                     value);
    submit(event);
}

void FTL::page_read(std::uint32_t page_addr)
{
    FlashEvent event(EventType::PAGE_READ, page_addr, core_.get_time(), cfg_);
    submit(event);
}

void FTL::read_page_cache_random(std::uint32_t page_addr)
{
    FlashEvent event(EventType::READ_PAGE_CACHE_RANDOM, page_addr, core_.get_time(), cfg_);
    submit(event);
}

void FTL::read_page_cache_last()
{
    FlashEvent event(EventType::READ_PAGE_CACHE_LAST, 0, core_.get_time(), cfg_);
    submit(event);
}

void FTL::read_from_cache(std::uint16_t column,
                          std::vector<std::uint8_t>& out,
                          EventType read_type)
{
    // PAGE_READ/READ_PAGE_CACHE_* 只准备 cache register；
    // 真正把数据返回主机的是 READ_FROM_CACHE_*。
    FlashEvent event(read_type,
                     0,
                     core_.get_time(),
                     cfg_,
                     out.data(),
                     out.size(),
                     column);
    submit(event);
}

void FTL::program_load(std::uint16_t column,
                       const std::vector<std::uint8_t>& data,
                       bool random_load,
                       bool quad_load)
{
    // 根据 random/x4 两个布尔量选择对应 opcode。这里的差异只影响事件类型和日志，
    // 数据落点仍统一交给 FlashCore 的 cache register 写入逻辑。
    EventType type = EventType::PROGRAM_LOAD_X1;
    if (random_load && quad_load) {
        type = EventType::PROGRAM_LOAD_RANDOM_X4;
    } else if (random_load) {
        type = EventType::PROGRAM_LOAD_RANDOM_X1;
    } else if (quad_load) {
        type = EventType::PROGRAM_LOAD_X4;
    }

    // FlashEvent 构造时会复制 payload，因此 copy 在函数返回后销毁也不会影响执行。
    std::vector<std::uint8_t> copy = data;
    FlashEvent event(type,
                     0,
                     core_.get_time(),
                     cfg_,
                     copy.data(),
                     copy.size(),
                     column);
    submit(event);
}

void FTL::program_execute(std::uint32_t page_addr)
{
    FlashEvent event(EventType::PROGRAM_EXECUTE, page_addr, core_.get_time(), cfg_);
    submit(event);
}

void FTL::block_erase(std::uint32_t block_addr)
{
    FlashEvent event(EventType::BLOCK_ERASE, block_addr, core_.get_time(), cfg_);
    submit(event);
}

void FTL::permanent_block_lock(std::uint32_t group_or_row_addr)
{
    FlashEvent event(EventType::PERMANENT_BLOCK_LOCK,
                     group_or_row_addr,
                     core_.get_time(),
                     cfg_);
    submit(event);
}
