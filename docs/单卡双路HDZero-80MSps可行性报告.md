# 单卡双路 HDZero 可行性报告（RTL8822BU / 80 MS/s）

日期：2026-12-22  
硬件：Realtek RTL8822BU，bus 2 port 19，USB 3 SuperSpeed  
构建：`scripts/gen_ninja.py` + `build_win.cmd`（`third_party/` 原文件未改，实验补丁只在 `build/patched/`）

## 结论

**RTL8822B LA 连续流硬件锁定为 64-bit / 8 B/sample。8822BU 连续 80 MS/s 物理不可行。80M 固件工作停止。**  
单卡同时直收两路 HDZero Wide（R1+R2，LO 居中、±18.5 MHz）因此不能作为 live 方案。

寄存器核查见第 2 节：`0x95C[11:8]` 的 `dma_type` 只改变 64-bit 字内有效位，`0x7C0[30:16]` 完成地址单位固定为 8 字节。没有可用于连续流的 32-bit / 4 B/sample 或 8-bit 捕获模式。80 MS/s × 8 B = 640 MB/s，超过 wifi-sdr 记载的 C2H 上限约 391 MB/s。

离线 DSP 台架表明：若将来能拿到连续 80 MS/s IQ，复混频 + 2:1 半带抽取可以把两路 Wide 分开并解码。瓶颈在 LA 环写宽度与 USB/C2H 连续搬运，不在 DDC。

已切换到后备路径：

1. 40 MS/s 双 Narrow 子集离线测试  
2. 仅双槽的快速 TDM（不扩展四路轮询）

## 1. 离线 80 MS/s 双路台架

输入：

- `dist/captures/diag_20261221_232121/raw_iq.cs16`（R7，40 MS/s，2 s）
- `dist/captures/diag_20261221_231226/raw_iq.cs16`（R7，40 MS/s，2 s）

合成：`scripts/synth_dual_hdz_iq.py`，升采样到 80 MS/s，偏置 −18.5 / +18.5 MHz。  
回放：`build/hdz_dual_replay.exe`。

单路基线（未合成）：

| 捕获 | frames | mosaic | block_edge_max |
|---|---:|---:|---:|
| 232121 | 128 | 10 (7.8%) | 2.91 |
| 231226 | 110 | 0 | 2.61 |

双路合成回放（2.0 s）：

| 条件 | CH0 frames | CH0 edge_max | CH1 frames | CH1 edge_max | DDC 耗时 | DDC 实时倍数 |
|---|---:|---:|---:|---:|---:|---:|
| 等功率 | 132 | 2.912 | 110 | 1.344 | 1.378 s | 1.45x |
| CH1 −6 dB | 131 | 2.911 | 110 | 1.339 | 1.405 s | 1.42x |
| CH1 −12 dB | 132 | 2.912 | 110 | 1.339 | 1.394 s | 1.43x |
| CH0 −6 dB | 132 | 2.912 | 110 | 1.341 | 1.401 s | 1.43x |
| CH0 −12 dB | 132 | 2.912 | 111 | 1.340 | 1.383 s | 1.45x |

DDC 单元测试：邻频抑制 64.9 dB，分块与整块最大差 1 LSB。  
±12 dB 远近功率差下两路帧数与等功率基本一致。CH0 的 mosaic 来自 232121 原捕获，不是合成引入。

## 2. RTL8822B LA 寄存器核查（先查后做）

只读核查 `third_party/kepyur/third_party/wifi-sdr/`：`src/la88xx.h`、`src/la88xx.cpp`、`src/fw/stream8822b.S`、`src/stream88xx.h`、`src/receiver.cpp`、`notes/wide-tap.md`、`external/devourer/src/LaCapture.cpp` 与 Jaguar2 `RtlJaguar2Device::la_capture`。未改 `third_party/`。未跑 GUI，未重建。dma 实测表来自 `notes/wide-tap.md` 与 `evidence/phase3-widetap-dma.txt`、`evidence/dual-path-tap-dma4.txt`（8812BU）。

### 2.1 五个问题

1. **LA 环是否始终写 8 B/sample（64-bit word）？是。**  
   `la88xx.h`：基带把样本写入 TXFF `0x20000..0x40000`，**8 bytes per sample**。`La8822b::kRingBytes = 0x20000` = 16384 samples。`snap()` 按 `kRingBytes / 8` 读 `uint64_t`。`stream8822b.S`：环为两个 64 KiB bank，**8 B/sample**；bank 末样本在 `base+0xfff8`。`Stream8822b::kBankSamples = kBankBytes / 8`。devourer `LaCapture::readback`：`finish_addr` 单位为 8 字节，每次 `addr += 8`，拼成一个 `uint64_t`。`dma_type` 只改变 64-bit 字里的有效位数，不改变环步长。

