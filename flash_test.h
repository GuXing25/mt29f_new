#ifndef FLASH_TEST_H
#define FLASH_TEST_H

#include "ftl.h"

// 运行一组面向 MT29F 模型关键路径的冒烟测试。
// 覆盖 READ ID、默认块保护、擦写、partial program、ECC spare 限制、
// cache random/last、参数页、OTP 以及 reset 后寄存器状态。
bool run_flash_test(FTL& ftl, const FlashConfig& cfg);

#endif
