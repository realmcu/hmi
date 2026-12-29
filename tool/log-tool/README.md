# Log Tools 使用说明

```text
tool/log-tool/
  DebugAnalyzer/          Windows：DebugAnalyzer.exe
  ConsoleDebugAnalyzer/   Linux x86_64：ConsoleDebugAnalyzer.out
```

两个版本是独立程序，必须使用同一份固件构建出的 trace。

Windows 工具（仓库内）为 Realtek Wiki 发布的 `DebugAnalyzer v4.0.0.28`；它只解 RTL8773G，
RTL8783G 需要 `v4.2.2.6` 或更新版本，见下文「RTL8783G（BB2Ultra）」一节。

## Windows

先关闭 PuTTY、串口助手等占用 `COM3` 的程序。当前 Windows 工作区映射为
`X:\workspace\watch-360360`。映射盘上的 EXE 可能被执行策略拒绝，因此使用
`capture-log.ps1` 先把工具和 trace 同步到 Windows 本地目录再运行：

```powershell
powershell -ExecutionPolicy Bypass -File X:\workspace\watch-360360\scripts\tool\log-tool\capture-log.ps1
```

脚本默认抓取 `COM3 @ 2000000`，可用 `-Port COMx` / `-Baud n` 覆盖。例如指定 `COM5`：

```powershell
powershell -ExecutionPolicy Bypass -File X:\workspace\watch-360360\scripts\tool\log-tool\capture-log.ps1 -Port COM5
```

工具和 trace 会复制到
`%USERPROFILE%\.rtl87-flash\log-tool` 后运行，避免直接执行映射盘上的 EXE。

开始抓取后还需要 reset 一次，板子才会重新输出 boot log。另开一个 Windows 终端执行：

```bat
%USERPROFILE%\.rtl87-flash\tool\mpcli\mpcli.exe -c COM4 -T RTL87X3G -M 5 -b 2000000 -r
```

成功时显示 `Reboot OK!`。如果接下来直接烧录，烧录脚本末尾的 Reboot 也可以替代单独的
reset。

成功日志应包含 `[BOOT]`、`ROM MP Loader`、`boot patch` 和 `osif-zephyr init success!`。当前 watch-360360 实测：单次复位启动为 45 行 `[BOOT]`，完整烧录过程为 659 行，
0 条解码错误；跨复位点可能出现 `DebugTool info: Maybe there are missing logs!`，这是
抓取切换提示，不等于解码错误。

