# 水下下落实验记录仪 PCB 原理图方案

更新日期：2026-11-02（IMU选型迁移方案）

## 1. 设计目标与状态

- 最大水深：5 m；单次记录：10 分钟。
- IMU 目标采样率约 1 kHz。
- PCB 不超过 30 × 30 mm，电池允许叠放。
- 建议四层板、双面贴装、0402 阻容。
- 已有KiCad原理图和PCB；**本次仅更新文档，目标将BMI088替换为ICM-42688-P，尚未修改符号、封装、连线、布局或固件，也未完成新方案的ERC/DRC及实板验证。**
- 第7、16节为新IMU接线和迁移清单；本文其他电源/USB等章节保留早期方案，不能当作当前网表或操作步骤。实际工程使用U104作为IMU位号（早期文档为U4），现有固件通过USART1 PA9/PA10导出，不是本文早期规划的USB CDC；电源路径及记录流程以[项目说明](../README.md)为准。

## 2. 器件选型

| 位号 | 功能 | 型号 | 说明 |
|---|---|---|---|
| U1 | 充电及电源路径 | BQ24074RGTR | 单节 4.2 V 锂电池 |
| U2 | 升降压 | TPS63031DSKR | 固定 3.3 V |
| U3 | MCU | STM32L432KCU6 | UFQFPN32，5×5 mm |
| U104（原文U4） | IMU | ICM-42688-P（目标） | 单片选四线SPI；LGA14，2.5×3.0×0.91 mm；现有CAD仍为BMI088 |
| U5 | 地磁计 | LIS2MDL | I²C，LGA12 |
| U6 | 压力计 | MS5837-30BA | 完整订购后缀待确定 |
| U7 | Flash | W25Q256JVEIQ | WSON8，8×6 mm，32 MiB |
| BAT1 | 电池 | 单节 3.7 V 锂聚合物 | 建议 150～200 mAh，带保护，允许至少 120 mA 充电 |

电池容量建议不等于充电规格或尺寸保证，具体型号需核对。

## 3. 系统架构

```text
外部 +5V_IN ── BQ24074 IN
受保护电池正极 ── BQ24074 BAT
BQ24074 OUT ── SYS ── SW1 ── SYS_SW ── TPS63031 ── +3V3
+3V3 ── MCU / ICM-42688-P（目标）/ LIS2MDL / MS5837 / Flash
SPI1 ── ICM-42688-P、Flash（目标为两路独立片选）
I²C1 ── LIS2MDL、MS5837
USB ── 外接读取触点；SWD ── 下载调试触点
```

全板统一 GND。SYS、SYS_SW、+3V3 是不同网络，不可直接合并。

## 4. U1：BQ24074

采用 USB100 输入限流模式。BQ24074 的标称快充电流编程下限约 100 mA；不能直接通过大电阻将其当作可靠的 20 mA 充电器。电池必须有过充、过放、短路保护，且允许至少 120 mA 充电，为器件误差留余量。

| 脚号 | 名称 | 连接 |
|---|---|---|
| 1 | TS | 电池上的 10 kΩ NTC，另一端接 GND |
| 2、3 | BAT | 并联接受保护电池正极 BAT_PROT |
| 4 | CE | GND，允许充电 |
| 5 | EN2 | GND |
| 6 | EN1 | GND |
| 7 | PGOOD | MCU PA9，47 kΩ 上拉至 +3V3 |
| 8 | VSS | GND |
| 9 | CHG | MCU PA10，47 kΩ 上拉至 +3V3 |
| 10、11 | OUT | 并联形成 SYS |
| 12 | ILIM | 7.87 kΩ 到 GND，当前由 USB100 模式决定限流 |
| 13 | IN | +5V_IN |
| 14 | TMR | 悬空，使用内部默认安全定时 |
| 15 | ITERM | 8.87 kΩ 到 GND |
| 16 | ISET | 8.87 kΩ、0.1% 到 GND |
| EP | 散热焊盘 | GND，增加散热过孔 |

- IN 到 GND：1 µF / 10 V + 100 nF。
- BAT 到 GND：4.7 µF / 10 V；OUT 到 GND：10 µF / 10 V。
- NTC 优先匹配 103AT-2 特性，贴近电池。
- 受保护电池负极接系统 GND。
- SW1 串联于 SYS 与 SYS_SW，主电源关闭后仍可充电。

