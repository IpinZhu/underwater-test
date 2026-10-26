# 水下下落实验记录仪固件

C++20 / STM32L432KCU6 / xmake。维护日期：2026-10-27。

本工程读取 BMI088、LIS2MDL、MS5837-30BA，将原始数据保存在 W25Q256JV，并通过 USART1 导出。默认不自动擦除，也不自动开始记录。应用入口位于 app/src/main.cpp；mcu/ 保持 CubeMX 生成状态。

## 1. 目录与依赖方向

~~~text
app/
  inc/config.hpp             采样参数、存储边界、总线地址
  inc/application.hpp        应用状态及对象装配
  src/main.cpp               主入口
  src/application.cpp        采集、命令、记录流程
components/
  core/                      状态、数据类型、CRC32、定长队列、坐标映射
  ports/                     Clock、SpiDevice、I2cDevice、NorStorage 抽象
  bmi088/                    IMU 初始化、独立片选读协议、硬件 FIFO
  lis2mdl/                   地磁计初始化、数据就绪读取
  ms5837/                    PROM/CRC4、非阻塞转换、30BA 温度补偿
  w25q256/                   32 MiB NOR、4 字节地址、异步编程/擦除
  recording/                 页格式、缓存、读回校验、断电恢复
  console/                   命令解析、超长命令丢弃
platform/stm32/
  include/uw_board.hpp       HAL 适配接口
  src/board.cpp              GPIO/SPI/I2C/UART/ADC/TIM2、IRQ
  src/cubemx_bridge.c        复用生成初始化，修正运行时配置
  stm32l432kc.ld             ARM GCC 链接脚本
tests/host/                  无硬件 C++ 测试及假总线/NOR
tests/python/                CSV 解码测试
tools/                       构建、串口导出、离线解码脚本
docs/                        原有构建配置备份、测试说明、日志协议
mcu/                         原始 CubeMX 文件，不修改
~~~

驱动仅依赖 ports/core，不引用 STM32 HAL。STM32 适配层实现这些接口。应用负责装配对象与调度。没有 RTOS；采集与记录是主循环中的独立任务，ISR 只更新时间戳和计数，不执行总线操作。固件不使用动态内存、异常或 RTTI。

## 2. 工具链与构建

需要 xmake、ARM GNU Toolchain（arm-none-eabi-gcc/g++/objcopy）以及测试用 MinGW g++。将其 bin 目录加入 PATH。

日常在 firmware 目录直接编译、烧录：

~~~powershell
xmake
xmake run
~~~

xmake run 使用 ST-Link + OpenOCD，对当前固件执行烧录、校验、复位并运行。需将 OpenOCD 加入 PATH，并连接已供电的目标板。仅检查烧录命令而不访问硬件：xmake run underwater preview。

以下 PowerShell 脚本仅用于方便切换构建模式，不是日常编译的必需步骤：

~~~powershell
# 正常固件：上电等待串口 start
.	oolsuild.ps1 -Mode firmware

# 自动记录：每次上电初始化后，向剩余空白空间追加一轮记录
.	oolsuild.ps1 -Mode auto

# 上板测试：禁止 start，提供传感器/电源/保留扇区测试命令
.	oolsuild.ps1 -Mode hardware

# 主机组件测试
.	oolsuild.ps1 -Mode tests

# Python 解码测试（标准库，不依赖 pyserial）
python -m unittest discover -s tests/python -v
~~~

直接使用 xmake：

~~~powershell
xmake f -c -p cross -a arm --host_tests=n --arm_llvm=n --hardware_test=n --autostart=n -m release -y
xmake underwater

xmake f -c -p mingw -a x86_64 --host_tests=y -y
xmake tests
xmake run tests
~~~

构建输出为 ELF、HEX、BIN 和 build/underwater.map。使用脚本构建时，三种固件分别保存在 build/firmware、build/auto、build/hardware 下的 cross/arm/release/；主机测试在 build/host-tests 下。

可选 LLVM 回退模式（需要已安装 ARM GCC 的头文件和 Newlib 库）：

~~~powershell
.	oolsuild.ps1 -Mode firmware -Llvm -GccRoot C:/ENV/EmbeddedToolchain
~~~

默认路径参数仅用于 LLVM 查找 GCC 库；正常 GCC 编译器从 PATH 查找。无需下载构建依赖。原有依赖不存在的 mcu/Makefile 的 xmake 配置已备份到 docs/legacy-xmake.lua.txt。

烧录示例（接好 ST-Link 后由操作者执行；通常直接 xmake run 即可）：

~~~powershell
openocd -f openocd-underwater.cfg -c "program build/firmware/cross/arm/release/underwater.elf verify reset exit"
~~~

