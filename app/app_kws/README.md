# KWS (AIModel AOT)

`hi_realtek` 唤醒词，模型来自 `BB2U_KWS_AOT_SDK_V1.0.0` 的静态 AOT 导出包：

- `aimodel/lib/libaimodel.a` + `aimodel/include/`：模型专用代码 + CMSIS-NN，
  无 TFLite Micro 解释器；输入 `int8[1,3,40]`，输出 `uint8_t[1,1]`。
- `libkws_feature_cm55.a` + `kws_frontend.h`：16 kHz / 30 ms 窗 / 10 ms 步长
  的 mel 前端。
- `app_kws.c`：开一个 16 kHz 单声道 MIC RECORD track，把 15 ms 的
  codec 帧重新切成 160 sample tick 送前端，每 3 个 tick 调一次
  `aimodel_invoke()`；连续 3 次超过阈值后发布 `EVT_KWS_WAKE`。

## 资源

- `.aimodel.weights` / `.aimodel.persistent` 固定放在 Flash（`KEEP()` 见
  `aimodel_sections.ld`）。
- PSRAM1 的划分统一写在 `boards/rtl87x3g_evb.overlay` 的
  `psram1_layout`（`psram1_gui` / `psram1_kws`），
  arena/context 进 `psram1_kws`，GUI lower heap 进 `psram1_gui`，
  两边都按 DT 节点 + section 落位，C 代码里不再写死地址/大小。
  实测两颗都是 4 MiB：SPIC1 开头 32 KiB 给 KWS，其余空闲；SPIC3
  分成 DSP 512 KiB + GUI 3.5 MiB。DSP 确实会访问 PSRAM（去掉
  512 KiB 会导致 mailbox 复位）。
- 线程、互斥量、消息队列全部走 OSIF（`os_task_create` / `os_mutex_*` /
  `os_msg_*`）；工作线程栈 20 KB 由 OSIF 堆分配，优先级 0（最低），
  MIC 回调只做重切帧和入队。

## 与录音/通话共存

- `app_record_start()` 先 `app_kws_suspend()` 释放 MIC，失败时恢复。
- `app_record_stop_internal()` 结束后 `app_kws_resume()`。
- 来电/通话期间暂停，回到 idle 后恢复。

连续唤醒冷却 2 s；事件负载 `app_evt_kws_wake_t { uint8_t score; }`。

## 离线测试

构建时加 `-DAPP_KWS_USE_SAMPLE_PCM=ON` 可以不用麦克风，直接把 SDK 内嵌的
3 秒 `hi_realtek` PCM 喂进同一条前端/模型链路，日志会输出
`kws: prob=...` 和 `*** WAKE UP ***`。默认 OFF，发布固件走实时 MIC。