```text
ICHG ≈ 890 / 8870 ≈ 100 mA
USB100 模式：ITERM ≈ 0.01 × RITERM / RISET ≈ 10 mA
```

USB100 输入限流典型约 95 mA，实际电池充电电流还需减去系统消耗，不能保证工作时以 100 mA 充电。更改 EN1/EN2 模式时须重新计算终止电流。

## 5. U2：TPS63031

| 脚号 | 名称 | 连接 |
|---|---|---|
| 1 | VOUT | +3V3 |
| 2 | L2 | 功率电感一端 |
| 3 | PGND | GND |
| 4 | L1 | 功率电感另一端 |
| 5 | VIN | SYS_SW |
| 6 | EN | SYS_SW |
| 7 | PS/SYNC | MCU PB5，100 kΩ 下拉至 GND |
| 8 | VINA | SYS_SW |
| 9 | GND | GND |
| 10 | FB | 直接接 +3V3 |
| EP | 散热焊盘 | GND / PGND |

- 电感：1.5 µH，屏蔽型，建议饱和电流 ≥1.5 A，跨接 L1、L2。
- VIN 到 GND：10 µF / 10 V；VINA 到 GND：100 nF。
- VOUT 到 GND：2×10 µF / 10 V，核对直流偏压后的有效容量。
- TPS63031 固定输出 3.3 V，FB 不加分压电阻。
- PB5 低电平允许省电，高电平关闭省电；建议记录时拉高、待机拉低，实测噪声。

## 6. U3：STM32L432KCU6

以下脚号仅对应 UFQFPN32。

| 脚号 | 名称 | 用途 |
|---|---|---|
| 1 | VDD | +3V3 |
| 2 | PC14 | 悬空 |
| 3 | PC15 | 悬空 |
| 4 | NRST | 复位 / SWD |
| 5 | VDDA/VREF+ | +3V3 经 10 Ω 电阻供电 |
| 6 | PA0 | ICM-42688-P INT1 / 统一DRDY（目标） |
| 7 | PA1 | 本方案预留、不连IMU，禁用EXTI；可选INT2须改第9脚连接 |
| 8 | PA2 | 调试串口 TX 触点 |
| 9 | PA3 | SYS_SW 分压 ADC |
| 10 | PA4 | IMU_CS_N（由ACC_CS_N改名，目标） |
| 11 | PA5 | SPI1_SCK |
| 12 | PA6 | SPI1_MISO |
| 13 | PA7 | SPI1_MOSI |
| 14 | PB0 | 释放/预留，不再用作GYR_CS_N（目标） |
| 15 | PB1 | FLASH_CS_N |
| 16 | VSS | GND |
| 17 | VDD | +3V3 |
| 18 | PA8 | 地磁 DRDY |
| 19 | PA9 | PGOOD |
| 20 | PA10 | CHG |
| 21 | PA11 | USB D− |
| 22 | PA12 | USB D+ |
| 23 | PA13 | SWDIO |
| 24 | PA14 | SWCLK |
| 25 | PA15 | 预留触点 |
| 26 | PB3 | 状态 LED |
| 27 | PB4 | 启停按键 |
| 28 | PB5 | TPS63031 PS/SYNC |
| 29 | PB6 | I²C1_SCL |
| 30 | PB7 | I²C1_SDA |
| 31 | PH3/BOOT0 | 10 kΩ 下拉至 GND，预留测试点 |
| 32 | VSS | GND |
| EP | 底部焊盘 | GND |

外围连接：

- 每个 VDD 各加 100 nF，MCU 附近另加 4.7 µF。
- VDDA 在 10 Ω 电阻之后加 1 µF + 100 nF 到 GND。
- NRST：10 kΩ 上拉到 +3V3，100 nF 到 GND，复位按键按下接 GND。
- PB4：10 kΩ 上拉到 +3V3，启停按键按下接 GND，软件消抖。
- PB3 经 2.2 kΩ 接 LED 阳极，LED 阴极接 GND。
- 使用内部系统时钟，USB 使用 HSI48 并正确配置时钟恢复。
- BOOT0 行为需结合选项字节确认；未使用 GPIO 设置为适当低功耗状态。
- 对时间精度有要求时，校验内部时基或增加外部精确时钟。