2. **是否存在可用于连续流的 32-bit / 4 B/sample 单天线捕获模式？否。**  
   `0x95C` 没有 sample-width 位。`dma_type 10` 的 toggle 掩码是 `0x00000000ffffffff`（32 有效位），环仍按 8 B/word 写；`wide-tap.md` 推断为 **双路** A/B int8 I,Q，不是单天线 4 B 环写。`packbench8822b.S` 把每个 8 B 字的低 32 位 gather 成 4 B/sample，是片上软件打包，不是 LA 捕获宽度；半包与 C2H DMA 不能同 bank 重叠。

3. **是否存在可用于连续流的 8-bit 捕获模式？否。**  
   没有 8-bit 环写。`dma_type 11` 把 int8 装进 64-bit 字（每路 4 字节 = 两个时刻的 I,Q），`latime --dma 11` 在 `rate_sel 0` 测得 **80.0 Mword/s**，环步长仍是 8 B。`wide-tap.md`：dma 11 为 snapshot-only。`usb2-bandwidth-ideas.md` 将「dma 11 一字两样」标为 dead：`rate_sel 1/2` 只跳字，字内两样仍相隔 160 MS/s。

4. **dma_type 0/1/4/10/11** 见下表。连续流路径 `receiver.cpp` 对 8822B 固定 `c.la.dma_type = kDmaBothPaths8822b`（值为 4）。

5. **寄存器** 见 2.3。`0x95C` / `0x7C0` / `0x8FC` 均无独立的 width/format 位。

**正式判定：8822BU 连续 80 MS/s 物理不可行。80M 固件工作停止。**  
连续流锁定 8 B/sample 时，80 MS/s × 8 B = 640 MB/s。`wide-tap.md`：80 MS/s（640 MB/s）与 dma 11 超过 C2H 上限约 391 MB/s，因此不能连续流。第 4.3 节里「80 MS/s × 4 B/复采样 ≈ 320 MB/s」是主机侧 int16 IQ 体积，不是 LA 环或 C2H 搬运宽度。

### 2.2 dma_type（`0x95C[11:8]`）

条件：BW80、vendor BW80 DFIR、`rate_sel 0`、dbg `0x880`。live bits 来自 snapshot toggle 掩码。

| dma | live bits | 内容 | 快照 / 连续流 |
|---|---|---|---|
| 0 | 24 | path A：I[11:0] Q[23:12]，post-DFIR | 实测；可连续流（40 MS/s 时 8 B/word） |
| 1 | 24 | path B 12+12 IQ，post-DFIR；= dma 4 的 B 半字 | 实测 |
| 4 | 48 | A 12+12 在 [23:0]，B 12+12 在 [47:24]，post-DFIR；B 超前 A 约 146 ns | 实测；40 MS/s 连续流，USB 字节数与 dma 0 相同（仍 8 B/word） |
| 10 | 32 | 推断：A 与 B 各 int8 I,Q，80 MS/s，pre-DFIR | 推断；环仍 8 B/word，不是 4 B/sample 捕获 |
| 11 | 64 | raw ADC：每路 4 字节 (I1,Q1,I0,Q0)；A=字节 0–3，B=4–7；160 MS/s/path | 实测；snapshot-only |

其余：dma 2、3、12–15 静态；5 与 4 在已测项上相同；6/7 推断 40 bit；8/9 推断 20 bit。`0x8FC` 选择器不改变 dma 0/10/11 的采样总线。

### 2.3 寄存器与位域

Jaguar2 8822B 使用 11AC 方言：`la_regs_8822b()` 窗口 `0x20000..0x40000`，`full_buff_capable = false`，`needs_la_clk = false`。`RtlJaguar2Device::la_capture` 对非 8821C 变体走这张表。

**`0x95C`（`rDMA_trigger_Jaguar2`，LA engine）**

| 位 | 含义 |
|---|---|
| [4:0] | trig sel；自由环写 3（REG） |
| [7:5] | rate：`fs = 80 MHz >> rate_sel`（0=80，1=40，2=20，3=10） |
| [11:8] | dma_type，选择采样总线与字内打包 |
| [23] | LA clock；仅 8821C cut B+，8822B 不用 |
| [31] | trigger edge |

`La8822b::configure` 写掩码 `0x80000FFF`。没有 width/format 位。

**`0x7C0`（MAC LA 控制）**

| 位 | 含义 |
|---|---|
| [0] | LA enable |
| [1] | BB-ADC poll |
| [2] | MAC-mode poll |
| [3] | MAC-event trigger source |
| [5] | manual REG trigger |
| [7:6] | MAC sig |
| [14:8] | post-trigger time |
| [30:16] | finish address，**单位 8 字节（TXFF）** |
| [31] | wrap |