本次只执行编译和主机测试，未向实际电路板烧录。

## 3. mcu/ 不修改的接入方式

cubemx_bridge.c 通过预处理器包含生成的 main.c，将其中 main 临时重命名。应用仍拥有唯一实际入口。该桥接文件能够复用同一翻译单元中的静态 MX 初始化函数，无需修改生成文件，也无需把这些函数改成非 static。

已在 mcu/ 外修正以下配置：

| 原生成配置 | 适配行为 |
|---|---|
| PA0/PA1 被设为输出 | 不调用生成的 MX_GPIO_Init，改为 DRDY 上升沿 EXTI 输入 |
| 各片选初始低 | 先预装高电平，再设置 GPIO 输出 |
| SPI 4 位、80MHz/2 | 初始化后重设为 8 位、模式 0、80MHz/16=5MHz |
| ADC 2.5 周期 | 重设为 247.5 周期并校准 |
| 无微秒计时 | TIM2 直接寄存器配置为 1MHz、32 位自由运行 |
| UART 未配置 IRQ | 在板级文件提供 USART1 IRQ，发送使用环形缓存和中断 |
| 仅提供 IAR 链接配置 | 外置 GCC 链接脚本，256KiB Flash、64KiB SRAM、保留4KiB栈 |

RTC 没有作为采样时间基准，不依赖未经校准的 LSI 日历时间。I²C 保留当前生成的 100kHz 时序，由 IMU 硬件 FIFO 缓冲总线等待。

不要同时单独编译生成 main.c，否则会出现重复符号。CubeMX 重新生成后需重新运行编译和上板测试，确认桥接依赖的函数、句柄、GPIO 宏及 HAL API 仍兼容。

## 4. 引脚与硬件假设

| 信号 | 引脚 |
|---|---|
| BMI088 ACC_CS | PA4 |
| BMI088 GYR_CS | PB0 |
| Flash CS | PB1 |
| SPI SCK/MISO/MOSI | PA5/PA6/PA7 |
| BMI088 INT1/INT3 | PA0/PA1 |
| I²C SCL/SDA | PB6/PB7 |
| LIS2MDL DRDY | PA8（输入，当前按状态寄存器轮询） |
| USART1 TX/RX | PA9/PA10 |
| SYS_SW 电压分压 | PA3，100kΩ/100kΩ |
| SWD | PA13/PA14、NRST |

LIS2MDL 七位地址为 0x1E，MS5837 为 0x76。HAL 地址左移由板级适配处理，驱动不自行移动地址。

PA3 测量的是霍尔负载开关后的系统电压；外部5V供电时不能当成真实电池电压。固件按名义 VDDA=3.3V换算，精确电压需实测校准或增加 VREFINT 测量。标称低于3.2V拒绝启动/停止记录；电池保护依然由硬件完成。

霍尔控制 TPS22919 硬切电源，软件无法延缓磁铁关机。先发送 stop，收到 STOPPED 后再贴磁铁。USB-UART适配器必须是3.3V逻辑；关机时避免外部TX经MCU引脚反向供电。

## 5. 采样与数据

| 数据 | 设置 |
|---|---|
| 加速度 | 1600Hz，±24g，正常带宽 |
| 陀螺仪 | 1000Hz，±2000deg/s，116Hz带宽 |
| 地磁 | 100Hz，BDU，温度补偿，偏置消除 |
| 压力 | 50Hz目标，OSR4096 |
| 压力温度 | 约10Hz复测，D1/D2转换非阻塞 |
| 系统电压/诊断 | 约1Hz |

BMI088 没有加速度原生1kHz档位。两路以原生ODR独立保存，电脑端可重采样对齐。IMU每约2ms读取硬件FIFO；应用定长队列可存1024条记录。Flash按256字节页写入，等待内部编程时继续采集，完成后读回并比较。

FIFO记录时间戳由最近DRDY与标称周期回推，标为 estimated_time；压力取转换中点估计，地磁取读取时间。它们不是已经完成同步误差校准的精密采样时间。主机测试不能证明真实时序；首板需用逻辑分析仪验证FIFO、DRDY、吞吐及时间戳。需要更高精度时应接入BMI088 sensor-time并进行时间同步。

保存的是传感器原生坐标。AxisMap工具已提供，但实际板坐标尚未确认，不在固件中猜测交换轴或符号。姿态融合、航向标定、杆臂修正不包含在本版记录固件内。

本版只使用 MS5837-30BA 补偿公式，不能直接用于02BA。水面 zero 只设置本次软件基准；压力绝对精度和迎水动压仍需实验标定。

## 6. 串口操作

