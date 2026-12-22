# 水下下落实验记录仪

用于缩比模型水下下落实验的传感器记录板、STM32 固件与跨平台桌面上位机。工程包括 KiCad 硬件、STM32 C++20 固件、Rust/Tauri 2 + Vue 3 桌面上位机、主机测试、数据导出工具及 GitHub Actions 跨平台发行工作流。

设计目标：PCB 不超过约 30 × 30 mm，电池可叠放；实验水深约 0–5 m（MS5837-02BA01 量程 2 bar ≈ 10 m 水深）；单轮记录 1–600 秒（默认 10 分钟）。硬件采样、固件通信、数据读写与离线/实时 3D 姿态分析已闭环完成；水下长期密封、极端冲击和现场磁环境标定仍需按实际实验工况验收。

## 工程目录

~~~text
underwater-test/
├── README.md                  项目总览、构建、烧录、实验流程与跨平台发布
├── agent.md                   开发维护约束、验证命令与已知边界
├── .github/workflows/
│   └── release.yml            GitHub Actions 自动构建 Windows/Linux/macOS 安装包与固件 Release
├── hardware/                  KiCad 原理图、PCB、项目与本地器件库
│   ├── underwater.kicad_pro
│   ├── underwater.kicad_sch
│   ├── underwater.kicad_pcb
│   └── README.md              早期原理图设计说明，具体连接以当前KiCad工程为准
├── host/                      ZJC 上位机（Tauri 2 + Vue 3：串口直连、分组下载、3D 姿态实时监测/校准与离线分析）
└── firmware/
    ├── app/                   C++ 主程序、配置、任务调度
    ├── components/            传感器、Flash、配置、UTC、记录、命令及基础组件
    ├── platform/stm32/        STM32 HAL 适配与初始化桥接
    ├── mcu/                   CubeMX 自动生成文件，保持不修改
    ├── tests/                 主机 C++ 与 Python 测试
    ├── tools/                 串口导出及 CSV 解码
    ├── docs/                  日志协议、测试说明与验证记录
    ├── xmake.lua              编译、镜像生成及烧录入口
    └── README.md              固件详细说明
~~~

## 硬件与采样

| 功能 | 器件 | 当前固件设置 |
|---|---|---|
| 主控 | STM32L432KCU6 | Cortex-M4F，80 MHz |
| 加速度/角速度 | ICM-42688-P | 两路均1000 Hz、±16 g / ±2000 °/s |
| 地磁 | LIS2MDL | 100 Hz，I²C |
| 压力/温度 | MS5837-02BA01 | 压力目标50 Hz，温度约10 Hz，OSR4096 |
| 数据保存 | W25Q256JVEIQ | 32 MiB，SPI，4字节地址 |
| 校时 | STM32内部LSI RTC | 上位机手动UTC校准；内部RC粗略，重启后需重校 |
| 电池充电 | BQ24074 | 单节4.2 V锂电池，电源路径管理 |
| 系统电源 | TPS63031 | 固定3.3 V，关闭省电模式 |
| 磁控开关 | DRV5032FB + TPS22919 | 磁铁靠近关机，移走开机 |

