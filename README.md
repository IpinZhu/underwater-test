# 水下下落实验记录仪

用于缩比模型水下下落实验的传感器记录板与固件。工程包括 KiCad 硬件、STM32 C++ 固件、主机测试及数据导出工具。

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
└── firmware/
    ├── app/                   C++主程序、配置、任务调度
    ├── components/            传感器、Flash、记录、命令及基础组件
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
| 加速度/角速度 | BMI088 | 加速度1600 Hz、±24 g；陀螺仪1000 Hz、±2000 °/s |
| 地磁 | LIS2MDL | 100 Hz，I²C |
| 压力/温度 | MS5837-30BA | 压力目标50 Hz，温度约10 Hz，OSR4096 |
| 数据保存 | W25Q256JVEIQ | 32 MiB，SPI，4字节地址 |
| 电池充电 | BQ24074 | 单节4.2 V锂电池，电源路径管理 |
| 系统电源 | TPS63031 | 固定3.3 V，关闭省电模式 |
| 磁控开关 | DRV5032FB + TPS22919 | 磁铁靠近关机，移走开机 |

BMI088加速度计没有原生1 kHz档位。两路IMU数据按各自原生ODR记录，后处理时对齐。日志保留传感器原生坐标，板坐标变换、地磁标定和姿态融合需另行验证与接入。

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
- OpenOCD与ST-Link驱动，用于烧录。
- MinGW g++用于主机C++测试；Python用于数据解码和相关测试。

在项目根目录打开PowerShell：

~~~powershell
cd firmware
xmake
xmake run
~~~

xmake生成ELF、HEX、BIN；xmake run使用ST-Link/OpenOCD烧录当前固件，校验并复位运行。烧录前接好目标板电源、GND、SWDIO、SWCLK，建议同时连接NRST与目标电压参考。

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
| sensors | 器件初始化结果及即时传感器值 |
| status | 记录状态、电压、末地址、计数及错误 |
| zero | 空闲时设置当前压力为水面基准 |
| start | 开始记录，保留旧数据 |
| stop | 排空队列、提交并校验最后记录，等待STOPPED |
| dump 地址 长度 | 空闲时导出Flash原始二进制 |
| erase YES | 擦除整颗Flash及所有历史实验 |
| flash_test YES | 擦除并测试最后4 KiB保留扇区 |

建议流程：移走磁铁上电 → 等待READY → sensors/status检查 → 水面静置并zero → start → 实验 → stop → 收到STOPPED后贴磁铁关机。

磁铁会直接切断电源，软件无法延缓断电。未停止就关机，可能丢失RAM缓存及正在编程的页；此前完整页通过CRC识别。采样前将操作磁铁移远，避免地磁测量受到干扰。

默认最多记录10分钟；空间不足、存储故障或低电压也会停止。Flash写满后不覆盖、不自动擦除。连续记录的丢弃计数、FIFO丢失事件和I/O错误应为零，否则需检查本轮数据质量。

## 时间戳

每条记录保存uint32相对时间，单位µs；CSV字段为time_us，并用session区分记录会话。处理start时读取TIM2作为时间原点，不是模型释放或入水瞬间，首条数据不保证从0开始。没有保存年月日、UTC或RTC日历时间。

TIM2按1MHz计数，1µs是计数分辨率，不代表采样时刻有1µs精度。加速度和陀螺仪用最近DRDY中断及标称ODR回推FIFO时间；地磁使用读取完成时间；压力使用转换中点估计。具体规则、标志和限制见[固件时间戳说明](firmware/README.md#时间戳与同步限制)。

已知问题（尚未修复）：首个压力结果可能来自start之前启动的转换，估计时刻早于本轮原点时，uint32减法可能下溢，出现接近4294967296µs的异常时间。正式实验前需要补跨会话边界处理及回归测试；当前不能假定所有time_us都在本轮10分钟范围内。

## 数据导出

先保持固件空闲，再在firmware目录执行：

~~~powershell
python -m pip install pyserial
python tools/dump_serial.py COM5 experiment.bin
python tools/decode_log.py experiment.bin experiment.csv --density 997
~~~

只需给串口导出工具安装pyserial；离线CSV解码使用Python标准库。保留原始bin文件，解码会校验页CRC。115200波特率导出约20 MB数据需要约30分钟。

压力深度由温补压力、水面基准和水密度计算；压力分辨率不等于测深准确度。时间戳包含FIFO回推和转换中点估计，不能视为已完成精密同步标定。

## 测试与当前状态

在firmware目录执行：

~~~powershell
xmake lua tests/build/test_makefile.lua
xmake f -c -p mingw -a x86_64 --host_tests=y -m release -y
xmake
xmake run tests
python -m unittest discover -s tests/python -v
~~~

已通过13组C++主机测试和4项Python解码测试；正常、自动记录、上板测试三种固件均已用ARM GCC编译。Makefile解析器另有声明清单、换行、条件分支等测试；新的CubeMX目录1282个文件在整理前后以SHA256核对。

实际PCB烧录、传感器波形、连续10分钟采集吞吐、测深/磁场标定、防水密封和磁铁断电仍需实板验收。当前硬件README包含早期设计内容，选型、引脚及机械细节以实际KiCad工程和采购型号为准。

开发维护约束见[agent.md](agent.md)。