按 `Ctrl+C` 停止后，`COM3_<时间>.log` / `.bin` 保留在工具实际运行的 Windows 目录：
`%USERPROFILE%\.rtl87-flash\log-tool\output\`，不会回拷到 Linux workspace。

## Linux

```bash
cd /home/wh/workspace/watch-360360/scripts/tool/log-tool/ConsoleDebugAnalyzer
chmod +x ConsoleDebugAnalyzer.out
./ConsoleDebugAnalyzer.out --help
ls /dev/ttyUSB* /dev/ttyACM*
./ConsoleDebugAnalyzer.out -p /dev/ttyUSB0 -b 2000000 -partNum RTL87X3G -f ./config.json
```

按 `Ctrl+C` 停止。`config.json` 已配置当前 watch-360360 工程的 trace 和输出目录；换固件后要同步更新 trace。Linux 版不能使用 Windows 的 `COM3`。

## 当前工程 trace

| 用途 | 文件 |
|---|---|
| ROM（`-ar` / `romTraceFile`） | `scripts/tool/log-tool/runtime-traces/RTL8773G/v1.14.3.2/ROM.trace` |
| Platform / App（`-apf`、`-aa` / `platformTraceFile`、`appTraceFile`） | `applications/bin/<app>.trace`（自动识别，本工程为 `applications/bin/watch360.trace`） |
| Upper stack（`-aus` / `upperstackTraceFile`） | `scripts/tool/log-tool/runtime-traces/RTL8773G/v1.14.3.2/upperstack.trace` |
| Patch（`-ap`、`-bpt` / `patchTraceFile`） | `scripts/tool/log-tool/runtime-traces/RTL8773G/v1.14.3.2/boot_patch0.trace` |
| DSP（`-da` / `-du` / `-dv`） | `scripts/tool/log-tool/runtime-traces/RTL8773G/v1.14.3.2/DSP_*.trace` |

App trace 必须取本次 `west build` 生成的 `applications/bin/<app>.trace`（本工程为
`applications/bin/watch360.trace`）。不能用 SDK
目录里预置的 `app_honeygui.trace` 或 `app_lvgl.trace` 代替：这些文件与当前 App 使用
相同的 trace 地址范围，但字符串表不同。同时传入会发生地址覆盖，OTA 等高频日志会被
错误解码成其他模块的文本。

runtime trace 不使用 `zephyrproject/realtek-app/bin/rtl8773g/trace` 的预置副本。当前
RTL8773G 板子的 runtime 是 Watch SDK `v1.14.3.2`，对应 sys patch `v1.0.90 / 97ecba95`、
stack patch `v0.0.113 / f952028a`、upperstack `v0.0.6`、DSP `V3.0.5.85`。工具只从
`runtime-traces/RTL8773G/v1.14.3.2` 加载这些文件，并按同目录 `manifest.json` 逐文件
校验 SHA256；校验失败会拒绝启动抓取。停止抓取后还会检查日志中的 Boot ROM 哈希、
Stack Patch `0.0.113.0 / f952028a`、Boot Patch 和 Upperstack 解码标记，全部匹配才
输出 `TRACE_EVIDENCE=OK`。

## RTL8783G（BB2Ultra）

RTL8783G 的日志编码和 RTL8773G 不同，8773G 的 trace 和工具不能直接解 8783G 的日志。
另外 8783G 的 runtime trace 在内部 SDK 发布包里（Wiki「BB2Ultra Common SDK」的
Trace 链接，标注**内部使用，不可给客户**），所以不入库，放在仓库外的本地目录即可。

### 工具版本

必须使用 **DebugAnalyzer v4.2.2.6 或更新**（Wiki「DebugAnalyzer Refactor Edition」，
页面里有各版本 zip 附件）。仓库自带的 `DebugAnalyzer/DebugAnalyzer.exe`（v4.0.0.28）和
`ConsoleDebugAnalyzer.out`（v1.0.2.4-port）只解得出 RTL8773G；抓 8783G 时 `.log` 里
只有版本头一行（实测 2026-12-28，`Parsing: Success` 但没有解码行）。

### trace 文件

runtime trace 来自 SDK 发布包 `RTL87X3G_MCU_SDK_Common_Zephyr_v1.0.0.21-trace.zip`
（v1.0.0.21，对应 sys patch `v1.0.90 / 97ecba95`、stack patch `v0.0.113 / f952028a`、
upperstack `v0.0.6`、DSP `V3.0.5.85`）。解压后按下表传给工具：

| 参数 | 文件（zip 内路径） |
|---|---|
| `-ar` | `ROM.trace` |
| `-ri` | `LOG1.h` |
| `-pi` | `patch_log.h` |
| `-spi` | `stack_patch_log.h` |
| `-aus` | `8783GBF/8M/upperstack.trace` |
| `-ap`、`-bpt` | `8783GBF/8M/boot_patch0.trace` |
| `-da` | `8783GBF/8M/DSP_APP.trace` |
| `-du` | `8783GBF/8M/DSP_SDK_AUDIO.trace` |
| `-dv` | `8783GBF/8M/DSP_SDK_VOICE.trace` |
| `-apf`、`-aa` | 本次构建的 `applications/bin/app.trace` |

`applications/bin/app.trace` 就是 build 目录下的 `zephyr/realtek_log.trace`（post_build
会复制到 `bin/`）；必须和板子上运行的 App 是同一次构建，换 App 后要重新拷。

### 抓取（板子接 Windows）

先启动工具，再复位板子：

```powershell
$t = "D:\trace8783"                        # trace 解压目录
$app = "X:\workspace\wifi-8783g\applications\bin\app.trace"
DebugAnalyzer.exe -j0 -fs -sp COM3 -br 2000000 `
  -ar "$t\ROM.trace" -ri "$t\LOG1.h" `
  -apf $app -aa $app -aus "$t\upperstack.trace" `
  -ap "$t\boot_patch0.trace" -bpt "$t\boot_patch0.trace" `
  -pi "$t\patch_log.h" -spi "$t\stack_patch_log.h" `
  -da "$t\DSP_APP.trace" -du "$t\DSP_SDK_AUDIO.trace" -dv "$t\DSP_SDK_VOICE.trace" `
  -fp "$t\out"