```text
SYS_SW ──100 kΩ──┬── PA3
                ├──100 nF── GND
                └──100 kΩ── GND
```

ADC 使用足够长采样时间。此处测 SYS_SW：无外部供电时近似反映电池电压并带路径压降；充电时不是电池电压，需结合 PGOOD 区分。此连接避免主电源关闭后从采样线反向供电。

<a id="icm42688-wiring"></a>

## 7. U104：ICM-42688-P（目标方案）

以下为ICM-42688-P裸芯片、四线SPI接法，不适用于其他ICM型号或第三方模块。封装为14脚LGA，2.5×3.0×0.91 mm，与原BMI088的16脚封装不兼容。引脚与典型外围依据TDK DS-000347 Rev1.2核对；投板前再核对采购型号及最新手册。

| 脚号 | 名称 | 目标连接 |
|---|---|---|
| 1 | AP_SDO / AP_AD0 | PA6 / SPI1_MISO |
| 2 | RESV | 允许悬空或接GND；本方案接GND |
| 3 | RESV | 允许悬空或接GND；本方案接GND |
| 4 | INT1 / INT | PA0 / IMU_INT1，用作统一DRDY；配置推挽、高有效脉冲，与上升沿EXTI匹配 |
| 5 | VDDIO | +3V3，就近10 nF到GND |
| 6 | GND | GND |
| 7 | RESV | **必须接GND**，不是普通NC脚 |
| 8 | VDD | +3V3，就近100 nF + 2.2 µF到GND |
| 9 | INT2 / FSYNC / CLKIN | 本方案不用这些功能，接GND；PA1断开并禁用EXTI |
| 10 | RESV | 允许悬空或接GND；本方案接GND |
| 11 | RESV | 允许悬空或接GND；本方案接GND |
| 12 | AP_CS | PA4 / IMU_CS_N，10 kΩ上拉至+3V3 |
| 13 | AP_SCL / AP_SCLK | PA5 / SPI1_SCK |
| 14 | AP_SDA / AP_SDIO / AP_SDI | PA7 / SPI1_MOSI |

