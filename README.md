# 水下下落实验记录仪

用于缩比模型水下下落实验的传感器记录板与固件。工程包括 KiCad 硬件、STM32 C++ 固件、Rust/Tauri + Vue 上位机、主机测试及数据导出工具。

设计目标：PCB 不超过约 30 × 30 mm，电池可叠放；最大实验水深约 5 m；单轮记录 10 分钟。以上是设计目标，实际采样质量、测深精度和防水能力需要实板验收。

## 工程目录

~~~text
ZJC/
├── README.md                  项目总览、构建、烧录与实验流程
├── agent.md                   开发约束、检查命令与已知问题
├── hardware/                  KiCad 原理图、PCB、项目与本地器件库
│   ├── underwater.kicad_pro
│   ├── underwater.kicad_sch
│   ├── underwater.kicad_pcb
│   └── README.md              早期原理图设计说明，具体连接以当前KiCad工程为准
├── host/                      ZJC上位机（Tauri + Vue，日志/绘图、参数与UTC、离线姿态分析）
└── firmware/
    ├── app/                   C++主程序、配置、任务调度
    ├── components/            传感器、Flash、配置、UTC、记录、命令及基础组件
    ├── platform/stm32/        STM32 HAL适配与初始化桥接
    ├── mcu/                   CubeMX自动生成文件，保持不修改
    ├── tests/                 主机C++与Python测试
    ├── tools/                 串口导出及CSV解码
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
| 压力/温度 | MS5837-30BA | 压力目标50 Hz，温度约10 Hz，OSR4096 |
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

将以下工具的bin目录加入PATH：

- xmake（本工程已用2.9.7验证）。
- ARM GNU Toolchain：arm-none-eabi-gcc/g++/objcopy。
- OpenOCD，用于通过DAPLink（CMSIS-DAP）烧录。
- MinGW g++用于主机C++测试；Python用于数据解码和相关测试。

在项目根目录打开PowerShell：

~~~powershell
cd firmware
xmake
xmake run
~~~

xmake生成ELF、HEX、BIN。`xmake run`使用OpenOCD和DAPLink通过SWD烧录当前固件，校验并复位目标板。烧录前接好目标板电源、GND、SWDIO、SWCLK，建议同时连接NRST与目标电压参考。

只预览烧录命令、不访问硬件：

~~~powershell
xmake run underwater preview
~~~

首次需要明确配置，或从主机测试切回正常固件时执行一次：

~~~powershell
xmake f -c -p cross -a arm --host_tests=n --hardware_test=n --autostart=n -m release -y
xmake
xmake run
~~~

xmake会记住当前配置。主机测试配置下，xmake run执行测试，不会烧录。构建产物默认位于firmware/build/，不提交到Git。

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

串口：USART1，PA9=TX、PA10=RX，115200/8N1，使用3.3 V逻辑USB转串口，TX/RX交叉连接并共地。命令以换行结束。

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

只需给串口导出工具安装pyserial；离线CSV解码使用Python标准库。保留原始bin文件，解码会校验页CRC。CSV保留原有列，并在末尾附加`utc_ms`、`utc_iso`；旧日志或未校时会话这两列为空。115200波特率导出约20 MB数据约需30分钟（可用 `--sessions` 查看组列表、`--session N` 选择单组下载、`--clear-yes` 清空日志区）。

压力深度由温补压力、水面基准和水密度计算；压力分辨率不等于测深准确度。时间戳包含FIFO回推和转换中点估计，不能视为已完成精密同步标定。

## 上位机

`host/` 基于项目外部的 Host 框架独立建立，不依赖原框架目录即可构建，使用 Rust + Tauri 2 + Vue 3。需要 Node.js、Rust MSVC、Visual Studio C++ Build Tools 和 WebView2；在 `host` 目录执行：

~~~powershell
npm ci
npm run tauri dev
~~~

`npm run dev` 仅启动浏览器模拟预览，不能连接串口。桌面端使用115200/8N1，需先更新本项目配套固件；`info`握手确认协议和记录区容量后才允许操作，不自动启动记录。

