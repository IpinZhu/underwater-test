# 水下下落实验记录仪固件

STM32L432KCU6 / C++20 / xmake。应用入口为app/src/main.cpp，传感器组件、存储与STM32适配分层。

## 构建与烧录

依赖：xmake、ARM GNU Toolchain、OpenOCD。编译器和OpenOCD的bin目录加入PATH。

在firmware目录运行：

```powershell
xmake
xmake run
```

第一次配置或从主机测试切回固件：

```powershell
xmake f -c -p cross -a arm --host_tests=n --hardware_test=n --autostart=n -m release -y
xmake
```

xmake run通过ST-Link烧录、校验、复位运行。仅预览命令、不连接硬件：

```powershell
xmake run underwater preview
```

产物统一位于build/cross/arm/release/：underwater.elf、underwater.hex、underwater.bin、underwater.map。debug配置使用对应debug目录。生成文件和缓存不提交Git。

## Makefile是MCU配置来源

xmake通过makefile_luaparser/parser.lua读取mcu/Makefile的声明部分，不执行Makefile中的命令。

| 内容                            | 来源                                 |
| ------------------------------- | ------------------------------------ |
| C、汇编源码                     | C_SOURCES、ASM_SOURCES、ASMM_SOURCES |
| 头文件目录与宏                  | C_INCLUDES、AS_INCLUDES、C_DEFS      |
| CPU、FPU、浮点ABI、公共编译选项 | MCU、CFLAGS                          |
| GCC、objcopy、size              | CC、CP、SZ                           |
| 链接脚本、库及库目录            | LDSCRIPT、LIBS、LIBDIR               |

依赖文件、优化级别和调试符号由xmake管理。链接采用CubeMX生成的mcu/stm32l432kcux_flash.ld，通过链接参数将最小栈提高到4KiB，不改生成脚本。默认使用48KiB主SRAM，另有16KiB SRAM2由生成脚本声明。

## 目录与接口

```text
app/                       主入口、配置、应用调度
components/core/           状态、数据类型、CRC32、定长队列、坐标映射
components/ports/          Clock/SpiDevice/I2cDevice/NorStorage接口
components/bmi088/         IMU初始化、SPI协议、FIFO
components/lis2mdl/        地磁计初始化与数据读取
components/ms5837/         PROM/CRC4、转换状态机、30BA温度补偿
components/w25q256/        四字节寻址、异步NOR编程/擦除
components/recording/      页格式、缓存、读回验证、恢复
components/console/        命令解析与输入边界
platform/stm32/            HAL适配、生成代码接入
makefile_luaparser/        CubeMX Makefile声明解析
mcu/                       CubeMX生成代码、Makefile、启动文件、链接脚本
 tests/host/               C++假设备测试
 tests/build/              Makefile解析测试
 tests/python/             CSV解码测试
 tools/                    串口导出、离线解码
 docs/                     日志协议、测试步骤、验证记录
```

驱动只依赖ports/core，不引用HAL；应用负责对象装配和调度。无RTOS，不使用动态内存、异常或RTTI。ISR仅更新时间戳和计数，总线操作在主循环执行。

## 为什么仍保留初始化桥接

生成main.c的MX_*初始化函数是static。cubemx_bridge.c包含生成文件并临时重命名其main，复用这些初始化函数，实际入口仍是app/src/main.cpp。构建时不再单独编译生成main.c。

当前生成配置仍有以下问题，因此保留mcu外的适配：

- PA0/PA1被设成输出，改由板级层初始化为DRDY上升沿EXTI输入。
- 片选初值为低，板级层先预装高电平再配置输出。
- SPI设成4位、约40MHz，初始化后改为8位、模式0、5MHz。
- ADC采样时间2.5周期，初始化后改为247.5周期并校准。
- TIM2由板级层配置为1MHz、32位自由运行；不依赖RTC作为采样时基。
- UART发送采用定长缓存和中断，外部提供USART1 IRQ。

这些是应用与生成配置之间的适配，不是另一套HAL或链接配置。下次CubeMX修改相关外设时，应同步检查这一层。

## 模式切换

上板测试模式由xmake选项控制。autostart编译选项仅提供未保存配置时的默认值；Flash中的有效配置优先，可通过上位机或串口修改并保存。

```powershell
# 自动记录：上电开始追加记录，不擦除历史数据
xmake f --autostart=y --hardware_test=n
xmake
xmake run

# 上板测试：禁止start，提供sensors/status/flash_test命令
xmake f --autostart=n --hardware_test=y
xmake
xmake run

# 恢复正常手动记录
xmake f --autostart=n --hardware_test=n
xmake
```

## 主机测试

Windows主机测试使用MinGW g++，Python测试使用标准库。Linux可选本机平台与GCC。

```powershell
# Makefile解析器：真实清单、CRLF/LF、条件分支、变量和带空格路径
xmake lua tests/build/test_makefile.lua

# C++组件测试
xmake f -c -p mingw -a x86_64 --host_tests=y -m release -y
xmake
xmake run tests

# Python解码器
python -m unittest discover -s tests/python -v
```

