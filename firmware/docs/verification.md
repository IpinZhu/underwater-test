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