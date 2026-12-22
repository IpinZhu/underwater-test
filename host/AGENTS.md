# AGENTS.md — ZJC 上位机开发指南

本文件适用于 `host/`。项目总约束见根目录 [agent.md](../agent.md)；用户当前指令优先。

## 目标与来源

- 本目录是面向 ZJC 水下记录仪的独立上位机，从项目外部的 Host 框架复制而来；原框架目录不作为构建依赖，也不应在其中修改。
- 技术栈：Rust + Tauri 2 + Vue 3 + TypeScript + Vite。
- 业务覆盖：读取设备日志并导出/绘图；读取、应用和保存设备配置；用户授权的本地离线数据分析（地磁校准、预处理、姿态融合与导出）。不要扩成通用实时控制或自动实验平台。

## 结构

| 路径 | 职责 |
| --- | --- |
| `crates/host-transport` | 通用串口/TCP/UDP/HID/BLE 链路，原样复用，不解释 ZJC 协议 |
| `crates/zjc-log` | UWPG v1 页校验、解码、CSV、视图降采样、模拟日志 |
| `crates/zjc-device` | 文本命令协议、超时与故障处置、分块下载、配置回读（仅 USB 转串口） |
| `src-tauri/src/lib.rs` | 薄 Tauri 桥：会话锁、取消、原始日志缓存、自动下载落盘、CSV/原始文件保存 |
| `src-tauri/src/run_log.rs` | 桌面运行日志文件（可执行文件同级 `logs/`，失败回退 `app_log_dir()`）及 `log_file_path`/`append_log`/`open_log_folder` 命令 |
| `src/api.ts` | 类型化 Tauri 调用（含桌面运行日志命令 `logApi`） |
| `src/useRunLog.ts` | 最近 200 条操作日志列表与桌面运行日志写入/目录打开 |
| `src/App.vue`、`src/SignalChart.vue` | 工作台、参数页、曲线/表格/PNG |
| `src/AnalysisPanel.vue`、`src/analysis/` | 离线分析 UI、工作线程、完整输入、地磁校准、滤波、姿态解算与导出；算法见 [docs/analysis.md](docs/analysis.md) |
| `tests/smoke.mjs` | 通过 Chrome DevTools Protocol 驱动浏览器/桌面模拟流程；产物在忽略的 `tests/artifacts/` |

Rust DTO 使用 camelCase 输出到 TypeScript。修改字段时同步 `zjc-log`/`zjc-device`、`api.ts`、组件和测试。

## 设备协议（必须与固件同步）

串口 460800/8N1，ASCII 换行命令。连接时直接打开串口（发送空换行清理残留行状态后短暂排空，不执行阻塞式 `info` 握手），连接后由状态轮询异步同步状态、UTC、配置和会话列表：

- `info` → `UWREC 1 log_limit=33550336`（固件保留供手动终端或命令行工具查询，上位机连接阶段不再强制握手）。
- `config` → `UWCONFIG 1 duration_s=600 autostart=0 surface_pa=101325 persisted=0`。
- `config set <1..600> <0|1> <30000..200000>` 仅改 RAM；`config save` 保存并回读。
- `status`、`sessions`、`start`、`stop`、`zero`、`dump <地址> <长度>`、`clear YES`。
- `sessions` → `UWSESSIONS 1 count=<N> truncated=<0|1>`，随后 `N` 行 `UWSESSION id=<id> start=<addr> end=<addr> records=<count> complete=<0|1> utc_valid=<0|1> utc_ms=<ms>`，以 `UWSESSIONS END` 结尾；仅空闲时允许，供上位机选择性下载指定组数据。
- `clear YES` → `UWCLEAR 1 bytes=<N>`，随后设备异步自顶向下仅擦除已用日志区（保留最后 4 KiB 配置区），`status` 期间回报 `state=erasing` 和剩余字节，完成后输出 `CLEARED` 并回到 `state=idle end=0 error=0`。上位机须经用户二次确认后才发送 `clear YES`。
- `time` → `UWTIME 1 valid=<0|1> utc_ms=<Unix毫秒>`；`time set <Unix毫秒>` 只允许空闲时由用户主动点击校时（2020年至2099年底）。重启需重新校时，LSI内部RC只提供粗略UTC；不能把毫秒字段当成毫秒级精度。
- `dump` 先返回 `UWDUMP <地址> <长度>`，随后是指定字节数的原始二进制，可能包含换行和 `ERR` 文本。不得按行解析。
- 设备拒绝 `ERR ...` 是业务结果，不应把会话标记故障；超时、非预期文本、长度不符、CRC/解析失败必须关闭或故障化会话。
- 运行控制不自动重试。开始记录必须用户明确点击。

## 数据与导出