主机配置下xmake run运行测试，不烧录；结束后按文首命令切回cross固件配置。

## 引脚与采样

**IMU 迁移状态（2026-11-02）：目标改为 ICM-42688-P，本次仅更新文档，下面的引脚表、采样参数和时间戳实现仍描述现有 BMI088 固件。** ICM-42688-P 目标为单片选 PA4、INT1→PA0、加速度/陀螺仪均1000 Hz、±16 g / ±2000 deg/s；PA1 默认断开并禁用EXTI，IMU第9脚接GND，PB0释放；若选用INT2须按硬件说明改线。不兼容现有 BMI088 驱动与双路 FIFO 解析，不能直接换芯片后烧录当前固件。

接线、驱动与日志迁移步骤见[硬件迁移清单](../hardware/README.md#icm42688-migration)。特别注意：Python 解码器仍把加速度硬编码为24/32768，上位机尚不接受±16 g元数据，必须一并适配后再使用新日志。

| 信号                 | 引脚/配置                   |
| -------------------- | --------------------------- |
| IMU加速度/陀螺仪片选 | PA4 / PB0                   |
| Flash片选            | PB1                         |
| SPI SCK/MISO/MOSI    | PA5/PA6/PA7                 |
| IMU INT1/INT3        | PA0/PA1                     |
| I²C SCL/SDA         | PB6/PB7                     |
| LIS2MDL DRDY         | PA8，当前通过状态寄存器轮询 |
| USART1 TX/RX         | PA9/PA10，115200 8N1        |
| 系统电压ADC          | PA3，100kΩ/100kΩ分压      |
| SWD                  | PA13/PA14、NRST             |

加速度1600Hz、±24g；陀螺仪1000Hz、±2000deg/s；地磁100Hz；压力目标50Hz、OSR4096，温度约10Hz。LIS2MDL七位地址0x1E，MS5837为0x76，HAL地址左移由适配层处理。

IMU使用硬件FIFO，每约2ms读取。应用队列容量1024条，NOR按256字节页异步写入并读回校验。FIFO样本时间由最近DRDY及标称周期回推；压力采用转换中点估计。日志标明估计时间，不作为已完成精密同步标定的数据。

保存原生坐标，不猜测轴交换。AxisMap工具已提供，最终板坐标、地磁标定和姿态融合需另行验证。MS5837只实现30BA公式，不能直接用于02BA。

ADC按名义VDDA=3.3V换算，测的是开关后的系统电压；外部供电时不等于电池电压。标称低于3.2V拒绝启动/停止，硬件电池保护仍必须独立有效。

## 时间戳与同步限制

### 格式与时间原点

- 每条12字节记录的偏移2～5保存小端uint32微秒时间，CSV字段名time_us。
- UWCFG002会话元数据额外保存UTC毫秒锚点及有效标志；未校时仍可记录，但旧UWCFG001及未校时会话的CSV UTC列留空。UTC只是内部LSI经过上位机手动校准的粗略估计，不提高传感器采样打点精度。
- TIM2以1MHz自由运行，每个计数标称1µs。
- Application::start()在重置IMU FIFO及提交会话元数据之前取得session_start_。记录值为对应打点值减session_start_。
- 时间原点是开始处理本轮start，不是上电、模型释放或入水时刻；首个样本通常大于0。
- 会话元数据偏移24另存本轮原点的原始TIM2计数；session用于区分日志会话。重启会重置TIM2，不能仅凭原点计数恢复跨上电的绝对时间。
- 新增`time`与`time set <Unix毫秒>`，由上位机明确点击校准；仅本次启动已校准时，`start`才将粗略UTC锚点写入元数据。LSI是内部RC，精度与温度相关，不能当晶振使用；没有核实VBAT独立供电，重启后即使RTC计数仍在也视为**未校时**，需再次同步。
- uint32计数约4294.967296秒（71分35秒）回绕；正常单轮10分钟在范围内。代码采用无符号差值处理计数器跨零。

CSV示例（示意数据，非实测；实际CSV还包含单位、压力字段及`utc_ms`/`utc_iso`列）：

```csv
session,type,time_us,flags
1,acceleration,12500,5
1,acceleration,13125,5
1,gyro,14000,5
```

### 各数据源如何打点

| 数据       | 当前代码行为                                                 | 估计时间标志 |
| ---------- | ------------------------------------------------------------ | ------------ |
| 加速度     | ISR记录最近DRDY的TIM2值，按625µs周期及FIFO剩余帧数回推各帧  | 是           |
| 陀螺仪     | ISR记录最近DRDY的TIM2值，按1000µs周期及FIFO剩余帧数回推各帧 | 是           |
| 地磁       | 从I²C读出新数据后取得TIM2计数                               | 是           |
| 压力       | 结果处理这一轮的计时值减4550µs，估计OSR4096转换中点         | 是           |
| 电压、诊断 | 本轮采集主循环入口的计时值                                   | 否           |

IMU还没有使用内部sensor-time同步，也未补偿滤波/传输延迟。读取FIFO期间的新DRDY、主循环调度和转换完成后的等待都可能影响估计。压力记录只为D1压力值提供一个时间戳，随附的D2是较低频率更新的温度原始值，没有单独保存温度采样时刻。

flags的bit0为estimated_time，bit1表示本批FIFO丢失事件，bit2表示传感器原生坐标；例如5表示估计时间加原生坐标。电压和诊断未设置estimated_time，只说明它们采用主循环打点，不表示ADC采样或诊断更新瞬间具有微秒准确度。

1µs分辨率不等于1µs测量精度；当前数据不能当作已经完成严格同步或时钟校准的样本。需要精密同步时，应接入sensor-time、约束FIFO读取与DRDY快照关系，明确转换起止时刻并验证时钟及滤波延迟。

### 已知start边界问题：尚未修复

MS5837在空闲时也运行转换，start目前不重置该转换状态。若首个压力结果的估计时刻早于session_start_，相对时间的uint32减法会下溢，形成接近2^32µs的数值。现有解析器不会自动过滤它。

这不是实际等待了71分钟，也不是正常10分钟记录的计数器回绕。正式实验前需要过滤本轮原点之前的结果，或在start时重启压力转换，并增加覆盖跨会话结果的测试。本次文档更新只说明现状，没有修改固件来修复该问题。

## 操作与数据导出

串口命令以换行结束：help、info、time、time set Unix毫秒、status、sensors、zero、start、stop、config、config set 秒数 自动开始 水面压力Pa、config save、dump 地址 长度、erase YES、flash_test YES。

`time` 返回 `UWTIME 1 valid=0 utc_ms=0` 或 `valid=1 utc_ms=<Unix毫秒>`；`time set <Unix毫秒>` 在空闲时用当前上位机UTC校时并回读确认（有效范围2020年至2099年底）。设备上电不会自动联网校时，也不在未确认RTC备份供电的情况下继承旧日期；因此上电自动开始的会话可能没有有效UTC。LSI漂移及串口往返延迟仍需实机测量，时间显示不能作为高精度同步依据。

`info` 返回 `UWREC 1 log_limit=33550336`。`config` 返回 `UWCONFIG 1 duration_s=600 autostart=0 surface_pa=101325 persisted=0`（数值为默认示例）。`config set 120 0 101325` 完整验证后应用RAM参数并返回同格式配置；`config save` 写入并读回验证后返回 `persisted=1`。配置范围：记录时长1–600整数秒、自动开始0/1、水面压力30000–200000整数Pa。设置、保存和归零要求记录器空闲、未擦除/下载且存储就绪。自动开始只影响下次上电，不会因应用参数立即开始记录；`zero`只更新RAM，需保存才跨重启保留。

配置使用原本保留的最后4KiB，不缩小或覆盖历史记录区。16个256字节页按顺序追加，使用UWSET001版本标识、CRC32和尾标记；启动取最后有效页，读取故障会报告并禁止自动开始。16页写满后，下次保存仅擦除并重用这个预留扇区；**回收期间断电可能丢失保存配置并回到默认值，但不影响实验日志**。保存期间保持供电。未改变的已保存配置不会重复写入。`flash_test YES`发现已保存配置时拒绝擦除该扇区；`erase YES`仍擦除整片Flash，包括配置，并恢复编译默认值。

正常流程：移走磁铁 → 等READY → 上位机“校准 UTC”或手动`time set` → sensors/status → 水面静置并zero → start → 实验 → stop → 收到STOPPED后贴磁铁。未校时仍可记录，但会话没有有效UTC。

最后4KiB为配置保存及受保护的显式Flash测试预留区，采集不进入该区。erase YES会擦除整颗Flash及配置。启动只恢复和追加，不自动擦除或覆盖。写满停止；默认每轮10分钟，可运行时配置为1–600秒。

```powershell
python -m pip install pyserial
python tools/dump_serial.py COM5 experiment.bin
python tools/decode_log.py experiment.bin experiment.csv --density 997
```

pyserial仅用于串口工具。CSV工具校验CRC，输出原始值及换算单位，保留bin文件；末尾`utc_ms`/`utc_iso`仅对已校时且时间有效的会话生成。115200波特率导出约20MB约需30分钟。

霍尔直接切电，软件无法延缓关机，未提交的页和RAM缓存可能丢失。恢复通过页头、长度、CRC和尾标记识别完整页，脏页剩余扇区不再使用。擦除中断电后，应备份可用数据再完整擦除。外部串口TX在板子关机时可能反向供电，应断开或隔离。

[日志协议](docs/log-format.md) · [上板验收](docs/testing.md) · [验证记录](docs/verification.md)

项目维护约束见根目录[agent.md](../agent.md)。