自由环：`arm()` 写 `0xCB`（enable | poll | MAC-trigger | REG，永不触发）；`stop()` 写 `0x00`。完成地址以 8 字节为单位，是环步长固定为 64-bit 的硬件证据。

**`0x8FC`（BB dbg-port selector，整 dword）**  
devourer 默认 ADC path A 用 `0x880`。512 个选择器（`0x800–0x8FF`、`0xA00–0xAFF`）在 dma 0 下都给出同一 24-bit IQ 总线，只改字的高位。它不选择 32-bit 或 8-bit 捕获宽度。

**相关、但不是宽度位**

- `0x8B4[7]`：report update  
- `0x8F8[25:22]`：dbg-port header mux  
- `0x198C[2:0]`：11AC-2 dbg-port clock，配置写 7  
- `0x7CC`：trigger-time unit 在 Jaguar2 为 [20:18]；`[30]` full-buffer 仅 8821C/8822C/E，8822B 不能靠它改环几何或样点宽度  
- DFIR `0x948[29:28]` / `0x94C[29:28]` / `0xC20[31]` / `0xE20[31]`：改模拟/数字带宽与是否真 80 MS/s 抽头，不改 8 B/sample

## 3. 固件与主机栈约束

`third_party/kepyur/third_party/wifi-sdr/src/receiver.cpp`：

- USB 3 连续流上限 40 MS/s（`min_rate_sel = 1`）
- 80 MS/s（`rate_sel = 0`）只在 `allow_gapped` 下以 gapped 模式运行，文档值约 33% 采样
- `wsdr_probe`：`80 MS/s (--rate 0) cannot stream: add --gapped`

`src/fw/stream8822b.S`：LA 环为两个 64 KiB bank，8 B/sample。80 MS/s 时 bank 周期减半，连续模式要求每个 bank 在约 102 µs 内发完。gapped 模式每轮只采一个 bank，然后停 LA 再发，样本不连续。

未改 `third_party/`。为实测 80 MS/s，仅在 `build/patched/` 增加：

- `radio.cpp`：`rate_sel == 0` 时打开 `allow_gapped`
- `receiver.cpp`：环境变量 `FPV_FORCE_CONTINUOUS_80` 时把 USB 3 `min_rate_sel` 临时改为 0

默认产品路径仍是 40 MS/s 连续。

## 4. `--stream-test --rate 80` 实测

对照：`--stream-test 8 --rate 40`

- banks 38637 / expected 39062
- `bank_drops=5`，drop ratio 0.013%
- `ship_max_us=349`
- 通过

### 4.1 默认栈直接 `--rate 80`（未开 allow_gapped）

`normalized()` 把 `rate_sel=0` 钳到 40 MS/s。测试线程按 80 MS/s 等 bank，结果 `test=null`，`done=false`。  
这不是 80 MS/s 跑通，而是请求被静默降到 40。

### 4.2 允许 gapped 的 80 MS/s

- 实际 `first bank at 80.0 MS/s`
- 8 s 收到 21649 banks，连续 80 MS/s 期望 78125 banks，覆盖率 **27.7%**
- `seq_gaps=0`，`bank_drops=1`，`ship_max_us=618`
- `bank_drops / expected` 会给出 0.001%，这个比值不能用来判断连续能力；gapped 本来就不交付全部 bank

gapped 80 MS/s 能采到不连续 IQ，不够 HDZero 连续锁定。

### 4.3 强制连续 80 MS/s（`FPV_FORCE_CONTINUOUS_80=1`）

- 日志：`fastest continuous rate 80.0 MS/s`
- 几乎每个 bank 都 short / late skip
- 反复出现 `489 banks lost in a row`，随后 stream fault、reopen
- 8 s 测试未完成：`test=null`，`done=false`

强制连续 80 MS/s 在这块 USB 3 8822BU 上不可用。

带宽估算：单天线 80 MS/s × 4 B/复采样 ≈ 320 MB/s。当前 40 MS/s 连续路径 `ship_max_us≈265–349`，80 MS/s 连续需要大约一半的 bank 周期，主机/固件没有跟上。

## 5. 偏置接收与单路 VTX 锁定

Raceband 扫描时，R2 5695 MHz 曾锁定一次：

- `dist/captures/lock_scan/diag_20261222_000036`
- `VIDEO LOCKED`，133 帧，720x536，`block_edge_max=1.319`

随后复测：

| 条件 | 结果 |
|---|---|
| R2 正调 5695 MHz，40 MS/s | 未锁定，0 帧 |
| LO 5676.5 MHz（R2 在 +18.5 MHz），40 MS/s | 未锁定，0 帧 |
| R1/R3–R8 | 未锁定 |

