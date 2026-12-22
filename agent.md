# 项目维护说明

本文供维护者和开发agent使用。先阅读[项目README](README.md)与[固件说明](firmware/README.md)，再查看当前Git状态。适用范围为本仓库；用户当前明确指令优先。

## 目录边界

- hardware/为KiCad原理图、PCB、本地符号及封装库。具体连接以当前工程为准，hardware/README.md包含早期设计内容。
- host/是基于Host框架独立建立的Tauri/Vue上位机；zjc-device处理设备协议与会话，zjc-log处理原始页及CSV，host-transport保持通用。仅保留USB转串口直连（无模拟器）；回环单测不能替代串口实机验收。不要改动外部框架源目录。
- firmware/app/放C++应用入口、对象装配、配置和实验流程。
- firmware/components/按功能放独立组件。驱动依赖ports/core，不直接引用STM32 HAL。
- firmware/platform/stm32/实现HAL适配和生成初始化接入。
- firmware/mcu/为CubeMX生成目录，不直接修改、重排或格式化其中的文件。用户重新生成后，适配mcu外的构建和平台层。
- firmware/makefile_luaparser/负责读取生成Makefile的声明，不执行其中的recipes或shell命令。
- firmware/tests/保留主机、解析器和解码测试；tools/只放数据导出等必要工具。

## 构建与源码管理

- MCU源码、启动文件、包含目录、宏、CPU/FPU/ABI和链接脚本以firmware/mcu/Makefile为来源，不另维护HAL源码清单或复制链接脚本。
- 固件用C++20，不使用异常、RTTI或动态内存。接口抽象放ports，避免在驱动中耦合板级引脚或HAL句柄。
- 日常入口保持xmake编译、xmake run烧录；烧录配置统一为firmware/openocd.cfg。不要重复新增PowerShell构建入口、备用链接脚本或工具链回退流程。
- 当前平台层仍修正生成代码中的IMU中断GPIO、SPI位宽/分频、ADC采样时间等。不能因Makefile可用就盲目删除这些修正。
- 新组件附必要的正常、边界和错误路径测试。修改数据格式时同步版本、元数据、解码器和协议说明。
- 修改设备文本协议、`UWCFG`元数据字段或CSV列时，必须同步固件、`firmware/tools/decode_log.py`、上位机`zjc-device`/`zjc-log`、前端类型和测试；不能只改一端后宣称兼容。

## 验证命令

以下命令在firmware目录执行。

~~~powershell
# 固件
xmake f -c -p cross -a arm --host_tests=n --hardware_test=n --autostart=n -m release -y
xmake

# 仅预览烧录命令，不连接硬件
xmake run underwater preview

# Makefile解析器
xmake lua tests/build/test_makefile.lua

# C++组件测试
xmake f -c -p mingw -a x86_64 --host_tests=y -m release -y
xmake
xmake run tests

# Python解码器
python -m unittest discover -s tests/python -v
~~~

xmake记住配置。主机测试结束后切回cross/arm和正常固件选项，避免下一次xmake run执行错误目标。CubeMX重新生成后重新配置并执行xmake -r。按改动影响范围执行检查；纯文档修改检查链接、格式和Git差异即可。

上位机命令、协议约束和UI回环验收见[host/AGENTS.md](host/AGENTS.md)。修改协议、元数据或上位机行为时，除固件主机测试外还要运行`cargo test --workspace`、`cargo fmt --all -- --check`、`npm run build`及浏览器/桌面smoke流程。

对mcu接入层的改动，核对当前生成文件的SHA256没有被修改，并检查链接映射的主RAM边界及至少4KiB栈。编译通过和假设备测试不能代替上板通信、时序与连续记录验收。

## 当前数据与时间假设