- 下载按 8192 字节分块，显示总进度；支持按会话选择性下载（仅 `dump` 所选会话地址区间）或下载全部原始区（`status.end` 为上限）。桌面端读取完成后默认将未修改的原始 `.bin` 自动保存至本地下载目录（系统下载目录 `zjc-recorder/`，失败时依次回退到程序同级 `downloads/` 与 `app_data_dir()/downloads/`，采用 `create_new` 绝不覆盖已有文件），界面显示保存路径并提供“打开下载目录”与手动“保存原始文件”。取消通过关闭链路实现，提示用户等待当前块发送完再重连。
- 新日志完整解析成功后才替换旧原始缓存；失败保留先前数据。
- 原始缓存上限 33550336 字节，保存原始文件不修改内容。
- `zjc-log` 校验 magic、版本、长度、CRC32、尾标记；坏页计数并警告，不静默丢弃。
- 曲线每通道最多 2000 点并保留桶内极值；表格最多 200 行；CSV 必须导出所选会话全部有效记录，不受显示范围或降采样影响。
- 多会话时间轴互相独立，不能拼接。UWCFG002新增UTC锚点仅在本次启动已校时时有效，UWCFG001或未校时不推测绝对时间；LSI/串口延迟使UTC不适于精密同步。锚点在元数据偏移52～59（Unix毫秒），偏移60为有效标志；CSV在原有16列后追加`utc_ms`、`utc_iso`，异常下溢时保留原time_us但不生成UTC。已知 start 边界 uint32 下溢必须保留并告警，不能为了图表好看过滤。
- 压力/温度/深度依赖会话元数据和 02BA01 校准；缺失时只保留 D1/D2，不猜单位。
- 串口选择器提供带小箭头的下拉列表（USB 串口置顶）与手动输入；连接直接打开串口不阻塞握手，后台立即触发状态/配置/会话同步。
- 3D 下落深度与姿态视图支持离线回放与联机约 10 Hz 实时监测；内置 SO(3) 姿态校准（静止姿态校准估计三轴陀螺零偏并校平安装倾角、可选归零偏航，以及当前姿态归零/清除校准），仅作用于本地显示与零偏参数，不改写设备或原始日志。
- IMU分析使用通用标签；原生坐标的默认轴映射仅是候选，尚未实板验证，界面和文档不得声称已完成板坐标映射。
- Python及Rust按会话有效量程换算IMU数据，支持当前16 g及有效旧24 g；缺少或无效量程保留原始值，不猜物理单位。UWPG/UWCFG002布局未因迁移改变。
- 分析使用所选会话完整有效记录，经内部 `UWAI v1` 二进制 IPC 送入工作线程，不得用绘图/预览数据代替。分析 CSV 是独立格式，不修改原始 CSV；未知单位不猜测，排除项必须计数，源文件保持不变。
- 真实 LIS2MDL 分析映射须修正原生左手性；默认候选不代表实板验证。校准不能替代轴映射。未校准调试、合成数据、独立断段必须明确标注；算法参数和校准随报告导出。

## 配置与持久化

- 应用配置修改 RAM；保存才断电保留。界面分别提供，不得合并成功提示。
- 应用和保存都由设备回读确认；声称成功前必须比对返回值。
- 保存仅在记录器空闲、存储就绪时允许。
- 固件用最后 4 KiB 的 16 个 256 B 页追加配置：启动取最后有效页，CRC/尾标记校验，满页仅回收该扇区。回收期间掉电可能丢失保存配置，但不影响实验日志；界面需保留该提示。
- 已保存配置时固件拒绝 `flash_test YES`；上位机不提供整片擦除（`erase YES`）和 Flash 测试入口，仅提供带确认弹窗的日志清空入口（`clear YES`，保留配置区）。
- 采样率与量程仍固定；开放它们必须同步修改日志元数据、解码器和记录格式版本。

## 命令与验证

```powershell
npm ci
npm run build
npm run test:analysis
node --test tests/status-poller.test.mjs
cargo test --workspace
cargo fmt --all -- --check
npm run tauri build -- --debug --no-bundle
```

- 协议或会话变更：补充分帧、二进制含换行、超时、迟到/非预期应答、确认不一致、分块长度异常测试。
- `tests/artifacts/`、`dist/`、`target/`、`node_modules/`、`src-tauri/gen/` 不提交。
- 回环/合成单测不能替代实机串口验收；报告时明确哪些只在本地单测或回环环境验证。

## 界面

- 保持浅色卡片、绿色强调、暗色主题和 390 px 窄屏可用；右侧卡片不能被裁切。
- 每个按钮有真实行为或明确禁用原因；不放假成功提示。通信失败后允许重新连接。
- 普通界面中文，单位、时间和错误信息准确。图表遵循独立单位轴、直接标签、表格替代和键盘/指针查看。
- 数据在本地处理，不自动上传。

## 交付

报告：实现入口、实际执行的检查、仅模拟/回环验证的路径、尚未实机验证的部分。不要提交或推送，除非用户明确要求。