串口115200、8N1、无流控，命令以换行结束。

| 命令 | 作用 |
|---|---|
| help | 显示命令 |
| status | 状态、写入末地址、记录数、队列、溢出、I/O错误、DRDY计数、电压 |
| sensors | 初始化结果及即时传感器原始值 |
| zero | 空闲且已有压力样本时，将当前压力设为水面基准 |
| start | 手动启动一轮记录；不擦除原数据 |
| stop | 停止接收新记录、排空缓存、写入结束页并验证 |
| dump 地址 长度 | 空闲时导出二进制Flash，地址可用十进制或0x前缀 |
| erase YES | 明确擦除整颗Flash，包括所有历史实验及测试扇区 |
| flash_test YES | 仅擦除并测试最后一个保留4KiB扇区 |

初始化状态码：0=正常、1=忙、2=超时、3=I/O失败、4=参数错误、5=器件ID不符、6=校验错误、7=空间不足、8=未就绪。

手动实验步骤：

1. 移走磁铁，接串口并等待 READY。历史数据较多时恢复扫描可能耗时数十秒。
2. sensors 检查器件，status 检查供电；首次使用无需自动擦除，旧数据不需要时才发 erase YES。
3. 在水面静置，等温度/压力稳定后发 zero。
4. 发 start，执行下落实验。
5. 发 stop，等待 STOPPED，再贴磁铁。
6. 重新上电，保持空闲，导出数据。
7. 核对 dropped=0、fifo_loss=0、io_errors=0及合理的样本数，才能接受本轮实验数据。

自动记录模式每次上电都会开始新会话，直到10分钟、低电压、空间耗尽或手动stop。它不会覆盖旧记录，不会自动擦除。导出前先 stop；磁铁关机依然会损失尚未提交的尾部记录。

## 7. 串口导出与CSV

串口工具需要可选 pyserial，离线解码工具只用Python标准库。

~~~powershell
python -m pip install pyserial
python tools/dump_serial.py COM5 experiment.bin
python tools/decode_log.py experiment.bin experiment.csv --density 997
~~~

dump_serial.py 先查询status，确认空闲，默认读取0到末地址；禁止覆盖已有输出。中断时保留.part，完整接收才改成目标文件名。

115200bps有效传输约11KB/s，约20MB实验数据导出需要约30分钟。若以后提高波特率，需同步修改板级UART初始化、工具参数，并验证长时间传输。

CSV包含原始整数、换算单位、会话号、相对微秒时间、标志和压力原始D1/D2。只有读到该会话的有效元数据后才计算温补压力和深度。CRC失败的页会跳过并报告，原始bin请保留。

## 8. 数据完整性与存储边界

- 最后4KiB保留给上板Flash测试，采集永不进入该区域。
- 每页包含magic、版本、类型、序号、会话号、长度、CRC32及尾标记。
- 同一次页编程不具有断电原子性；CRC和尾标记用于检测不完整页，并非保证掉电时正在写入的页完好。
- 上电只扫描和追加，不擦除；遇到脏页跳过其剩余擦除扇区，保留历史数据。
- Flash写满后停止，不环形覆盖。
- 异常断电可能丢失RAM队列和正在编程的页；此前已验证的完整页仍可恢复。
- 若擦除期间断电，旧数据布局可能不再连续。备份需要的数据后，重新执行完整erase YES，等待ERASED再开始新实验。
- 10分钟典型原始记录约19.8MB，加页开销后约22.3MB，少于可用32MiB。

## 9. 测试与验证状态

详见 docs/testing.md 和 docs/log-format.md。

已完成：13组C++主机测试、4项Python解码测试、ARM GCC固件构建。三种构建模式分别验证。mcu/通过构建前后SHA256核对。

尚未完成：真实PCB烧录、传感器通信波形、FIFO连续10分钟吞吐、静态/动态标定、磁铁断电和低压实测。编译和假设备测试不能替代这些硬件验证。

## 10. 后续修改入口

- 修改采样及存储参数：app/inc/config.hpp和相应驱动配置寄存器，保持元数据一致。
- 修改引脚或HAL：platform/stm32；不要改传感器驱动。
- 替换Flash：实现NorStorage。
- 替换总线实现：实现SpiDevice/I2cDevice/Clock。
- 添加姿态算法：建立新的components组件，显式应用已验证AxisMap和标定参数。
- 修改数据格式：提升格式版本，同时修改固件编码、Python解码与测试。

参考：Bosch BMI088 DS001 rev1.9，ST LIS2MDL DS12144 rev6，TE MS5837-30BA C6，Winbond W25Q256JV SPI数据手册，以及当前mcu目录附带HAL/CMSIS。