```

另开终端复位：

```bat
%USERPROFILE%\.rtl87-flash\tool\mpcli\mpcli.exe -c COM4 -T RTL87X3G -M 5 -b 2000000 -r
```

### Linux 上抓、回放到 Windows 解码

板子接在 Linux 时，先用 `ConsoleDebugAnalyzer.out` 抓（它不解码，但生成的 `.bin`
自带时间戳，可回放）。照同目录 `config.json` 的格式新建一份 8783 的配置
（下文记作 `config-8783.json`），把 `fmtStrFiles` 指向上面这些 trace 和
`applications/bin/app.trace`，然后启动工具并复位板子：

```bash
cd scripts/tool/log-tool/ConsoleDebugAnalyzer
./ConsoleDebugAnalyzer.out -p /dev/ttyUSB1 -b 2000000 -partNum RTL87X3G -f ./config-8783.json
```

把生成的 `output/devttyUSB1_*.bin` 拷到 Windows，用 `-ff`（Decode from File）解码，
参数同「抓取」一节，只把 `-fs -sp COM3 -br 2000000` 换成 `-ff -bp <bin 路径>`：

```powershell
DebugAnalyzer.exe -j0 -ff -bp "C:\cap\devttyUSB1_xxx.bin" -fp "$t\out" `
  -ar "$t\ROM.trace" -ri "$t\LOG1.h" `
  -apf $app -aa $app -aus "$t\upperstack.trace" `
  -ap "$t\boot_patch0.trace" -bpt "$t\boot_patch0.trace" `
  -pi "$t\patch_log.h" -spi "$t\stack_patch_log.h" `
  -da "$t\DSP_APP.trace" -du "$t\DSP_SDK_AUDIO.trace" -dv "$t\DSP_SDK_VOICE.trace"
```

### 成功解码的标志

实测 2026-12-28（复位启动）能看到：

- `[BOOT] BB2Ultra Boot ROM: 0x6785068f1165968e11f08ec47bfc7321`
- `[BOOT] Run into ROM MP Loader, wire mode:0x2, access flag:0x0`
- `osif-zephyr init success!`、`>>> SYS Patch`、`*** Booting Zephyr OS build ... ***`
- `>>> Stack Patch git_ver:0.0.113.0, commit-id:f952028a`、`UPPERSTACK init success!`
- `[APP] !**wifi demo start: rtl87x3g_watch/rtl8783gbf`、`[PATCH]`、`[MODULE_LOWERSTACK]`

上面 `Stack Patch` 一行是 v1.0.0.21 runtime 的值。如果板子烧的是
`scripts/tool/mpcli/fw/runtime_system_bin/RTL8783G` 自带的旧 runtime，这行是
`git_ver:0.0.111.0, commit-id:81d128fb`（sys patch 1.0.50 / a5947190）：trace 与
runtime 不是严格同版本，日志仍能解，但严格匹配要换同版本 trace 或先烧 v1.0.0.21 的 runtime。

### 纯 Python 解码器：rtklog.py（Linux / Windows / macOS）