当前KiCad的IMU为U110 ICM-42688-P，固件采用单片选SPI与六轴FIFO，加速度及陀螺仪均为1 kHz。PA4片选、PA0接INT1；旧网络名称仍保留。接线与待验收事项见[硬件说明](hardware/README.md#icm42688-wiring)。

ICM-42688-P加速度最大量程为±16 g，不能替代BMI088的±24 g抗饱和能力；需先确认入水/触底冲击不会超量程。原生坐标与板坐标仍需实板验证，不能沿用旧BMI088的安装轴映射。Python和Rust读端按各会话有效量程换算，保留旧24 g记录的比例；缺少或无效量程时保留原始值，不猜物理单位。

电源路径：

~~~text
外部5V ── BQ24074 ── SYS ── TPS22919 ── VCC ── TPS63031 ── 3.3V
电池 ──── BQ24074      └── DRV5032FB ── TPS22919 ON
~~~

SYS是BQ24074的OUT输出网络，并非固定5 V。霍尔始终由SYS供电；ADC分压和后级负载位于开关后的VCC侧。关机仍可充电，充电器、霍尔及电池保护板仍有静态耗电。

## 编译与烧录

将以下工具的 bin 目录加入 PATH：

- xmake（本工程已在 2.9+ 验证）。
- ARM GNU Toolchain：`arm-none-eabi-gcc` / `g++` / `objcopy` / `size`。
- OpenOCD，用于通过 DAPLink（CMSIS-DAP）经 SWD 烧录。
- 本机 C++ 编译器（Windows 用 MinGW `g++`，Linux 用系统 `g++`）用于主机 C++ 测试；Python 3 用于数据解码和相关测试。

在 `firmware` 目录运行：

~~~bash
# Windows 首次配置（Linux 需额外加 --sdk=/usr）
xmake f -c -p cross -a arm --host_tests=n --hardware_test=n --autostart=n -m release -y
xmake
xmake run
~~~

xmake 生成 `underwater.elf` / `.hex` / `.bin`。`xmake run` 使用 OpenOCD 和 DAPLink 通过 SWD 烧录当前固件，校验并复位目标板。烧录前接好目标板电源、GND、SWDIO、SWCLK（板载 6-pin 1.27 mm 排针：Pin 1 方焊盘 = SWCLK，Pin 2 = SWDIO，Pin 3 = UART1_RX，Pin 4 = UART1_TX，Pin 5 = GND，Pin 6 = +5V）。

只预览烧录命令、不访问硬件：

~~~bash
xmake run underwater preview
~~~

xmake 会记住当前配置。主机测试配置下，`xmake run tests` 执行测试，不会烧录。构建产物默认位于 `firmware/build/`，不提交到 Git。

### 可选构建模式

直接通过xmake选项切换，无需额外构建脚本：

~~~powershell
# 上电自动记录
xmake f --autostart=y --hardware_test=n
xmake

# 上板测试模式，禁止记录
xmake f --autostart=n --hardware_test=y
xmake

# 正常手动记录
xmake f --autostart=n --hardware_test=n
xmake
~~~

各模式统一输出到build/cross/arm/release/，xmake run烧录当前模式。MCU源码、头文件目录、CPU/FPU/ABI和链接脚本从mcu/Makefile读取。CubeMX重新生成后执行xmake f -c，再执行xmake -r。

## 软件结构

- app负责对象装配、采集调度和实验状态；入口是app/src/main.cpp。
- components/utc提供Unix/公历换算、RTC抽象和会话UTC锚点；components/settings使用最后4KiB保存行为配置，均不依赖STM32 HAL。
- components中的驱动通过SpiDevice、I2cDevice、Clock、NorStorage接口访问硬件，不依赖STM32 HAL。
- platform/stm32实现HAL适配，复用CubeMX初始化并修正GPIO、SPI数据宽度/时钟、ADC采样时间。
- mcu/保留原生成文件，不直接修改。更换CubeMX配置后重新编译并验证桥接层兼容性。
- 使用硬件FIFO、定长记录队列、异步Flash编程和页读回校验；没有RTOS，不使用动态内存、异常或RTTI。

[固件详细说明](firmware/README.md) · [日志格式](firmware/docs/log-format.md) · [测试说明](firmware/docs/testing.md) · [验证记录](firmware/docs/verification.md)

## 实验操作

串口：USART1，PA9=TX、PA10=RX，460800/8N1，使用3.3 V逻辑USB转串口，TX/RX交叉连接并共地。命令以换行结束。

| 命令 | 作用 |
|---|---|
| help | 命令帮助 |
| info | 设备协议版本及可下载记录区容量 |
| time | 查询本次启动是否已经上位机校准UTC及当前粗略时间 |
| time set Unix毫秒 | 仅空闲时设置UTC；建议在上位机点击“校准 UTC” |
| config | 当前行为配置及是否已保存 |
| config set 秒数 自动开始 水面压力Pa | 空闲时原子应用RAM配置；秒数1–600，自动开始0/1，压力30000–200000 |
| config save | 空闲时保存并读回验证配置 |
| sensors | 器件初始化结果及即时传感器值 |
| status | 记录状态、电压、末地址、计数及错误 |
| sessions | 空闲时列出已索引的实验会话编号、地址范围、记录数及UTC状态 |
| zero | 空闲时设置当前压力为水面基准 |
| start | 开始记录，保留旧数据 |
| stop | 排空队列、提交并校验最后记录，等待STOPPED |
| dump 地址 长度 | 空闲时导出Flash原始二进制 |
| clear YES | 空闲时自顶向下清空已用实验日志区，保留最后4 KiB已保存配置 |
| erase YES | 擦除整颗Flash、所有历史实验及设备配置 |
| flash_test YES | 擦除并测试最后4 KiB保留扇区；存在已保存配置时拒绝 |

建议流程：移走磁铁上电 → 等待READY → 用上位机校准UTC并检查状态 → sensors/status检查 → 水面静置并zero → start → 实验 → stop → 收到STOPPED后贴磁铁关机。未校时也允许记录，但对应会话没有有效UTC。

磁铁会直接切断电源，软件无法延缓断电。未停止就关机，可能丢失RAM缓存及正在编程的页；此前完整页通过CRC识别。采样前将操作磁铁移远，避免地磁测量受到干扰。

默认最多记录10分钟，可在上位机或通过串口将单轮时长设为1–600秒；空间不足、存储故障或低电压也会停止。Flash写满后不覆盖、不自动擦除。连续记录的丢弃计数、FIFO丢失事件和I/O错误应为零，否则需检查本轮数据质量。

## 时间戳

每条记录保存uint32相对时间，单位µs；CSV字段为time_us，并用session区分记录会话。处理start时读取TIM2作为时间原点，不是模型释放或入水瞬间。新版会话元数据UWCFG002可在本次上电已校准时额外记录UTC毫秒锚点，离线CSV附`utc_ms`/`utc_iso`，旧日志或未校时的会话留空。LSI是内部RC而不是晶振，随温度和器件漂移；UTC是粗略估计，不能代表微秒精度的同步采样。未确认RTC备份域独立供电，因此重启后必须重新校时。

TIM2按1MHz计数，1µs是计数分辨率，不代表采样时刻有1µs精度。加速度和陀螺仪按FIFO计数两侧的最新INT1 DRDY快照、一次重试及必要时TIM2回退，以标称1 ms周期回推；同包两条记录时间相同；地磁使用读取完成时间；压力使用转换中点估计。具体规则、标志和限制见[固件时间戳说明](firmware/README.md#时间戳与同步限制)。

已知问题（尚未修复）：首个压力结果可能来自start之前启动的转换，估计时刻早于本轮原点时，uint32减法可能下溢，出现接近4294967296µs的异常时间。正式实验前需要补跨会话边界处理及回归测试；当前不能假定所有time_us都在本轮10分钟范围内。

## 数据导出

先保持固件空闲，再在firmware目录执行：

~~~powershell
python -m pip install pyserial
python tools/dump_serial.py COM5 experiment.bin
python tools/decode_log.py experiment.bin experiment.csv --density 997
~~~

只需给串口导出工具安装pyserial；离线CSV解码使用Python标准库。保留原始bin文件，解码会校验页CRC。CSV保留原有列，并在末尾附加`utc_ms`、`utc_iso`；旧日志或未校时会话这两列为空。460800波特率导出约20 MB数据约需8分钟（可用 `--sessions` 查看组列表、`--session N` 选择单组下载、`--clear-yes` 清空日志区）。

压力深度由温补压力、水面基准和水密度计算；压力分辨率不等于测深准确度。时间戳包含FIFO回推和转换中点估计，不能视为已完成精密同步标定。

## 上位机

`host/` 使用 Rust + Tauri 2 + Vue 3 独立构建，支持 **Windows、Linux、macOS**。本地开发需 Node.js 20+、Rust 工具链及对应平台 WebView 依赖（Windows 为 Visual Studio C++ Build Tools + WebView2；Linux 为 `webkit2gtk-4.1`、`libudev`、`libdbus`、`libusb`、`librsvg`；macOS 为 Xcode Command Line Tools）；在 `host` 目录执行：

~~~bash
npm ci
npm run tauri dev
~~~

`npm run dev` 仅启动前端预览，不能连接串口。桌面端仅保留 USB 转串口连接（460800/8N1），需搭配本项目配套固件（若在 Linux 上打开 `/dev/ttyUSB*` 提示 `Permission denied`，请将当前用户加入 `uucp` 或 `dialout` 组并重新登录）。

- **串口连接**：输入框右侧提供下拉箭头选择串口（自动优先置顶 `ttyUSB*`/`ttyACM*`/`COM*` 等 USB 串口，也支持手动输入与手动刷新）；点击“连接设备”后直接打开串口（发送空换行清理残留状态并 ≤50 ms 排空，不执行阻塞式 `info` 握手），连接后立即后台同步设备状态、UTC、参数与会话列表，不自动启动记录。
- **数据读取与管理**：空闲时按 8 KiB 分块下载并显示进度，支持按实验组选择性下载（例如只下载第 1 组或第 2 组）或下载全部原始日志；读取完成后默认自动保存未修改的原始 `.bin` 到本地下载目录（`zjc-recorder/`，绝不覆盖旧文件，支持一键打开下载目录）；另提供带二次确认弹窗的“清空设备数据”（`clear YES`，仅擦除日志区、保留已保存配置）。支持打开本地 `.bin`、另存原始文件、按会话导出全量 CSV、切换水密度、信号/时间范围查看与 PNG 导出。
- **视图与导出分离**：曲线每通道最多 2000 点并保留桶极值，表格预览前 200 行；CSV 导出所选会话全部有效记录（含原始字段、时间、flags 及可用 UTC 列）。坏页、缺少校准、数据丢失和异常时间均有警告。
- **3D 姿态可视化与校准**：数据分析页内置长方体三维下落深度与姿态视图，支持**离线回放**与**联机约 10 Hz 实时监测**；内置 **SO(3) 姿态校准**（联机“静止姿态校准”采 20 帧静止数据并做晃动检测，自动估计三轴陀螺零偏并校平安装倾角、可选归零偏航；另有“当前姿态归零”与“清除校准”，仅作用于本地显示与零偏参数，不修改设备或原始日志）。
- **离线姿态分析**：提供地磁硬铁/软铁椭球校准、安装轴映射、均值/中值/低通/标量卡尔曼预处理、四元数 EKF / 互补融合 / 倾斜补偿电子罗盘，以及姿态角与段内变化曲线、CSV、JSON 分析报告与校准文件导入导出。详情见[离线姿态分析说明](host/docs/analysis.md)。
- **参数与时间**：单轮记录时长（1–600 s）、上电自动记录、水面压力基准（30000–200000 Pa，支持“水面归零”）。应用到 RAM 与保存到 Flash 独立操作且均由设备回读确认；支持手动“读取时间 / 校准 UTC”（内部 LSI RTC 重启需重校）。采样率与量程固定。
- **运行日志**：桌面端自动在可执行文件同级 `logs/` 目录（不可写时回退至系统应用数据目录 `logs/`）写入按启动时间命名的 UTF-8 日志，右侧面板支持打开目录、导出和清空当前列表。

## GitHub 跨平台发布（Windows / Linux / macOS）

仓库已内置 [release.yml](.github/workflows/release.yml)（基于 GitHub Actions + `tauri-apps/tauri-action`），推送 `v*` 标签或在 GitHub Actions 页面手动触发 `Release` 工作流，即可自动并行构建并上传至 GitHub Draft Release：

- **Windows**：免安装单文件 `ZJC-Recorder-windows-x64.exe` 与 NSIS 安装程序 `.exe`
- **Linux**：`.AppImage` 与 `.deb` 安装包
- **macOS**：Apple Silicon（`aarch64`）与 Intel（`x86_64`）`.dmg` 镜像
- **STM32 固件**：`underwater.elf` / `underwater.hex` / `underwater.bin`

发布步骤：

~~~bash
git tag v1.0.0
git push origin v1.0.0
~~~

等待 Actions 全部绿灯后，到 GitHub 仓库的 **Releases** 页面核对草稿内容并点击 **Publish release** 即可公开下载（未配置代码签名证书时，Windows SmartScreen 或 macOS Gatekeeper 首次打开会提示未验证开发者，按系统说明放行即可）。

## 测试与项目状态

### 自动测试入口

~~~bash
# 固件（firmware/ 目录；Windows 主机测试将 -p linux 改为 -p mingw）
xmake lua tests/build/test_makefile.lua
xmake f -c -p linux -a x86_64 --host_tests=y -m release -y
xmake b tests && xmake run tests
python3 -m unittest discover -s tests/python -v

# 上位机（host/ 目录）
cargo fmt --all -- --check
cargo test --workspace
npm run build
npm run test:analysis
node --test tests/status-poller.test.mjs
npm run tauri build -- --debug --no-bundle
~~~

### 当前验证状态（项目结项基线）

- **自动测试全部通过**：固件 C++ 主机假设备测试 **21/21** 组、Python 解码测试 **8/8** 项、Rust 工作区测试 **42/42** 项（`host-transport` 1、`zjc-device` 16、`zjc-host-lib` 2、`zjc-log` 23）、离线分析与姿态校准测试 **26/26** 项、状态轮询测试 **6/6** 项；STM32 ARM 固件与桌面应用均已编译通过，`firmware/mcu/` 保持零改动。
- **实板已验证**：已完成新板 SWD 烧录、ICM-42688-P / LIS2MDL / MS5837-02BA01 / W25Q256 四器件上电初始化（`init=0/0/0/0`）、MS5837-02BA01 空气气压与温度读数、会话记录/索引/分组下载/日志清空及上位机联机交互验证。
- **现场实验注意事项**：实际水下密封、入水/触底冲击是否超出 ±16 g、最终安装轴向与实验现场磁场标定仍需在实测工况下确认；已知的首压力样本跨 `start` 边界 `uint32` 下溢边界问题保留原始值并明确告警，未静默过滤。详细历史验证记录见 [verification.md](firmware/docs/verification.md)。

开发维护约束见[agent.md](agent.md)。
