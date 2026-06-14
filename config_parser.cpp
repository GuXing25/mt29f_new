#include "config_parser.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace {

// 去掉行首/行尾空白，避免配置文件中缩进或尾部空格影响 key/value 解析。
std::string trim(const std::string& value)
{
    std::size_t first = 0;
    while (first < value.size() &&
           std::isspace(static_cast<unsigned char>(value[first]))) {
        ++first;
    }
    std::size_t last = value.size();
    while (last > first &&
           std::isspace(static_cast<unsigned char>(value[last - 1]))) {
        --last;
    }
    return value.substr(first, last - first);
}

// 配置文件使用 # 作为行内注释起点；注释之后的内容不会参与解析。
std::string strip_comment(const std::string& line)
{
    const std::size_t pos = line.find('#');
    return pos == std::string::npos ? line : line.substr(0, pos);
}

// 允许 1/true/yes/on 等常见写法，便于手工编辑配置文件。
bool to_bool(const std::string& value)
{
    std::string lower = value;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return lower == "1" || lower == "true" || lower == "yes" || lower == "on";
}

// 根据基础几何参数重新计算派生字段，确保修改 main/spare/plane 后内部数量一致。
void set_derived(FlashConfig& cfg)
{
    cfg.page_size = cfg.main_size + cfg.spare_size;
    cfg.blocks = cfg.planes * cfg.blocks_per_plane;
    cfg.total_pages = cfg.blocks * cfg.pages_per_block;
    cfg.config_default = cfg.ecc_enable ? 0x10 : 0x00;
}

} // namespace

FlashConfig load_config(const std::string& filename)
{
    FlashConfig cfg;
    std::ifstream file(filename.c_str());
    if (!file.is_open()) {
        std::cerr << "[警告] 配置文件打开失败，使用 MT29F2G01 默认参数: "
                  << filename << std::endl;
        set_derived(cfg);
        print_config(cfg, filename);
        return cfg;
    }

    std::string line;
    while (std::getline(file, line)) {
        // 每行采用简单的 “KEY VALUE” 格式；空行和注释行直接跳过。
        line = trim(strip_comment(line));
        if (line.empty()) {
            continue;
        }

        std::stringstream ss(line);
        std::string key;
        std::string value;
        ss >> key >> value;
        if (key.empty() || value.empty()) {
            continue;
        }

        // 下面逐项把文本值转换成 FlashConfig 字段。
        // 未列出的 key 会被自然忽略，这样旧程序可读取带有额外字段的新配置。
        if (key == "CHIP_NAME") {
            cfg.chip_name = value;
        } else if (key == "STORAGE_FILE") {
            cfg.storage_file = value;
        } else if (key == "MAIN_SIZE") {
            cfg.main_size = std::stoi(value);
        } else if (key == "SPARE_SIZE") {
            cfg.spare_size = std::stoi(value);
        } else if (key == "PAGES_PER_BLOCK") {
            cfg.pages_per_block = std::stoi(value);
        } else if (key == "PLANES") {
            cfg.planes = std::stoi(value);
        } else if (key == "BLOCKS_PER_PLANE") {
            cfg.blocks_per_plane = std::stoi(value);
        } else if (key == "BAD_BLOCK_MARKER_COLUMN") {
            cfg.bad_block_marker_column = std::stoi(value);
        } else if (key == "MAX_PARTIAL_PROGRAMS") {
            cfg.max_partial_programs = std::stoi(value);
        } else if (key == "GUARANTEED_VALID_BLOCKS") {
            cfg.guaranteed_valid_blocks = std::stoi(value);
        } else if (key == "MAX_BAD_BLOCKS") {
            cfg.max_bad_blocks = std::stoi(value);
        } else if (key == "MAX_PERMANENT_LOCK_BLOCKS") {
            cfg.max_permanent_lock_blocks = std::stoi(value);
        } else if (key == "F_CLOCK_MHZ") {
            cfg.f_clock_mhz = std::stod(value);
        } else if (key == "F_DUAL_QUAD_IO_MHZ") {
            cfg.f_dual_quad_io_mhz = std::stod(value);
        } else if (key == "T_POWER_INIT_US") {
            cfg.t_power_init_us = std::stod(value);
        } else if (key == "T_WRITE_INHIBIT_GUARD_US") {
            cfg.t_write_inhibit_guard_us = std::stod(value);
        } else if (key == "T_READ_ECC_OFF_US") {
            cfg.t_read_ecc_off_us = std::stod(value);
        } else if (key == "T_READ_ECC_ON_US") {
            cfg.t_read_ecc_on_us = std::stod(value);
        } else if (key == "T_READ_ECC_ON_MAX_US") {
            cfg.t_read_ecc_on_max_us = std::stod(value);
        } else if (key == "T_PROG_ECC_OFF_US") {
            cfg.t_prog_ecc_off_us = std::stod(value);
        } else if (key == "T_PROG_ECC_ON_US") {
            cfg.t_prog_ecc_on_us = std::stod(value);
        } else if (key == "T_PROG_MAX_US") {
            cfg.t_prog_max_us = std::stod(value);
        } else if (key == "T_ERASE_US") {
            cfg.t_erase_us = std::stod(value);
        } else if (key == "T_ERASE_MAX_US") {
            cfg.t_erase_max_us = std::stod(value);
        } else if (key == "T_RCBSY_ECC_OFF_US") {
            cfg.t_rcbsy_ecc_off_us = std::stod(value);
        } else if (key == "T_RCBSY_ECC_ON_US") {
            cfg.t_rcbsy_ecc_on_us = std::stod(value);
        } else if (key == "T_RCBSY_ECC_ON_MAX_US") {
            cfg.t_rcbsy_ecc_on_max_us = std::stod(value);
        } else if (key == "T_RESET_READ_ECC_OFF_US") {
            cfg.t_reset_read_ecc_off_us = std::stod(value);
        } else if (key == "T_RESET_PROG_ECC_OFF_US") {
            cfg.t_reset_prog_ecc_off_us = std::stod(value);
        } else if (key == "T_RESET_ERASE_ECC_OFF_US") {
            cfg.t_reset_erase_ecc_off_us = std::stod(value);
        } else if (key == "T_RESET_READ_ECC_ON_US") {
            cfg.t_reset_read_ecc_on_us = std::stod(value);
        } else if (key == "T_RESET_PROG_ECC_ON_US") {
            cfg.t_reset_prog_ecc_on_us = std::stod(value);
        } else if (key == "T_RESET_ERASE_ECC_ON_US") {
            cfg.t_reset_erase_ecc_on_us = std::stod(value);
        } else if (key == "ECC_ENABLE") {
            cfg.ecc_enable = to_bool(value);
        } else if (key == "USE_MAX_TIME") {
            cfg.use_max_time = to_bool(value);
        } else if (key == "RESET_STORAGE_ON_START") {
            cfg.reset_storage_on_start = to_bool(value);
        } else if (key == "WP_PIN_LOW") {
            cfg.wp_pin_low = to_bool(value);
        } else if (key == "BLOCK_LOCK_DEFAULT") {
            cfg.block_lock_default = static_cast<std::uint8_t>(std::stoul(value, nullptr, 0));
        } else if (key == "DIE_SELECT_DEFAULT") {
            cfg.die_select_default = static_cast<std::uint8_t>(std::stoul(value, nullptr, 0));
        }
    }

    set_derived(cfg);
    print_config(cfg, filename);
    return cfg;
}