`rtklog.py` 是纯 Python 3（stdlib only）的 RTL87x3G（BB2U）日志解码器，不依赖
ConsoleDebugAnalyzer / DebugAnalyzer，Linux、Windows、macOS 都能跑。支持：

- 0x10 FORMAT（按 TRACEADR 地址查 trace 字符串）、0x11 DIRECT 文本、0x01 STRING 表
- 0x17 LOWERSTACK（LOG1.h 索引，带 `LR[0x...]`）、0x18 INDEX / 0x19 STACK_INDEX
  （patch_log.h / stack_patch_log.h 索引的 `[PATCH]`/`[BOOT]` 日志）
- 特殊参数：`%s` 字符串 / BDADDR、`%b` 二进制、`%llx` UINT64（0x01/0x00/0x02/0x04 帧）
- 输入可以是 `cat` 的裸串口数据，也可以是 ConsoleDebugAnalyzer/DebugAnalyzer 写的带时间戳 `.bin`
- HCI snoop（87x3G 的 `0x15/0x16`、8762D 的 `0x24/0x2c` 帧）可以 `--cfa out.cfa` 输出成 btsnoop
  （HCI UART/H4，datalink 1002）文件，Wireshark / btsnoop 可打开

```bash
# 全量解码：用和 ConsoleDebugAnalyzer 同格式的 config.json（fmtStrFiles），
# LOG1.h / patch_log.h / stack_patch_log.h 在 trace 文件同目录自动查找
python3 scripts/tool/log-tool/rtklog.py capture.bin -f config.json -o out.log

# 只给 trace 目录（递归找 *.trace / LOG1.h 等）
python3 scripts/tool/log-tool/rtklog.py capture.bin --trace-dir /path/to/trace

# 只有 applications/bin/app.trace 时，只解 App 层（和旧版 rtklog.py 行为一致）
python3 scripts/tool/log-tool/rtklog.py capture.raw applications/bin/app.trace

# 同时导出 HCI snoop 的 btsnoop 文件（.cfa）
python3 scripts/tool/log-tool/rtklog.py capture.bin -f config.json -o out.log --cfa out.cfa

# 实时解析串口（需要 pyserial；Linux 用 /dev/ttyUSB1，Windows 用 COM3）
python3 scripts/tool/log-tool/rtklog.py -p /dev/ttyUSB1 -b 2000000 -f config.json \
    -o live.log --bin live.bin --cfa live.cfa
```

实时模式（`-p PORT`）等价于原版工具的抓取功能：边收边解码并打印/写 `-o` 日志、
`--bin` 按原版格式保存带主机时间戳的 `.bin`（可以再喂回 `rtklog.py` 或 DebugAnalyzer 回放）、
`--cfa` 存 btsnoop；`-b` 波特率默认 2000000，`--seconds N` 限时，`-q` 关闭 stdout 输出，
默认 Ctrl+C 停止。

闭环验证（2026-12-29）：同一份 8783G 抓包，rtklog.py 解出的 645 行（seq / 时间 / 模块 /
文本）与 Windows DebugAnalyzer 4.2.2.6 的解码结果逐行一致；8773G 的抓包回放也一致
（ConsoleDebugAnalyzer 1.0.2.5 目前只解 FORMAT/DIRECT，不解 lowerstack/patch，也不解
`secure_boot_failed_line %d` 这类缺参转义符，rtklog.py 按 Windows 版的规则处理）。

### RTL8762D（Bee2 / SBee2）日志

同一个 `rtklog.py` 也支持 Bee2 格式（8762D / SBee2，`TYPE_RTL8762D = 0x21`），按帧头自动切换：

