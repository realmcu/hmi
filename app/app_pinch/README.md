# app_pinch — double-pinch (Apple-CNN lite) inference

当前阶段：把 `apple_cnn_lite` 模型（147,952 B，输入 `1 x 100 x 7` int8）通过
TFLite Micro + CMSIS-NN 集成到 wristband app。模型不再占用 APP 区，而是单独
放到 USER_DATA2（`0x00C7C000`）的 XIP Flash 中，并在 `main()` 后的模块 init
里跑一次 boot probe。通过 SWD 读取 `g_pinch_probe_rc`（0 = 成功）和
`g_pinch_arena_used`（约 41 KB），或看启动日志 `PINCH: probe rc=0 arena=...`。

## D1 真机部署结果（2026-12-29）

`./tools/mpcli/flash_local.sh flash` 一次烧录两个镜像：
- APP：`build/bin/wristband_MP.bin`，payload 264,232 B / APP 区 409,600 B，
  余 145,368 B（MP 文件 264,744 B 含 512 B 头），地址 `0x0082C000`
- 模型：`build/bin/pinch_model_MP.bin`，payload 147,952 B，地址 `0x00C7C000`

```text
wristband: cpuclk 40 -> 100 MHz (set100=1)
PINCH: model probe start
PINCH: probe rc=0 arena=41364
wristband: app ready
health: worker started LSM6DSO 104Hz
```

资源占用：
- 模型 XIP：`.rodata.pinch_model` 放在 USER_DATA2 `0x00C7C000`，147,952 B
  （16 字节对齐，链接脚本显式 KEEP）；`pinch_model.bin` SHA-256 与源模型一致。
- 静态 RAM：`APP_DATA_ON` 使用 70,880 / 72,704 B（71 KB），余 1,824 B；
  `HEAP_DATA_ON` 从 41 KB 减到 40 KB（`APP_GLOBAL_SIZE` 70 KB → 71 KB）。
- tensor arena：静态 41,984 B，实测 `arena_used=41,364 B`（余 620 B）。
- 构建：TFLM 全局 `-Os`，CMSIS-NN 全量 `-Ofast`（模型移出 APP 后不再为
  Flash 牺牲性能）；C++ 链接需 `-Wl,--undefined=_sbrk` 让 `-lnosys` 提供
  newlib 堆。
- 真机 boot probe 耗时：约 **210 ms**（100 MHz；40 MHz 时约 528 ms）。
- CPU 主频：`main()` 调用 `set_system_clock(SYSTEM_100MHZ)` 并打印实际
  `get_cpu_clock()`，日志确认 `cpuclk 40 -> 100 MHz (set100=1)`。
  原先 `PackageID 0xb2`（`RTL8762CK_VD`）在 Patch 的
  `RTL8762CK_VD_BITMAP` 里只允许 `SUPPORT_60M_PLL_CPU_CLOCK`，导致 90/100 MHz
  被拒绝；已基于 `HoneyPatch` `release/sbee2-master-v0.0.r239`
  （版本 0.0.241.14，commit `67d84a35`）把该包 CPU PLL 上限放开到
  `PLL_100MHZ` / 100 MHz，重编 Patch 并烧到 `0x00803000`。
  仓库内只保留新的 100 MHz Patch：
  `tools/firmware/Patch_MP_release_0.0.241.14_67d84a35-1fbf72cebbaccac2e96f240fd6369e36.bin`。
- FlashDB 使用 USER_DATA1（3600 KB）：`env` 64 KB、`fdb_tsdb1` 1024 KB、
  `bf_data` 2512 KB。首次烧录/改分区后首次启动会花约 9 秒格式化大分区，
  之后启动恢复正常。
- IMU：LSM6DSO 配置 104 Hz 六轴 FIFO（100 ms 轮询），现有双击/计步/事件
  路径在 worker 中 4:1 抽取回 26 Hz。
- 真机 Flash 实测：`RDID=0x856017`（容量码 `0x17` = 8 MB）；ROM 分区表
  `bank0=568 KB`、`bank1=0`、`OTA_TMP=400 KB`、`FTL=16 KB`，其中 APP 为
  BANK0 内 400 KB 子区。`FLASH_TOTAL` 查询在该 ROM 中返回 0。

后续步骤：
- 在独立 pinch 任务中做 104 Hz → 100 Hz 重采样，接 1 秒滑窗与推理；
- 从 `health_hrm` 取 VC930x 100 Hz HRV 模式原始 PPG（`driver_vc930x_get_sigppg`），
  时间对齐并做训练集 mean/std 归一化；
- 在独立任务里跑 `pinch_predictor_run()`，接阈值/去抖并发布 pinch 事件。
