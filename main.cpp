#include "config_parser.h"
#include "flash_core.h"
#include "flash_hardware.h"
#include "flash_test.h"
#include "ftl.h"

#include <exception>
#include <iostream>

int main(int argc, char** argv)
{
    // 默认读取工程内的 mt29f_new.conf；也允许命令行传入其他配置文件用于对比实验。
    const std::string config_path = argc > 1 ? argv[1] : "mt29f_new.conf";

    try {
        // 构造顺序体现模型层次：配置 -> 芯片元数据 -> 核心状态机 -> 命令封装层。
        FlashConfig cfg = load_config(config_path);
        FlashChip chip(cfg);
        FlashCore core(chip, cfg);
        FTL ftl(core, cfg);

        const bool pass = run_flash_test(ftl, cfg);
        std::cout << "Done. Time: " << static_cast<long long>(ftl.time_us() + 0.5) << " us\n";
        std::cout << "Test Result: " << (pass ? "PASS" : "FAIL") << "\n";
        return pass ? 0 : 1;
    } catch (const std::exception& ex) {
        std::cerr << "[致命错误] " << ex.what() << "\n";
        return 2;
    }
}
