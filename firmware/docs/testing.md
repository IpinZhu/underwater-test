# 测试与上板验收

## 自动测试

主机测试使用假SPI、I²C和NOR存储，测试不访问串口、不擦除真实Flash。C++测试使用独立检查宏，release模式也不会被NDEBUG关闭。

| 组 | 覆盖内容 |
|---|---|
| core | CRC32标准向量、队列满/回绕、时间回绕、坐标映射合法性 |
| pressure | 30BA压力单位、冷/热温补分支、CRC4、深度 |
| flash | 0x13/0x12/0x21四字节地址、>16MiB、页边界/越界/忙 |
| bmi protocol | 两路协议、加速度dummy byte、错误ID、总线失败 |
| page format | 小端序列化、CRC、尾部不完整页 |
| recorder | 异步追加、排空、读回校验、重启追加 |
| power loss | 脏扇区隔离、原有数据不被覆盖 |
| failures | 读回损坏、编程超时、1024条队列溢出 |
| console | 擦除确认词、数值溢出、尾部垃圾、超长行 |
| IMU FIFO | 加速度帧头及陀螺仪批量解析 |
| pressure state | PROM加载、50Hz转换状态机、错误标定拒绝 |
| magnetic | 初始化、DRDY读取、错误ID拒绝 |
| storage limit | 最后可用页及满盘不回绕 |
| Python 4项 | 向量单位、PROM压力解码、CRC拒绝、缺少元数据时保留原始值 |

## 上板测试构建

~~~powershell
.	oolsuild.ps1 -Mode hardware
~~~

烧录后start被禁用。依次执行：

1. status：电压应与万用表的VCC测量接近，计数持续增长。
2. sensors：init均为0，静置时加速度模长接近1g、陀螺仪接近0；磁场会随姿态改变。
3. 用已知方向转动模型，记录每个传感器原生轴；不依据1脚位置猜测轴交换。
4. 已知水深下检查压力与温度补偿，水面zero后检查深度变化。
5. flash_test YES：仅测试0x01FFF000～0x01FFFFFF最后4KiB，覆盖32MiB器件的高地址寻址。
6. 正常构建采集10分钟，核对计数/CRC/序号和平均ODR；目标是无溢出、无总线错误。
7. 逻辑分析仪测DRDY到读取延迟、SPI片选互斥和I²C上升时间。
8. 发stop、收到STOPPED后磁铁关机；另外专门做一次异常断电恢复实验。
9. 测试低电压停止；硬件电池保护必须独立有效。
10. 测磁铁移走后地磁计读数恢复情况，完成最终装配后的磁场标定。

注意：flash_test YES是明确的破坏性保留扇区测试；erase YES会删除整颗Flash历史数据。固件绝不在启动时自动调用这两项。
## Makefile构建回归

xmake lua tests/build/test_makefile.lua 验证真实源码清单、CRLF/LF、GCC变量、嵌套条件、追加赋值、引号路径及循环变量拒绝。CubeMX生成文件不由测试修改。