void print_config(const FlashConfig& cfg, const std::string& filename)
{
    // 启动时打印最终配置，尤其是派生出的 page_size/total_pages，
    // 便于确认当前后端存储文件大小和仿真几何是否匹配。
    std::cout << "\n========== Flash 芯片配置信息 ==========\n";
    std::cout << "[信息] 成功加载配置文件: " << filename << "\n";
    std::cout << "========== Flash Config ==========\n";
    std::cout << std::left << std::setw(28) << "chip_name:" << cfg.chip_name << "\n";
    std::cout << std::left << std::setw(28) << "read_id:" << "2C 24\n";
    std::cout << std::left << std::setw(28) << "main_size:" << cfg.main_size << "\n";
    std::cout << std::left << std::setw(28) << "spare_size:" << cfg.spare_size << "\n";
    std::cout << std::left << std::setw(28) << "page_size:" << cfg.page_size << "\n";
    std::cout << std::left << std::setw(28) << "pages_per_block:" << cfg.pages_per_block << "\n";
    std::cout << std::left << std::setw(28) << "planes:" << cfg.planes << "\n";
    std::cout << std::left << std::setw(28) << "blocks_per_plane:" << cfg.blocks_per_plane << "\n";
    std::cout << std::left << std::setw(28) << "total_blocks:" << cfg.blocks << "\n";
    std::cout << std::left << std::setw(28) << "total_pages:" << cfg.total_pages << "\n";
    std::cout << std::left << std::setw(28) << "t_read_ecc_on:" << cfg.t_read_ecc_on_us << " us\n";
    std::cout << std::left << std::setw(28) << "t_read_ecc_off:" << cfg.t_read_ecc_off_us << " us\n";
    std::cout << std::left << std::setw(28) << "t_prog_ecc_on:" << cfg.t_prog_ecc_on_us << " us\n";
    std::cout << std::left << std::setw(28) << "t_erase_block:" << cfg.t_erase_us << " us\n";
    std::cout << std::left << std::setw(28) << "t_rcbsy_ecc_on:" << cfg.t_rcbsy_ecc_on_us << " us\n";
    std::cout << std::left << std::setw(28) << "block_lock_default:" << "0x"
              << std::hex << std::uppercase << static_cast<int>(cfg.block_lock_default)
              << std::dec << " (all blocks locked)\n";
    std::cout << std::left << std::setw(28) << "config_default:" << "0x"
              << std::hex << std::uppercase << static_cast<int>(cfg.config_default)
              << std::dec << " (ECC default)\n";
    std::cout << std::right;
    std::cout << "==================================\n" << std::endl;
}
