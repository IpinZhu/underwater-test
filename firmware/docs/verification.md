# 验证记录

日期：2026-10-27；基线为本次替换后的Makefile版mcu目录。

## 构建入口

- 日常编译：xmake。
- 烧录：xmake run，使用唯一的openocd.cfg。
- 烧录预览：xmake run underwater preview，不访问硬件。
- MCU配置来源：mcu/Makefile；源码、启动文件、头文件、宏、CPU/FPU/ABI、链接脚本和库由解析器读取。
- 当前配置：cross/arm/release，普通手动记录模式。

## 验证结果

| 检查 | 结果 |
|---|---|
| 普通固件 | 编译并生成ELF/HEX/BIN通过 |
| 自动记录固件 | 编译通过 |
| 上板测试固件 | 编译通过 |
| Makefile解析器 | 真实清单、CRLF/LF、GCC选择、嵌套条件、+=、引号路径、循环变量测试通过 |
| C++主机测试 | 13组全部通过 |
| Python解码测试 | 4项全部通过 |
| 新mcu目录SHA256比对 | 1282个文件，整理前后0个变化 |
| OpenOCD烧录命令 | 预览验证通过，未实际烧录 |

## 当前普通固件

ARM GNU Toolchain 14.2.Rel1，xmake 2.9.7：

| text | data | bss |
|---:|---:|---:|
| 65360 | 1792 | 17792 |

采用生成的48KiB主SRAM/16KiB SRAM2分区脚本。链接映射确认_estack=0x2000C000、_Min_Stack_Size=0x1000；栈由命令行提高到4KiB，生成链接脚本未改动。bss统计包括生成脚本的堆栈预留。

真实板卡通信、FIFO持续采集时序、标定、低压及磁铁断电测试尚未执行，按testing.md完成验收。

## 配置与协议增量（2026-10-27）

- 新增 info/config、config set、config save 文本协议及最后4KiB配置日志；主机C++测试增至17组，全部通过。
- 普通、自动记录、上板测试三种ARM构建重新编译通过；上位机 `host/` 的协议分帧、超时、回读、分块下载和日志解码测试通过。
- 配置保存/回收、上位机到真实串口的握手与下载均未在板卡验收；模拟器和回环结果不代表实机时序。

## RTC / UTC 增量（2026-10-27）

- 内部LSI RTC初始化、`time`/`time set`、UWCFG002 UTC锚点及软件毫秒相位实现完成；主机C++测试增至20组并全部通过。
- 正常、自动记录、上板测试三种ARM构建均重新编译通过；上位机Rust测试和浏览器/桌面模拟交互覆盖UTC校时、回读、会话锚点及CSV。Python解码器覆盖新旧元数据、未校时和异常时间，未生成虚假UTC。
- 未烧录、未连接真实RTC/板卡：LSI实际漂移、串口校时延迟、VBAT备份域供电和长时间UTC误差仍需按testing.md上板验收。

## 项目结项增量与实板验证（2026-12）

- **固件与解码更新**：
  - 串口波特率调整为 `460800 8N1`（通过 `config::uart_baud` 与平台桥接层配置，`firmware/mcu/` 保持零改动）；
  - 新增 `sessions` 会话索引查询与 `clear YES` 自顶向下日志区清空（保留最后 4 KiB 配置扇区）；
  - 压力补偿公式统一由 30BA 切换为 **MS5837-02BA01**（固件、Rust `zjc-log`、Python `decode_log.py` 三端一致，加入 TE 官方手册向量 `110002 Pa / 20.00 °C` 校验）。
  - 当前 ARM Release 固件尺寸：`text=75888`、`data=1760`、`bss=20240`。
- **上位机更新**：
  - 移除模拟器模式，仅保留 USB 转串口直连（去掉阻塞式 `info` 握手，增加下拉箭头串口选择且优先置顶 USB 串口）；
  - 支持按实验组选择性下载、自动保存原始 `.bin` 到本地下载目录、清空设备数据；
  - 集成 3D 下落深度与姿态可视化（离线回放 + 联机约 10 Hz 实时监测）及 SO(3) 姿态校准（静止陀螺零偏估计 + 安装倾角校平 + 可选偏航归零）；
  - 配置 Tauri 跨平台打包与 GitHub Actions `release.yml`（Windows / Linux / macOS 安装包 + STM32 固件）。
- **自动化验证**：
  - C++ 主机假设备测试 **21/21** 组通过；Python 解码测试 **8/8** 项通过；
  - Rust 工作区 `cargo test --workspace` **42/42** 项通过，`cargo fmt --check` 通过；
  - 前端 `npm run build`、`npm run test:analysis`（**26/26**）、`status-poller.test.mjs`（**6/6**）及 Tauri 桌面构建通过。
- **实板联机验证**：
  - 已在新焊 STM32L432KCU6 板卡上完成 SWD 烧录与串口通信验证；
  - `sensors` 实测返回 `init imu=0 mag=0 pressure=0 flash=0`，MS5837-02BA01 空气气压约 `103149 Pa`、温度约 `30.02 °C`，四器件初始化与基本读写正常；
  - 已实板验证 `start`/`stop` 连续采集、`sessions` 分组查询、`clear YES` 日志清空及 `dump` 数据导出。
  - 水下实际密封、极端入水冲击、整 10 分钟水下工况与现场磁环境标定仍以实验现场验收为准。