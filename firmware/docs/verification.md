# 验证记录

日期：2026-10-27

## 环境

- Windows PowerShell
- xmake 2.9.7
- ARM GNU Toolchain 14.2.Rel1 / arm-none-eabi-g++ 14.2.1
- MinGW g++ 14.2.0（主机测试）
- Python 3（解码工具测试）

## 已执行

| 检查 | 结果 |
|---|---|
| 正常固件 build.ps1 -Mode firmware | ELF/HEX/BIN生成成功 |
| 上板测试固件 build.ps1 -Mode hardware | ELF/HEX/BIN生成成功 |
| 自动记录固件 build.ps1 -Mode auto | ELF/HEX/BIN生成成功 |
| C++ 主机测试 | 13组全部通过 |
| Python unittest | 4项全部通过 |
| mcu目录SHA256前后比对 | 1283个文件，0个变化，文件总数未变 |
| 固件烧录/真实硬件测试 | 未执行 |

## 镜像大小（arm-none-eabi-size）

| 模式 | text | data | bss |
|---|---:|---:|---:|
| firmware | 34836 | 96 | 19552 |
| hardware | 33988 | 96 | 19552 |
| auto | 34852 | 96 | 19552 |

bss统计包含链接脚本预留的4KiB栈空间。链接脚本检查RAM空间足以保留该栈。实际栈峰值仍需上板测量。

历史上曾在受限环境用LLVM完成ARM交叉构建；迁入本目录并解除限制后，最终三种镜像均使用ARM GCC重新构建。原有mcu文件没有因编译器切换而修改。

上述验证证明构建和受测逻辑通过，不证明实际传感器通信、FIFO实时吞吐、标定精度或水下实验可靠性。按testing.md完成实板验收。
## 日常命令接入
已验证直接 xmake 编译，以及 xmake run underwater preview 对当前ELF生成正确OpenOCD命令。未执行实际烧录。固件目标的 xmake run 会使用ST-Link执行program/verify/reset/exit；主机tests目标仍执行测试。
