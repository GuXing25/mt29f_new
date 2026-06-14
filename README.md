# MT29F2G01ABAGDWB-IT:G SPI NAND Flash Simulator

`mt29f_new` 是基于原 `../mt29f` 初级工程框架扩展出的 Micron MT29F2G01ABAGDWB-IT:G 软件仿真模型。原 `../mt29f` 工程未改动。

## 建模范围

- 阵列组织：2048 blocks，2 planes，每 plane 1024 blocks，每块 64 pages，每页 2048B main + 128B spare。
- 接口行为：SPI mode 0/3，x1/x2/x4 cache read/program load 命令抽象。
- 两级寄存器：2176B cache register 和 2176B data register。
- 读流程：`PAGE READ(13h)`、`READ FROM CACHE(03h/0Bh/3Bh/6Bh/BBh/EBh)`，并包含简化的 `30h/3Fh` cache random/last 流水读。
- 写流程：`WRITE ENABLE(06h)`、`PROGRAM LOAD(02h/84h/32h/34h)`、`PROGRAM EXECUTE(10h)`。
- 擦除流程：`BLOCK ERASE(D8h)`。
- Feature registers：A0h block lock、B0h configuration、C0h status、D0h die select。
- 约束：默认全片锁定、WEL 要求、坏块标记扫描、partial program 最多 4 次、ECC 区写入限制、锁定/永久锁定块写擦失败状态。
- OTP/参数/唯一 ID：支持 B0h CFG[2:0]=010 模式下的最小可读写模型。

电压、电流、封装尺寸和完整 ECC 算法未建模；ECC 状态和时序按照手册建立可扩展框架。

## 构建运行

```bash
cd /home/wsl/project/mt29f_new
make
./mt29f_new_sim
```

清理产物：

```bash
make clean
```

默认运行会创建 `mt29f_new_storage.bin`，约 272MiB，用于模拟完整阵列；`make clean` 会删除该文件。

未验证！！！