40 MS/s 的奈奎斯特只有 ±20 MHz，Wide 27 MHz 信号放在 +18.5 MHz 会切边，本来就不能作为 80 MS/s 双路的替代。  
现有 HDZero watch 路径只接受 40 MS/s bank，无法在 live 80 MS/s 上做偏置锁定。  
第一次 R2 锁定之后发射机不再出图，后续正调也失败，因此 **80 MS/s 偏置单路锁定没有做成**。

## 6. 后备：40 MS/s 双 Narrow 子集

合成 `dist/captures/dual_hdz_synth/dual_narrow40.cs16`：两份 Wide 捕获保持 40 MS/s，偏置 ±10 MHz。  
回放时 DDC 输出 20 MS/s，再线性插回 40 MS/s 送给现有 HDZero 解码器。

| 解码器 | CH0 frames | CH1 frames | 说明 |
|---|---:|---:|---|
| Wide | 13（全 mosaic） | 0 | 源是 540p90 Wide，±10 MHz 时频谱重叠 |
| Narrow | 0 | 0 | 现有捕获不是 540p60 Narrow |

40 MS/s 双路只可能用于真正的 Narrow 17 MHz、间隔约 20 MHz 的一对频点（例如 F1+F2）。现有 Wide 捕获不能证明这条 live 路径可用。DDC 本身在 40 MS/s 输入下约 2.5x 实时。

## 7. 后备：独立双路快速 TDM

四路轮询保持原节奏，不扩展。仅当 `slot_count == 2` 时缩短 dwell：

- HDZero 280 ms，模拟 220 ms
- 空槽 HDZero 160 ms，模拟 120 ms

实现：`TdmScheduler::apply_profile(2)`。双路同时 live 仍需要两张网卡；单卡双槽只能轮询预览。

## 8. 当前 GUI 状态（2026-12-22）

live 界面已经能开关并显示单卡双路，但打开后的效果是双屏快速轮询，不是同时直收。

- 顶栏按钮：**单卡双路** / **单卡双路开**
- 顶栏状态：`单卡双路：关`，或 `单卡双路：开 · 轮询通道N · 非同时直收`
- 设置 → 硬件与接收：打开时显示 `单卡双路：开 · 双屏快速轮询 · 非同时直收`，关闭时显示 `单卡双路：关 · 用顶栏「单卡双路」开启`
- 当前接收路标题旁显示「轮询接收」，另一路显示「轮询冻结」
- 点按钮会切到双屏、只绑定 1 张网卡，并按双屏 dwell 轮询

`dual_hd_planner` 仍会计算两路是否理论上可同时直收，但 GUI 不会因此改去 80 MS/s 或 40 MS/s 双 DDC。

## 9. 下一步（若继续做单卡双路）

1. 先拿到连续 80 MS/s，否则不要把 Simultaneous80 接到 live GUI。  
2. 用 Narrow 图传重新抓 40 MS/s IQ，再跑双 Narrow 子集。  
3. 若坚持单卡双 Wide，需要新的 USB/固件连续 80 MS/s 路径，而不是 gapped 采样。

---

## 10. 补记（2026-12-22）

上文第 1–7 节的硬件核查、`--stream-test --rate 80` 日志和离线台架数字保持原样，不改写。第 8 节记录的是当时 GUI 仍走双屏快速轮询的状态，已经落后于当前源码。

当前源码相对该历史结论的变化：

- 顶栏 **单卡双路** 进入 `rx_mode=sim40m`，由 `RxSessionStateMachine` 管理。跨度合格时走 40 MS/s `RawDual` + 两路 `DdcKeep40`（保持 40 MS/s，不再抽到 20 MS/s 再插回）。跨度不合格时停在待配对，不会自动改去轮询。
- 单卡轮询改由顶栏 **轮询** / `T` / `--tdm-quad` 单独开关。
- 双 HDZero live 规划按 Narrow 17 MHz。R1+R2、R7+R2 超出 40 MS/s 窗口。F1+F2 可以通过规划。
- `--stream-test` 现在用覆盖率 ≥ 0.95、丢包比例 < 0.05、`restarts=0`、必须 `done` 作为通过条件。这与第 4 节里“gapped 80 MS/s 不能靠很低的 drop ratio 判连续能力”一致。
- 80 MS/s 连续流硬件结论不变：RTL8822BU 连续 80 MS/s 仍不可作为 live 路径。

当前已保存配置是双屏 `sim40m`、R1+R2，按现行规划会待配对。2026-12-22 仍保留的诊断抓包和无头探测全部是普通 `watch`，没有 `raw_dual` 会话。02:01–02:05 的 Raceband 探测全部 0 帧、未锁定。抓包事实见 `docs/单卡双路-最新记录-20261222.md`。本补记不判定 R2 异常或失锁的根因。