- 当前KiCad IMU为U110 ICM-42688-P，固件使用单SPI、加速度/陀螺仪均1000Hz、±16g/±2000deg/s及标准16字节六轴FIFO包。接线及待验收事项见hardware/README.md第7、16节；未完成硬件验证。
- Python及Rust按会话有效量程换算，保留有效旧±24g日志；缺少或无效量程时保留原始值，不猜单位。UWPG/UWCFG002布局不变；前端使用通用IMU分析标签，默认轴映射仅为候选。
- 地磁100Hz；MS5837使用02BA01公式，压力目标50Hz、OSR4096。
- 坐标按传感器原生轴保存。板上1脚方向不能直接当作感测轴方向，未经验证不写死轴交换或符号。
- 每条记录time_us仍是相对本轮start的uint32微秒值，源于1MHz TIM2；不是RTC日期，也不是模型释放时刻。UWCFG002可选UTC锚点仅是上位机本次启动校时后的粗略推算，原生UWCFG001和未同步会话无绝对时间。
- `time`/`time set <Unix毫秒>`只用于手动UTC校时，`time set`仅在空闲时允许；有效范围2020年至2099年底，校时失败或RTC不可用不能阻止相对时间记录。不要自动联网/自动改设备时间。
- UTC锚点写入UWCFG002偏移52～59，偏移60为有效标志；记录仍用相对time_us，CSV末尾附加`utc_ms`/`utc_iso`，异常下溢时间保留原值但不生成UTC。
- IMU在FIFO计数两侧取得最新INT1 DRDY快照，发生竞争时重试一次，必要时回退TIM2；按标称1ms回推，同包两条记录时间相同。地磁为读取时间；压力为转换中点估计。estimated_time标记不应被忽略。
- 暂未完成sensor-time同步、滤波延迟补偿或精密时钟校准，不能把1µs分辨率写成1µs精度。
- RTC时钟只能使用内部LSI RC（不是外部晶振），仅在本次启动经上位机校时后将粗略UTC写入UWCFG002元数据；重启不继承有效位，尚未核实VBAT独立供电。高精度仍以TIM2相对时间和进一步标定为准；不得把毫秒字段或软件显示写成毫秒精度。
- 已知未修复问题：MS5837首个结果可能跨越start边界，导致相对时间uint32下溢。修复时补充状态机/应用边界测试，不能只在CSV中静默删掉异常值来掩盖问题。
- 压力D2温度值更新频率低于D1，没有单独的温度采样时间戳。

## 数据保留与硬件操作

- 默认启动只恢复和追加，不擦除、不覆盖历史实验；最后4KiB保留用于配置日志和受保护的显式Flash测试，不能另占历史记录区。
- 配置保存16页追加，满后仅回收预留扇区；回收期间掉电可能回到默认配置，不影响实验日志。保存配置后flash_test应拒绝擦除。UW_AUTOSTART仅提供没有保存配置时的默认值。
- erase YES会擦除整颗Flash；flash_test YES会擦除保留扇区。没有用户对实际设备操作的授权时，只构建、测试和预览，不执行烧录或擦除。
- 霍尔会直接切电，软件不能延迟关机；先stop并等待STOPPED，再贴磁铁。操作磁铁应远离地磁测量区。
- 同一页编程不是掉电原子操作；CRC和尾标记用于识别完整页，RAM缓存和正在编程的页可能丢失。

## 保持工作区干净

- 保留用户已有改动，不把无关修改混入本次提交，也不为了干净而回退用户文件。
- 删除已被新实现替代的重复代码与配置，同时更新README和引用；保留必要的测试及原始数据。
- build/、.xmake/和Python缓存不提交。firmware/.gitignore的/build/必须保持根目录锚定，避免误忽略tests/build/。
- 不做无范围的递归删除。清理前核实具体路径，源文件和生成缓存分开处理。
- 按用户要求完成提交，不主动推送远端；提交前查看暂存差异并运行git diff --cached --check，提交后检查git status。

[日志格式](firmware/docs/log-format.md) · [上板测试](firmware/docs/testing.md) · [验证记录](firmware/docs/verification.md)
