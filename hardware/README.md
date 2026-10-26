# 水下下落实验记录仪 PCB 原理图方案

更新日期：2026-10-26

## 1. 设计目标与状态

- 最大水深：5 m；单次记录：10 分钟。
- IMU 目标采样率约 1 kHz。
- PCB 不超过 30 × 30 mm，电池允许叠放。
- 建议四层板、双面贴装、0402 阻容。
- 本文是连接设计方案，尚未生成 CAD 原理图，未完成 ERC、PCB 布局或实板验证。

## 2. 器件选型

| 位号 | 功能 | 型号 | 说明 |
|---|---|---|---|
| U1 | 充电及电源路径 | BQ24074RGTR | 单节 4.2 V 锂电池 |
| U2 | 升降压 | TPS63031DSKR | 固定 3.3 V |
| U3 | MCU | STM32L432KCU6 | UFQFPN32，5×5 mm |
| U4 | IMU | BMI088 | 加速度、陀螺仪独立片选 |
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
+3V3 ── MCU / BMI088 / LIS2MDL / MS5837 / Flash
SPI1 ── BMI088 加速度、BMI088 陀螺仪、Flash（三路独立片选）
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
| 6 | PA0 | BMI088 加速度 DRDY |
| 7 | PA1 | BMI088 陀螺仪 DRDY |
| 8 | PA2 | 调试串口 TX 触点 |
| 9 | PA3 | SYS_SW 分压 ADC |
| 10 | PA4 | ACC_CS_N |
| 11 | PA5 | SPI1_SCK |
| 12 | PA6 | SPI1_MISO |
| 13 | PA7 | SPI1_MOSI |
| 14 | PB0 | GYR_CS_N |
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

## 7. U4：BMI088

| 脚号 | 名称 | 连接 |
|---|---|---|
| 1 | INT2 | 悬空，可预留焊盘 |
| 2 | NC | 按厂家要求接 GND |
| 3 | VDD | +3V3 |
| 4 | GNDA | GND |
| 5 | CSB2 | PB0 / GYR_CS_N |
| 6 | GNDIO | GND |
| 7 | PS | GND，选择陀螺仪 SPI |
| 8 | SCK | SPI1_SCK |
| 9 | SDI | SPI1_MOSI |
| 10 | SDO2 | SPI1_MISO |
| 11 | VDDIO | +3V3 |
| 12 | INT3 | PA1 |
| 13 | INT4 | 悬空 |
| 14 | CSB1 | PA4 / ACC_CS_N |
| 15 | SDO1 | SPI1_MISO |
| 16 | INT1 | PA0 |

- VDD、VDDIO 各 100 nF，附近另加 1 µF。
- 两路片选各 10 kΩ 上拉到 +3V3；上电先全部取消片选。
- SPI 初始建议 5 MHz，按官方驱动处理启动、SPI 切换及加速度读取 dummy byte。
- 加速度计没有原生 1 kHz 档位。建议记录加速度 1.6 kHz、陀螺仪 1 kHz，各自带时间戳，后处理对齐。
- 初版量程建议 ±24 g、±2000 °/s，检查入水和触底饱和后调整。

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

使用普通 SPI，三路片选互斥。SCK、MOSI 在 MCU 端各预留 22 Ω 串联电阻。E 封装不可使用 SOIC16 符号；如库中有中心裸焊盘，按实际封装图确认处理，不自行当作第 9 个功能引脚。

固件要求：

- 使用正确的 4 字节地址指令，避免超出 16 MiB 后回绕。
- 实验开始前擦除记录区，遵守 256 字节页编程边界。
- 编程 BUSY 时继续采集，至少预留双 8 KB RAM 缓冲，按最坏延迟实测调整。
- 数据块包含序号、长度和 CRC，允许恢复异常断电前的完整块。

## 11. 记录格式与容量

每条记录可用 12 字节：类型 1 B + 状态 1 B + 时间戳 4 B + 载荷 6 B。文件头记录单位、量程、采样配置、标定参数。

| 数据 | 频率 | 10 分钟容量（十进制） |
|---|---|---|
| 加速度 | 1600 Hz | 11.52 MB |
| 角速度 | 1000 Hz | 7.20 MB |
| 磁场 | 100 Hz | 0.72 MB |
| 压力等 | 约 50 Hz | 约 0.36 MB |
| 合计 | — | 约 19.8 MB，另加块头及低速辅助记录 |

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
│         BMI088          │
│         MCU             │
│ Flash       充电/升降压区 │
│ 调试触点      充电数据触点 │
└────────────────────────┘
```

- 建议完整内层地平面，缩小功率开关回路，功率回流远离传感器。
- 地磁计与电感、电池大电流回路分置对角；保护板、铁磁零件不叠在地磁计上方。最终装配后进行硬铁、软铁标定。
- BMI088 尽量靠近模型重心，标记 XYZ；偏心安装考虑杆臂加速度。封装下方顶层禁布区按厂家推荐处理。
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
- [Bosch BMI088](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bmi088-ds001.pdf)
- [ST LIS2MDL](https://www.st.com/resource/en/datasheet/lis2mdl.pdf)
- [TE MS5837-30BA C6，AMSYS 托管](https://www.amsys-sensor.com/downloads/data/MS5837-30BA-AMSYS-datasheet.pdf)
- [Winbond W25Q256JV Rev Q，TI 站点托管](https://e2e.ti.com/cfs-file/__key/communityserver-discussions-components-files/908/W25Q256JV-SPI-RevQ-02072025-Plus.pdf)

采购与投板以实际订购型号的厂家资料为准。