- 帧：`7e <len> <payload> [0x20 <19字节时间戳>] 7e`，`checkSum = 0x7e ^ len ^ seq`
- payload：`seq(1) checkSum(1) tick16(2) type(1) subtype(1) body`
  - `0x00 DIRECT`：body 即文本（printf / DBG_DIRECT，8762D 日志绝大多数是这种）
  - `0x10 FORMAT`（DBG_BUFFER 日志）：`module(1) addr(3) argc(1) args(4*argc)`。
    `addr` 是 24 位虚拟地址：高字节选 trace 文件窗口，低 16 位是文件内偏移
    （ROM `0x00`、Platform `0x0A`、Upperstack `0x14`、App `0x80`、Patch `0xC0`），
    和官方 DebugAnalyzer 的 `FormatStringV2` 一致
  - `0x60 INDEX` / `0x61 STACK_INDEX`（`PATCH_PRINT_*` / `DBG_INDEX`）：
    `module(1) level(1) msgIndex1(2) msgIndex2(1) paraNum(1) args`，
    `msgIndex = msgIndex2 * 65536 + msgIndex1`，分别查 `Patch.h` / `Stack_patch.h`
    里的 `#define NAME index // "格式串"`（和 87x3G 的 `patch_log.h` 同格式，也支持十六进制 index）
  - type `0xF9` LOWERSTACK（`DBG_LOWERSTACK`）：`msgIndex(2) fileNum(1) lineNum(2) paraNum(1) args`，
    查 `LOG1.h` 索引表（打印 `[MODULE_LOWERSTACK] File[xxx], Line[xxxx] ...`）
  - `0x40 STRING` / `0x30 BDADDR` / `0x50 BINARY` / `0x80 DOUBLE`：特殊参数，先各自的
    队列里入队，后面 FORMAT/INDEX 帧里的 `%s` / `%b` / `%llx` 等魔法值（0xDA/0xCD/0xBD/0xDF/0xDE）
    按出现顺序消费
  - 未知 subtype：输出 `Invalid subType: <xx>`（官方 `LogErrorMessage` 行为）
- trace：把 8762D 的 `.trace`（平铺字符串表，没有 TRACEADR 头）放进 `fmtStrFiles` 对应槽位
  （`appTraceFile` 默认按 App 窗口 `0x800000` 寻址，`romTraceFile` / `platformTraceFile` /
  `upperstackTraceFile` / `patchTraceFile` 分别对应其它窗口；`--trace-dir` 里按文件名
  `rom/platform/upperstack/app/patch` 猜测窗口，缺省当 App trace）。索引头
  `LOG1.h` / `Patch.h` / `Stack_patch.h`（或 `patch_log.h` / `stack_patch_log.h`）在
  trace 同目录自动查找；8762D 工程 `wristband/tools/log/log-tool/default.ini` 里有各槽位名称。

```bash
python3 scripts/tool/log-tool/rtklog.py capture.bin -f <8762d config.json>
```

验证（2026-12-29）：对 8762D 工程的 3 份 DataFile（`COM10_*.bin`）和 1 份 8762D 板子实抓，
rtklog.py 与 `ConsoleDebugAnalyzer.out -partNum RTL87X2D` 能解出的行逐行一致（298 行里 294 行
完全相同；剩下 4 行是 `%s` 参数为 0xdadadada 时工具打印乱码，我们打印 `!!ERROR!!`）。
另外官方 1.0.2.5 会跳过 `level != 0x80` 的 DBG_BUFFER 帧（错误级日志），rtklog.py 也一起解
（`COM10_2026-12-09_14-08-10.bin` 多解出 44 行 `[OS]/[EFLASH]` 等 buffer 日志）。

## 常见问题

- `对端口“COM3”的访问被拒绝`：串口被其他工具占用，先关闭占用程序。
- 只有版本头和很小的 `.bin`：通常是板子已经启动完才开始监听；先启动 `DebugAnalyzer.exe` 或 `ConsoleDebugAnalyzer.out`，再复位板子。
- 日志乱码、缺少参数或模块错误：trace 与固件版本不匹配，重新使用同一次构建的 trace。
- `Mismatched parameter type "Other" and symbol "%s"`：若模块名和格式串本身正确，检查应用日志是否把裸字符串直接传给 trace；字符串参数必须使用 `TRACE_STRING()` 包装。