- VDD、VDDIO允许1.71–3.6 V，本板统一3.3 V；电容靠近对应电源脚，缩短回流路径。不再照搬BMI088的两组100 nF去耦。
- 如果确实需要INT2，将第9脚从GND断开后接PA1，并显式配置INT2功能、关闭FSYNC/CLKIN复用；不能在接地时启用其输出。初版只用INT1，PA1与PB0均留作预留。
- 保留Flash片选PB1，共享PA5/PA6/PA7；上电先将所有CS拉高。SPI支持模式0/3、最高24 MHz，本项目先沿用8位、模式0、5 MHz，不套用BMI088加速度读寄存器的额外dummy byte规则。
- 目标低噪声模式下加速度/陀螺仪均1000 Hz，量程±16 g / ±2000 °/s。加速度16位数据为2048 LSB/g；**最大仅±16 g，不能满足原BMI088的±24 g量程**，入水/触底冲击必须重新验证，饱和不能靠修改比例恢复。
- WHO_AM_I为Bank0寄存器0x75，期望0x47。更换驱动、日志与解码器的完整清单见[第16节](#icm42688-migration)。

## 8. U5：LIS2MDL

| 脚号 | 名称 | 连接 |
|---|---|---|
| 1 | SCL/SPC | PB6 / I²C1_SCL |
| 2 | NC | 悬空 |
| 3 | CS | +3V3，选择 I²C |
| 4 | SDA | PB7 / I²C1_SDA |
| 5 | C1 | 220 nF 低 ESR 陶瓷电容到 GND，紧靠 5、6 脚 |
| 6 | GND | GND |
| 7 | INT/DRDY | PA8 |
| 8 | GND | GND |
| 9 | VDD | +3V3 |
| 10 | VDD_IO | +3V3 |
| 11、12 | NC | 悬空 |

VDD、VDD_IO 各 100 nF 去耦，记录建议 100 Hz。整条 I²C 总线只放一组上拉：SCL、SDA 各 4.7 kΩ 到 +3V3。先以 100 kHz 调试，目标 400 kHz，实测上升时间后确认阻值。

## 9. U6：MS5837-30BA

| 脚号 | 名称 | 连接 |
|---|---|---|
| 1 | GND | GND |
| 2 | VDD | +3V3，470 nF 就近去耦 |
| 3 | SCL | PB6 / I²C1_SCL |
| 4 | SDA | PB7 / I²C1_SDA |

- 7 位 I²C 地址：0x76。
- 压力 50 Hz、OSR4096；温度 5～10 Hz，非阻塞状态机采集。
- C6 手册 OSR4096 最大转换时间 9.04 ms，按最大值等待。
- 读取 PROM、检查 CRC，使用 30BA 对应的一阶和二阶温度补偿。
- 深度 h = (P - P0) / (ρg)，压力用 Pa，P0 为水面基准。
- 约 2 mm 最高分辨率不等于测深准确度；部分工况绝对精度 ±50 mbar，约合 ±0.51 m 水柱。需水面归零、工作水温下的多点标定。
- 改 02BA 时重新评估标准性能范围、扩展量程及补偿算法。
- 完整订购后缀、金属盖处理、密封圈尺寸按实际型号机械图确定。

## 10. U7：W25Q256JVEIQ

| 脚号 | 名称 | 连接 |
|---|---|---|
| 1 | /CS | PB1 / FLASH_CS_N，10 kΩ 上拉至 +3V3 |
| 2 | DO/IO1 | SPI1_MISO |
| 3 | /WP/IO2 | 10 kΩ 上拉至 +3V3 |
| 4 | GND | GND |
| 5 | DI/IO0 | SPI1_MOSI |
| 6 | CLK | SPI1_SCK |
| 7 | /HOLD 或 IO3 | 10 kΩ 上拉至 +3V3 |
| 8 | VCC | +3V3，100 nF + 1 µF 去耦 |

使用普通 SPI，新方案为IMU与Flash两路片选互斥。SCK、MOSI 在 MCU 端各预留 22 Ω 串联电阻。E 封装不可使用 SOIC16 符号；如库中有中心裸焊盘，按实际封装图确认处理，不自行当作第 9 个功能引脚。

固件要求：

- 使用正确的 4 字节地址指令，避免超出 16 MiB 后回绕。
- 实验开始前擦除记录区，遵守 256 字节页编程边界。
- 编程 BUSY 时继续采集，至少预留双 8 KB RAM 缓冲，按最坏延迟实测调整。
- 数据块包含序号、长度和 CRC，允许恢复异常断电前的完整块。

## 11. 记录格式与容量

每条记录可用 12 字节：类型 1 B + 状态 1 B + 时间戳 4 B + 载荷 6 B。文件头记录单位、量程、采样配置、标定参数。

下表为ICM-42688-P两路均1 kHz的目标配置，尚未由当前固件实现；旧BMI088固件容量仍约19.8 MB（不含页开销）。

| 数据 | 频率 | 10 分钟容量（十进制） |
|---|---|---|
| 加速度 | 1000 Hz | 7.20 MB |
| 角速度 | 1000 Hz | 7.20 MB |
| 磁场 | 100 Hz | 0.72 MB |
| 压力等 | 约 50 Hz | 约 0.36 MB |
| 合计 | — | 约 15.48 MB，另加页开销及低速辅助记录 |

Flash 为 32 MiB = 33,554,432 字节，容量有余量。时间戳对应 DRDY 或转换时刻，不能使用写入 Flash 的时刻代替。保存丢样标记、溢出计数，执行至少 10 分钟最坏负载测试。

## 12. 外部接口

### J1：充电与 USB 触点

| 触点 | 连接 |
|---|---|
| 1 | +5V_IN |
| 2 | GND |
| 3 | USB D−，经 22 Ω 接 PA11 |
| 4 | USB D+，经 22 Ω 接 PA12 |

- 串联电阻靠 MCU；接口预留低电容 USB ESD 器件和适配 5 V 输入的 TVS，具体型号待选。
- 板上镀金触点，外接夹具放 USB 插座。
- 夹具若用 USB-C，CC1、CC2 分别用 5.1 kΩ 下拉到 GND。
- 结合 PGOOD 控制 USB 软件连接，功耗申报与 100 mA 方案一致，正确处理 USB 挂起。
- USB CDC 提供读取命令，电脑端转换 CSV。

### J2：SWD

+3V3 参考、GND、SWDIO、SWCLK、NRST。+3V3 默认作为目标电压参考，不与另一组未经隔离的电源并联。

另留 PA2 调试 TX、PA15，以及 SYS、SYS_SW、+3V3、GND 测试点。

## 13. PCB 与水下安装

```text
┌────────────────────────┐
│ 地磁计             压力计 │
│      ICM-42688-P        │
│         MCU             │
│ Flash       充电/升降压区 │
│ 调试触点      充电数据触点 │
└────────────────────────┘
```

- 建议完整内层地平面，缩小功率开关回路，功率回流远离传感器。
- 地磁计与电感、电池大电流回路分置对角；保护板、铁磁零件不叠在地磁计上方。最终装配后进行硬铁、软铁标定。
- ICM-42688-P 尽量靠近模型重心，按其数据手册重新标记XYZ与1脚方向；偏心安装考虑杆臂加速度。焊盘、禁布及焊接工艺按新封装推荐处理，不复用BMI088封装。
- BQ24074 在低电池电压、100 mA 充电时可能产生约 0.2 W 热量，注意散热和温度影响。
- 电池叠于数字/Flash 区域，绝缘固定。最终尺寸需结合开关、触点、安装孔及密封占位验证。
- 电子部分位于密封干舱，感压面通过匹配密封结构接触水压。防水涂层不替代干舱密封。
- 压力口避开迎水前端，使用侧向静压口并排除气泡，验证腔体和通道动态响应。
- 1 m/s 下落速度对应约 500 Pa 动压，相当于约 5 cm 水柱，可能成为主要测量误差。
- 灌封胶不覆盖感压凝胶，避免收缩应力作用于 IMU；按传感器资料安排湿干循环与维护。

## 14. 调试验收与待完成事项

1. 限流供电检查各电压、启动波形、静态和负载电流。
2. 验证电池保护、充电限流、终止、NTC 和开关行为。
3. 验证 SWD、USB、传感器 ID、Flash 完整容量及超过 16 MiB 的寻址。
4. 检查 DRDY、时间戳、SPI 互斥和 I²C 波形。
5. 连续采集至少 10 分钟，检查 CRC、序号、缓存水位、丢样计数。
6. 验证低压停止及异常断电恢复；停止键先完成写入，再提示可关机。
7. 完成密封试验、IMU/磁场/已知深度标定及实际下落动态验证。

投板前仍需确定：电池完整型号、MS5837 订购后缀和密封图、电感与保护器件型号、全部封装库、CAD 原理图 ERC、BOM 位号、PCB DRC、固件及时基校验。

## 15. 参考资料

- [TI BQ24074](https://www.ti.com/lit/gpn/bq24074)
- [TI TPS63031](https://www.ti.com/lit/ds/symlink/tps63031.pdf)
- [ST STM32L432](https://www.st.com/resource/en/datasheet/stm32l432kb.pdf)
- [TDK ICM-42688-P，DS-000347 Rev1.6（官方链接；本次未能直接读取）](https://product.tdk.com/system/files/dam/doc/product/sensor/mortion-inertial/imu/data_sheet/ds-000347-icm-42688-p-v1.6.pdf)
- [TDK ICM-42688-P，DS-000347 Rev1.2，SparkFun托管（本次核实版本）](https://cdn.sparkfun.com/assets/f/e/4/5/a/ICM-42688-P_Datasheet.pdf)
- [Bosch BMI088（旧板参考）](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bmi088-ds001.pdf)
- [ST LIS2MDL](https://www.st.com/resource/en/datasheet/lis2mdl.pdf)
- [TE MS5837-30BA C6，AMSYS 托管](https://www.amsys-sensor.com/downloads/data/MS5837-30BA-AMSYS-datasheet.pdf)
- [Winbond W25Q256JV Rev Q，TI 站点托管](https://e2e.ti.com/cfs-file/__key/communityserver-discussions-components-files/908/W25Q256JV-SPI-RevQ-02072025-Plus.pdf)

采购与投板以实际订购型号的厂家资料为准。

<a id="icm42688-migration"></a>

## 16. ICM-42688-P 迁移步骤（仅文档，尚未实施）

### 16.1 KiCad修改顺序

1. 先备份现有工程；在原理图中将实际位号U104的BMI088换为ICM-42688-P符号。核对14脚编号、1脚标记及厂家推荐焊盘，不能只改Value，也不能复用原16脚封装`PQFN50P450X300X100-16N`。
2. 按第7节重接电源、地、去耦及SPI。保留PA5/PA6/PA7和Flash PB1；PA4的`ACC_CS_N`改为`IMU_CS_N`。删除旧`GYR_CS_N`到IMU的连线及不再需要的上拉，PB0留作预留，**不能把两个旧片选短接到新CS**。
3. `BMI088_INT1`改为`IMU_INT1`并保留PA0；本方案将新IMU第9脚接GND，断开PA1旧陀螺DRDY连线，PA1留作预留并禁用EXTI。可选INT2接法须按第7节另行改线，不能与第9脚接地同时使用。
4. 重新分配去耦与地过孔，核对保留脚、焊盘和SPI网络无悬空/误短接。运行ERC，使用“从原理图更新PCB”替换封装，重布IMU局部走线、覆铜并运行DRC；不能沿用旧封装上的焊盘连线。
5. 更新BOM、贴片方向图和板卡版本；ICM-42688-P的原生感测轴按数据手册确认，旧BMI088的一号角与安装映射不作依据。

### 16.2 固件修改入口

| 文件/目录 | 待修改内容 |
|---|---|
| `firmware/components/bmi088/` → 新的 `components/icm42688/` | 用单SPI接口驱动替换双器件驱动；实现复位、ID校验、寄存器bank选择、配置回读、低噪声模式、FIFO启停/清空和组合包解析。不能保留BMI088加速度读取的额外dummy byte规则 |
| `firmware/app/inc/application.hpp` | 将`acc_bus_`、`gyro_bus_`合为PA4上的`imu_bus_`；更换头文件、类型与构造参数；Flash PB1不变 |
| `firmware/platform/stm32/src/board.cpp`、`include/uw_board.hpp` | 片选高电平预装和`StmSpi::exchange()`互斥只操作PA4/PB1；不再操作PB0。PA0作为统一IMU中断，默认关闭PA1 EXTI；同步调整`Edges`及中断计数/快照，不在ISR中读总线 |
| `firmware/app/src/application.cpp` | 更换初始化及`sensors`读数接口；两次独立`accel_fifo()`/`gyro_fifo()`改为一次读取组合FIFO，每包生成加速度/陀螺仪两条记录；重做配对、无效样本和丢样计数，不能两次消耗同一个FIFO |
| 同文件`start()` | 重置新FIFO及相关中断/时间状态，元数据ODR写1000/1000、量程写16/2000；不改变UTC锚点与压力PROM字段 |
| `firmware/tests/host/main.cpp`、`sensor_tests.cpp` | 替换BMI088专用假设备测试，覆盖单CS读写、ID不符、I/O失败、bank切换、FIFO包头/长度/字节序、无效值、截断包、溢出恢复、start重置和TIM2回绕 |

`firmware/xmake.lua`已通过`components/*/src/*.cpp`和`components/*/include`发现组件，无需另列硬编码源文件清单。驱动仍只依赖ports/core；本次不改`firmware/mcu/`生成代码。以后用户通过CubeMX重新生成GPIO时，也必须同步核对板级覆盖层，避免再次把PB0设回旧陀螺片选或启用旧PA1中断。

**初始化核对点（待实现）：** 显式选Bank0；DEVICE_CONFIG软复位后至少等1 ms再访问，检查WHO_AM_I=0x47。保持传感器OFF时，`GYRO_CONFIG0(0x4F)=0x06`、`ACCEL_CONFIG0(0x50)=0x06`分别选择±2000 °/s、±16 g和1 kHz；在`PWR_MGMT0(0x4E)`中将两路模式位设为LN（低四位0x0F，其他位按需保留）。从OFF开启后200 µs内不得写寄存器；陀螺仪启用后至少保持开启45 ms，这是最短开启时间，**不是所有样本45 ms后都保证有效的声明**。配置回读、滤波设置、数据稳定等待、INT1路由和FIFO启用顺序仍需按手册完整实现，不能只写这几个寄存器就开始记录。

**FIFO和时间戳：** 初版固定使用16位加速度+16位陀螺仪组合包，关闭20位高分辨率扩展；标准六轴Packet3为16字节（包头1、加速度6、陀螺仪6、温度1、时间戳2），高分辨率Packet4为20字节。按包头与配置判长度，不沿用BMI088任一路的包长或固定读法。处理温度/时间字段、ODR变化标志、空包/无效采样和溢出；总线字节序与日志小端格式分别处理。应用仍可约2 ms排空一次，但要验证FIFO计数单位、分批读取上限和新帧到达竞争。

旧加速度回推周期625 µs需改为1000 µs；同包两条记录使用同一包的时间锚点，但相同ODR/时间戳不代表已补偿两路滤波延迟。初版若继续用DRDY+标称周期估时，应明确中断与FIFO快照关系并保留`estimated_time`；若改用芯片FIFO的16位timestamp（分辨率可选1 µs或16 µs），先按所选分辨率/回绕规则展开并映射到TIM2，不能直接把芯片tick写成日志`time_us`。FIFO水位中断与“最新样本DRDY”不是同一个时间锚，不能互换后仍使用旧回推公式。

### 16.3 解码器与上位机必须同时适配

- `firmware/tools/decode_log.py`目前硬编码24/32768，需从各会话元数据读取量程，按16/32768解码新会话、24/32768解码旧会话；不能全局替换常数。缺失/无效元数据时保留原始值并警告，不能给新板日志套旧比例。
- `host/crates/zjc-log/src/lib.rs`当前仅接受加速度量程3/6/12/24 g，需加入ICM配置16 g及测试。已有元数据读取机制可复用，但缺少元数据时的24 g回退不适合未知新板日志；CSV、曲线和分析输入都应检查正确单位。陀螺仪保持±2000 deg/s。
- `host/src/App.vue`更新参数页型号及1000 Hz/±16 g说明；`host/src/AnalysisPanel.vue`、`host/src/analysis/engine.ts`更新BMI088专属标签、安装说明、报错与参考资料，测试同步，保留加速度/陀螺仪共同安装旋转约束。不要因此改动LIS2MDL的左手性修正。
- 新板执行静止六面/正向转轴验证，重新确认IMU与地磁计之间的轴映射，必要时重做最终装配磁标定；不从旧校准文件推断新板方向。
- 日志布局及量程字段含义不变时可沿用UWCFG002，细节见[日志格式迁移说明](../firmware/docs/log-format.md)。保留旧二进制及旧24 g回归样例，另加16 g和同一Flash中混合新旧会话测试；增加芯片标识或改载荷/时间语义时另做格式版本升级。

### 16.4 验收顺序

1. 断电检查电源/地和14脚连线；限流上电确认3.3 V、静态电流及CS默认高，读取WHO_AM_I并回读关键配置。
2. 示波器/逻辑分析仪确认SPI模式0、5 MHz、单片选和PA0中断；IMU与Flash共总线时互不选中，未启用INT2不触发采样。
3. 静止六面检查约±2048 LSB对应±1 g；已知转速检查陀螺量程和轴向；确认两路约1000样本/秒、时间配对与跨回绕处理。入水/触底单独检查±16 g和±2000 deg/s是否饱和，饱和样本不可通过软件恢复。
4. 运行固件C++、Python解码、Rust和前端分析测试；使用旧24 g、新16 g、混合会话以及缺失元数据日志核对CSV和分析输入，确保没有1.5倍加速度误差。UI变更后实际启动浏览器/桌面验证标签、加载与导出。
5. 连续记录至少10分钟，校验CRC、样本数、队列/FIFO丢失和I/O错误；stop后等待STOPPED再关机，验证Flash竞争、低压与异常断电恢复。本次未执行以上迁移或实板验收。
