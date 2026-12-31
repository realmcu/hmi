# app_pinch — double-pinch (Apple-CNN lite) inference

当前阶段：把 `apple_cnn_lite` 模型（147,952 B，输入 `1 x 100 x 7` int8）通过
TFLite Micro + CMSIS-NN 集成到 wristband app。模型不再占用 APP 区，而是单独
放到 USER_DATA2 的 XIP Flash 中：`0x00C7C000` 起是 1 KB 的 `T_IMG_HEADER`
（`image_id = 0xFFFD / IMAGE_USER_DATA2`），模型 payload 在 `0x00C7C400`；
在 `main()` 后的模块 init 里跑一次 boot probe。通过 SWD 读取
`g_pinch_probe_rc`（0 = 成功）和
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

## USER_DATA2 可 OTA 化（2026-12-29）

模型镜像前面加上 1 KB `T_IMG_HEADER`（`image_id = 0xFFFD / IMAGE_USER_DATA2`，
与 APP 镜像同格式），布局变为：

| 地址 | 内容 |
| --- | --- |
| `0x00C7C000` | 1024 B `T_IMG_HEADER`：`ic_type=9`、`image_id=0xFFFD`、`payload_len=147,952`、`sha256`、`git_ver=1.0.0.0` |
| `0x00C7C400` | tflite 模型 payload（147,952 B） |

- `app.ld`：`.rodata.pinch_model USER_DATA2_ADDR + 1024`（`USER_DATA2_MODEL_ADDR`），
  `_binary_pinch_model_tflite_start` = `0x00C7C400`。
- `CMakeLists.txt`：模型打包由 `prepend_header -m 2`（只加 MP 头）改为 `-m 1`
  （MP 头 + 1 KB image header）。`pinch_model_MP.bin` = 512 B MP + 1024 B header +
  147,952 B = 149,488 B；`honeyota inspect` 识别为 `0xfffd (UserData2) 1.0.0.0`。
- BLE OTA（HoneyOTA normal 模式）直接推 `pinch_model_MP.bin`：
  `START_DFU` 带 image_id `0xFFFD` -> 数据写 `0xC7C000..` -> `VALID_FW` 校验
  header 的 SHA-256 -> `ACTIVE_IMAGE_RESET` 清掉 `not_ready` -> 复位。
  实测：`Transfer: 148964 bytes`，`PINCH: probe rc=0 arena=41364`；
  读回 `0xC7C000` 的 header `ctrl_flag=0x1970`（not_ready=0）、`image_id=0xFFFD`；
  `0xC7C400` 起为 `TFL3` 模型。
- HoneyOTA postcheck 对非 APP 镜像（`image_id != 0x2793`）不再拿 FFD4 的 APP
  版本比对，重连成功即 `verified=True`。
- 兼容：USER_DATA2 里是旧布局（裸模型在 `0xC7C000`）或空数据时，新 app 的
  flatbuffer verifier 直接返回 `PINCH: probe rc=-1`，不会死机；重新烧带 header
  的 `pinch_model_MP.bin` 即可恢复。

## 推理链路（IMU + PPG，2026-12-29）

`app_pinch.c` 现在是一个 100 Hz / 1 s 窗 / 0.25 s 步长的双捏检测 worker
（和 `pinch-train` 的 `stream_eval` 一致）：

- 输入：`health_worker` 每对 104 Hz LSM6DSO 采样调用 `app_pinch_feed_imu()`，
  在 100 Hz 网格上 ZOH 重采样；`health_hrm` 的 VC930x 25 Hz PPG 调
  `app_pinch_feed_ppg()`（`app_pinch_init` 里 `health_hrm_set_continuous(true)`
  让 PPG 不再只按 5 分钟一次 60 s 的 spot 跑）。
- 7 通道顺序 `PPG_mean, AccX, AccY, AccZ, GyroX, GyroY, GyroZ`；z-score 用
  `pinch-double-pinch-v2-apple-lite` 的训练 mean/std，clip ±10，
  按 int8 量化（scale `0.07658794522285461`, zp `-2`）填 700 B 输入，
  `pinch_predictor_run()` → `pinch_predictor_output()` int8 → 概率
  `(raw + 128) * 0.00390625`。
- 单位换算（设备 → OpenWatch 训练单位）：加速度 `x -8`（512 LSB/g → 约
  4096 LSB/g，且三轴方向相反：静止时本机重力在 -Z，训练数据在 +Z）；
  陀螺 `x -0.875`（8.75 mdps/LSB → 0.01 dps/LSB，同样取反）；
  PPG 绝对刻度未知，训练里 PPG 的 z 只有约 0 +-0.05，所以用**窗口内
  mean/std 归一化到 0.01 ± 0.05**（不依赖原始刻度；无 PPG 时填 0）。
- 事件状态机：`prob >= 0.95` 的窗口出现 1 个即触发 → 发布 `EVT_PINCH`
  （`app_event_defs.h`, 0x1202, payload `uint8_t` 百分比）+ 日志
  `PINCH: detected p=..% n=..`；触发后 `prob` 须连续 1 s 低于 0.5 才允许
  下一次触发（避免一次动作或分数停在高位时重复上报）。
- 佩戴门控：VC930x 判定未佩戴时不触发；佩戴状态未知时不拦截。状态随
  `PINCH: score=.. wear=..` 打印，并约每秒经 0x0A 日志流发一行
  `[I] pinch.wear=N`（0 = 未佩戴，1 = 佩戴，2 = 未知）。
- 每次推理打 `PINCH: score=..% ppg=..`（约 4 次/秒）；`app_pinch_last_percent()`
  / `app_pinch_event_count()` 可查询。
- 原始数据流（0x0A）：每 0.25 s 把刚凑满的 25 个 100 Hz 样本拆成 3 行文本
  （10 + 10 + 5 个样本）发出，行格式
  `[D] pinch.raw: s=<seq> ax,ay,az,gx,gy,gz,ppg; ...`。`s=` 是该行第一个样本的
  全局序号（每来一个 100 Hz 样本 +1）；手机用「上一行起始序号 + 本行样本数」
  对比下一行的 `s=` 判断丢了多少个样本。

真机（开发板，未佩戴）验证：`PINCH: probe rc=0`，静置时 score 0–6%，无
误触发；推理约 250 ms 一次（与 0.25 s 步长一致），`health` 等其它任务正常。
未佩戴时 VC930x 的 `fifo_sigframe_num = 0` → `ppg=0`，PPG 通道的实机数据
还需戴在手腕上确认。