- 数据：空闲时按 8 KiB 分块下载，显示进度，支持按实验组选择性下载（例如只下载第 1 组或第 2 组）或读取全部原始日志，桌面端读取完成后默认自动保存原始 `.bin` 到本地下载目录（`zjc-recorder/`，不覆盖已有文件，支持一键打开下载目录），取消会断开串口；重连前等待当前块发送完毕（约1秒）。另提供带二次确认的“清空设备数据”功能，仅擦除实验日志区并保留已保存配置。支持打开本地原始bin、手动另存原始文件、按会话导出全量CSV、切换水密度、信号与时间范围、曲线/表格查看和PNG导出。
- 视图与导出分离：曲线每通道最多2000点并保留桶极值，表格只预览前200行；CSV仍导出所选会话所有有效记录，包括原始字段、时间、flags及可用的UTC列。原始bin保留全部会话及损坏页。坏页、缺少校准、数据丢失和异常时间均有警告。
- 数据分析：第三个页签提供地磁硬铁/软铁椭球校准、安装轴映射、均值/中值/低通/标量卡尔曼预处理、四元数 EKF/互补融合/倾斜补偿罗盘，以及横滚/俯仰/偏航与段内角度变化曲线、CSV、参数报告和校准 JSON。使用完整采样，原始日志不变；实板轴向尚待验证。流程、公式、字段和限制见[离线姿态分析说明](host/docs/analysis.md)。
- 参数与时间：单轮记录时长、下次上电自动记录、水面压力基准。应用到RAM与保存到Flash是独立操作，均需空闲且由设备回读确认；归零后也需显式保存才跨重启保留。上位机另提供显式的“读取时间/校准 UTC”，用电脑当前UTC设置设备RTC并回读，只有本次上电校时后启动的会话才含UTC锚点；不会联网或自动校时。LSI是内部RC，不可视为高精度时间，重启后需重新校准。采样率和量程仍固定，不提供未实现的选项。
- 最后4KiB现在兼作配置区；16页写满后的保存会回收该扇区，期间断电可能丢失配置但不影响日志，请保持供电。已有保存配置时拒绝flash_test；整片erase仍会删除日志和配置。
- 运行日志：桌面端启动后自动在可执行文件同级 `logs/` 目录创建按启动时间命名的 UTF-8 日志文件（若目录不可写则自动回退到 `%LOCALAPPDATA%\dev.zjc.recorder\logs`），记录启动/正常退出、连接/配置/采集控制、下载/导入导出及离线分析结果与报错；右侧操作日志支持打开日志目录、导出当前列表与清空当前列表（不删除磁盘文件）。浏览器演示仅保留内存列表与手动导出，不写本机文件。
- 模拟器明确标注，不代表实测数据；模拟配置保存仅在当前会话有效。上位机没有提供整片擦除或Flash测试按钮，不自动操作真实设备。

验证入口：`npm run build`、`cargo test --workspace`、`cargo fmt --all -- --check`。桌面调试构建可用 `npm run tauri build -- --debug --no-bundle`，不等于安装包或实机验收。已知压力首样本时间戳边界问题仍保留并告警，未在CSV中静默过滤。

## 测试与当前状态

在firmware目录执行：

~~~powershell
xmake lua tests/build/test_makefile.lua
xmake f -c -p mingw -a x86_64 --host_tests=y -m release -y
xmake
xmake run tests
python -m unittest discover -s tests/python -v
~~~

此前验证记录称已通过20组C++主机测试和7项Python解码测试（这些计数不代表本次迁移后的测试结果）；正常、自动记录、上板测试三种固件均已用ARM GCC编译。Makefile解析器另有声明清单、换行、条件分支等测试；新的CubeMX目录1282个文件在整理前后以SHA256核对。

此前上位机验证记录称通过34项Rust测试（协议字段/分帧/二进制含换行/超时/UTC校时与回读/回读不一致/分块长度/日志校验与UTC+CSV/完整分析输入）、21项离线分析测试、前端生产构建及Tauri调试桌面构建。原有浏览器和桌面模拟检查覆盖读取、绘图、UTC/CSV/PNG、参数校验/应用/保存、启停、主题和窄屏；新增分析页已验证浏览器合成示例与桌面完整日志输入、校准、融合、导出、参数失效及窄屏。尚未连接真实串口或板卡验证。

实际PCB烧录、传感器波形、连续10分钟采集吞吐、测深/磁场标定、防水密封和磁铁断电仍需实板验收。当前硬件README包含早期设计内容，选型、引脚及机械细节以实际KiCad工程和采购型号为准。

开发维护约束见[agent.md](agent.md)。
