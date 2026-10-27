<script setup lang="ts">
import { computed, onMounted, onUnmounted, reactive, ref } from 'vue';
import { Activity, Cable, Check, ChevronRight, CircleHelp, Cpu, Download, FileDown, FolderOpen, HardDrive, Moon, Play, RefreshCw, Save, Settings2, SlidersHorizontal, Square, Sun, Terminal, Unplug, Waves, X, AlertTriangle, CheckCircle2 } from 'lucide-vue-next';
import SignalChart from './SignalChart.vue';
import { api, desktop, downloadText, MAX_LOG_BYTES, validate, type DeviceStatus, type Endpoint, type LogView, type Parameters, type Progress, type Series, type TimeStatus } from './api';

const tab = ref<'data' | 'parameters'>('data');
const dark = ref(false), connected = ref(false), simulated = ref(true), connectionSimulated = ref(true);
const port = ref(''), endpoints = ref<Endpoint[]>([]), busy = ref(''), cancelling = ref(false);
const status = ref<DeviceStatus>(), timeStatus = ref<TimeStatus>(), view = ref<LogView>(), progress = ref<Progress>({ received: 0, total: 0 });
const deviceParams = ref<Parameters>();
const draft = reactive<Parameters>({ durationS: 600, autostart: false, surfacePa: 101325, persisted: false });
const fileInput = ref<HTMLInputElement>();
const logs = ref<{ time: string; message: string; level: string }[]>([]);
const notice = ref(''), noticeError = ref(false), showHelp = ref(false);
const source = ref(''), datasetSimulated = ref(false), session = ref<number | null>(null), appliedSession = ref<number | null>(null), density = ref(997), appliedDensity = ref(997);
const group = ref('acceleration'), rangeStart = ref(0), rangeEnd = ref(60), showRecords = ref(false);
const dirty = computed(() => !!deviceParams.value && (draft.durationS !== deviceParams.value.durationS || draft.autostart !== deviceParams.value.autostart || draft.surfacePa !== deviceParams.value.surfacePa));
const idle = computed(() => connected.value && status.value?.state === 'idle');
const free = computed(() => !busy.value);
const progressPercent = computed(() => progress.value.total ? Math.min(100, progress.value.received / progress.value.total * 100) : 0);
const groups = [
  { key: 'acceleration', label: '三轴加速度', unit: 'g' }, { key: 'gyro', label: '三轴角速度', unit: 'deg/s' },
  { key: 'magnetic', label: '三轴地磁', unit: 'uT' }, { key: 'pressure.pressure_pa', label: '压力', unit: 'Pa' },
  { key: 'pressure.depth_m', label: '深度', unit: 'm' }, { key: 'pressure.temperature_c', label: '水温', unit: '°C' },
  { key: 'voltage', label: '系统电压', unit: 'mV' }, { key: 'diagnostics', label: '记录诊断', unit: 'count' },
];
const currentGroup = computed(() => groups.find(g => g.key === group.value)!);
const chartSeries = computed<Series[]>(() => view.value?.series.filter(s => group.value.includes('.') ? s.key === group.value : s.key.startsWith(group.value + '.')) ?? []);
const validRange = computed(() => Number.isFinite(rangeStart.value) && Number.isFinite(rangeEnd.value) && rangeStart.value >= 0 && rangeEnd.value > rangeStart.value);
const previewRows = computed(() => (view.value?.preview ?? []).filter(row => (session.value === null || row.session === session.value) && row.timeUs / 1e6 >= rangeStart.value && row.timeUs / 1e6 <= rangeEnd.value));
const stateLabel = computed(() => !connected.value ? '未连接' : status.value?.state === 'idle' ? '空闲' : status.value?.state === 'recording/draining' ? '记录 / 排空中' : status.value?.state ?? '状态未知');
const fmtBytes = (value: number) => value >= 1048576 ? `${(value / 1048576).toFixed(2)} MiB` : `${(value / 1024).toFixed(1)} KiB`;
const number = (value: number | null | undefined, digits = 3) => value === null || value === undefined ? '—' : Number.isInteger(value) ? value.toLocaleString('en-US', { useGrouping: false }) : value.toFixed(digits);
const utcText = (value: number | null | undefined) => value === null || value === undefined || !Number.isFinite(value) ? '无 UTC' : new Date(value).toISOString().slice(0, 19) + 'Z（粗略）';
function log(message: string, level = 'info') {
  logs.value.push({ time: new Date().toLocaleTimeString('zh-CN', { hour12: false }), message, level });
  if (logs.value.length > 200) logs.value.shift();
}
function notify(message: string, error = false) { notice.value = message; noticeError.value = error; log(message, error ? 'error' : 'success'); }
async function task(label: string, action: () => Promise<void>) {
  if (busy.value) return;
  busy.value = label;
  try { await action(); }
  catch (error) {
    let message = String(error);
    if (connected.value && ['读取状态', '读取配置', '应用配置', '保存配置', '开始记录', '请求停止', '水面归零', '读取设备时间', '校准 UTC'].includes(label)) {
      try { status.value = await api.status(); }
      catch {
        await api.disconnect().catch(() => {});
        connected.value = false; status.value = undefined; timeStatus.value = undefined; deviceParams.value = undefined;
        message += '；通信会话已关闭，请重新连接。';
      }
    }
    notify(message, true);
  }
  finally { busy.value = ''; }
}
function setParameters(params: Parameters, replace = false) {
  const keepDraft = dirty.value && !replace;
  deviceParams.value = { ...params };
  if (!keepDraft) Object.assign(draft, params);
}
function restoreDraft() { if (deviceParams.value) Object.assign(draft, deviceParams.value); }
async function connect() {
  await task(connected.value ? '断开连接' : '连接与握手', async () => {
    if (connected.value) {
      await api.disconnect(); connected.value = false; status.value = undefined; timeStatus.value = undefined; deviceParams.value = undefined;
      notify('已断开设备；已读取的日志仍保留在工作台。');
    } else {
      const result = await api.connect(port.value.trim(), simulated.value);
      setParameters(result.parameters, true); status.value = result.status; timeStatus.value = result.timeStatus; connectionSimulated.value = result.simulated; connected.value = true;
      notify(result.simulated ? '模拟器已连接；所有设备操作与数据均为演示。' : '设备握手成功，已读取当前状态与参数。');
    }
  });
}
async function scan() {
  await task('扫描串口', async () => { endpoints.value = await api.discover(); if (!port.value && endpoints.value.length) port.value = endpoints.value[0].id; notify(`发现 ${endpoints.value.length} 个串口；也可以手动填写端口。`); });
}
async function refresh() {
  await task('读取状态', async () => { status.value = await api.status(); notify(status.value.state === 'idle' ? '设备已空闲。若刚执行停止，记录已排空；仍请确认错误计数。' : '状态已更新；记录或排空期间不要断电。'); });
}
async function refreshTime() {
  await task('读取设备时间', async () => {
    timeStatus.value = await api.timeStatus();
    notify(timeStatus.value.valid ? '已读取设备 UTC；RTC 使用内部 LSI，仅供粗略标注。' : '设备 UTC 尚未校准；记录将没有 UTC 锚点。');
  });
}
async function syncTime() {
  await task('校准 UTC', async () => {
    timeStatus.value = await api.syncTime();
    notify(connectionSimulated.value ? '模拟 UTC 已校准；仅用于界面流程，不代表硬件 RTC。' : '设备 UTC 已校准并回读确认；LSI RTC 走时会漂移，重启后需重新校准。');
  });
}
async function readParameters() {
  await task('读取配置', async () => { const wasDirty = dirty.value; setParameters(await api.read()); notify(wasDirty ? '已读取设备配置；编辑区保留未应用的修改，可点击“恢复设备值”。' : '已从设备读取配置。'); });
}
async function writeParameters() {
  await task('应用配置', async () => {
    validate(draft); const params = await api.write({ ...draft }); setParameters(params, true);
    notify('配置已应用并回读确认；尚未执行保存时，不保证断电保留。');
  });
}
async function saveParameters() {
  await task('保存配置', async () => {
    if (dirty.value) throw new Error('请先应用编辑区配置，再保存。');
    setParameters(await api.save(), true);
    notify(connectionSimulated.value ? '模拟配置已保存至本次应用会话；关闭页面或应用后不保证保留。' : '设备已确认配置保存并回读校验。');
  });
}
async function control(action: 'start' | 'stop' | 'zero') {
  await task(action === 'start' ? '开始记录' : action === 'stop' ? '请求停止' : '水面归零', async () => {
    const wasDirty = dirty.value; const result = await api.control(action);
    status.value = result.status; setParameters(result.parameters);
    notify(result.message + (action === 'stop' ? ' 请点击“刷新状态”，确认空闲后再断电。' : action === 'zero' && wasDirty ? ' 未应用的编辑内容仍保留。' : ''));
  });
}
function fullRange() {
  const points = chartSeries.value.flatMap(s => s.points);
  let min = Infinity, max = -Infinity;
  for (const point of points) { min = Math.min(min, point.time); max = Math.max(max, point.time); }
  rangeStart.value = Number.isFinite(min) ? Math.max(0, min) : 0;
  rangeEnd.value = Number.isFinite(max) && max > rangeStart.value ? max : rangeStart.value + 1;
}
function acceptView(result: LogView, resetRange = true) {
  view.value = result;
  if (session.value !== null && !result.sessions.includes(session.value)) session.value = result.selectedSession;
  appliedSession.value = session.value;
  if (!chartSeries.value.length) group.value = groups.find(g => result.series.some(s => g.key.includes('.') ? s.key === g.key : s.key.startsWith(g.key + '.')))?.key ?? 'acceleration';
  if (resetRange) fullRange();
}
async function readLog() {
  await task('下载日志', async () => {
    progress.value = { received: 0, total: status.value?.end ?? 0 }; cancelling.value = false;
    try {
      const result = await api.download(value => { progress.value = value; });
      if (cancelling.value) throw new Error('下载已取消');
      session.value = result.selectedSession; density.value = appliedDensity.value = 997;
      datasetSimulated.value = connectionSimulated.value; source.value = connectionSimulated.value ? '模拟实验日志' : `串口 ${port.value.trim()} · 原始日志`;
      acceptView(result); notify(`日志读取完成，${result.recordCount.toLocaleString()} 条有效记录；请保存原始文件。`);
    } catch (error) {
      await api.disconnect().catch(() => {});
      connected.value = false; status.value = undefined; timeStatus.value = undefined; deviceParams.value = undefined;
      throw new Error(`${String(error)}；下载链路已关闭，请等待一秒后重新连接。已加载的数据未改变。`);
    } finally { cancelling.value = false; }
  });
}
async function cancelDownload() {
  cancelling.value = true;
  try { await api.cancel(); connected.value = false; status.value = undefined; timeStatus.value = undefined; deviceParams.value = undefined; log('已取消下载并关闭链路；请等待一秒后重新连接。', 'warning'); }
  catch (error) { notify(String(error), true); cancelling.value = false; }
}
async function openLog(event: Event) {
  const input = event.target as HTMLInputElement; const file = input.files?.[0]; input.value = ''; if (!file) return;
  await task('解析本地日志', async () => {
    if (file.size > MAX_LOG_BYTES) throw new Error('原始日志不得超过 32 MiB');
    const result = await api.load(new Uint8Array(await file.arrayBuffer()));
    session.value = result.selectedSession; density.value = appliedDensity.value = 997;
    source.value = file.name; datasetSimulated.value = false; acceptView(result);
    notify(`已打开 ${file.name}，CRC 有效页 ${result.validPages}，拒绝页 ${result.rejectedPages}。`);
  });
}
async function updateView() {
  await task('更新日志视图', async () => {
    const result = await api.view(density.value, session.value); appliedDensity.value = density.value; acceptView(result); notify('会话与水密度已应用；原始文件未改变。');
  });
}
async function exportCsv() {
  await task('导出 CSV', async () => {
    if (density.value !== appliedDensity.value || session.value !== appliedSession.value) throw new Error('请先应用会话与水密度，使图表与 CSV 使用相同的换算条件。');
    const saved = await api.exportCsv(appliedDensity.value, appliedSession.value);
    if (saved) notify('CSV 已导出当前所选会话的全部有效记录，不受图表时间范围或降采样影响。');
  });
}
async function saveRaw() { await task('保存原始文件', async () => { if (await api.saveRaw()) notify('原始二进制日志已保存。'); }); }
function toggleTheme() {
  dark.value = !dark.value;
  try { localStorage.setItem('zjc-theme', dark.value ? 'dark' : 'light'); } catch {}
}
onMounted(() => {
  try { const theme = localStorage.getItem('zjc-theme'); dark.value = theme ? theme === 'dark' : window.matchMedia('(prefers-color-scheme: dark)').matches; } catch {}
  log(desktop ? '桌面工作台就绪；连接后先检查状态和配置。' : '浏览器演示：仅模拟器可用，真实串口和原始日志解析需桌面应用。');
});
onUnmounted(() => { void api.disconnect().catch(() => {}); });
</script>

<template>
  <div class="app" :class="{dark}">
    <header class="titlebar"><div class="brand-icon"><Waves :size="21"/></div><strong>ZJC 水下记录仪</strong><span class="version">v0.1</span><span class="title-caption">实验数据与设备配置工作台</span><span class="environment">{{desktop?'DESKTOP':'浏览器 · 模拟演示'}}</span><button title="使用说明" aria-label="使用说明" @click="showHelp=true"><CircleHelp :size="19"/></button><button :title="dark?'使用浅色主题':'使用深色主题'" aria-label="切换明暗主题" @click="toggleTheme"><Sun v-if="dark" :size="19"/><Moon v-else :size="19"/></button></header>
    <nav class="topnav"><div class="tabs"><button :class="{active:tab==='data'}" @click="tab='data'"><Activity :size="17"/>数据读取</button><button :class="{active:tab==='parameters'}" @click="tab='parameters'"><SlidersHorizontal :size="17"/>参数配置</button></div><span class="nav-note">本地运行 · 原始数据保留 · 不自动擦除</span></nav>
    <div class="body">
      <main class="main">
        <div class="page-heading"><div><div class="eyebrow">UNDERWATER RECORDER</div><h1>{{tab==='data'?'每一次下落，都有迹可循。':'让下一次实验，按计划开始。'}}</h1><p>{{tab==='data'?'下载与回看实验记录，用曲线观察，用 CSV 继续分析。':'空闲时调整设备行为，应用、确认，再保存。'}}</p></div><span class="outlined-badge"><Cpu :size="14"/>STM32 · UWPG v1</span></div>
        <div v-if="notice" class="notice" :class="{error:noticeError}" role="status"><AlertTriangle v-if="noticeError" :size="18"/><CheckCircle2 v-else :size="18"/><span>{{notice}}</span><button aria-label="关闭提示" @click="notice=''"><X :size="16"/></button></div>
        <div class="device-strip"><div class="device-icon"><Cpu :size="23"/></div><div><strong>{{connected?(connectionSimulated?'ZJC 模拟记录仪':'ZJC 水下记录仪'):'设备尚未连接'}}</strong><span>{{connected?(connectionSimulated?'演示环境 · 不发送硬件命令':port+' · USART1 / 115200 8N1'):'可连接设备读取日志，也可离线打开已有文件'}}</span></div><span class="connection-pill" :class="{online:connected}"><span class="tiny-dot"></span>{{stateLabel}}</span></div>
        <template v-if="tab==='data'">
          <section class="card data-actions"><div class="section-title"><HardDrive :size="19"/><strong>实验日志</strong><span v-if="view" class="subtle-tag">{{datasetSimulated?'SIMULATED':'UWPG'}}</span></div><p class="description">{{source || '尚未加载日志。设备空闲时可读取 Flash 中全部记录，或打开本地 .bin 文件。'}}</p><div class="button-row"><button class="soft-button" :disabled="!idle||!free" @click="readLog"><Download :size="16"/>读取设备日志</button><button class="secondary" :disabled="!desktop||!free" :title="desktop?'打开原始 Flash 日志':'浏览器不支持原始日志解析，请使用桌面应用'" @click="fileInput?.click()"><FolderOpen :size="16"/>打开本地日志</button><button class="secondary" :disabled="!view||!desktop||!free" title="保存未修改的原始二进制日志" @click="saveRaw"><Save :size="16"/>保存原始文件</button><button class="secondary" :disabled="!view||!free" @click="exportCsv"><FileDown :size="16"/>导出 CSV</button></div><input ref="fileInput" type="file" accept=".bin,application/octet-stream" hidden @change="openLog"><p v-if="!desktop" class="footnote">浏览器只演示模拟数据；原始文件打开 / 保存和真实串口需在桌面应用使用。</p>
            <div v-if="busy==='下载日志'" class="download-progress"><div><strong>{{cancelling?'正在取消并关闭链路…':'正在分块下载…'}}</strong><span>{{fmtBytes(progress.received)}} / {{fmtBytes(progress.total)}} · {{progressPercent.toFixed(0)}}%</span></div><progress :value="progress.received" :max="progress.total||1"></progress><div><span>115200 波特率下，20 MiB 约需 30 分钟；取消后请等待一秒再重新连接。</span><button :disabled="cancelling" class="text-button" @click="cancelDownload">取消下载</button></div></div>
          </section>
          <div class="metrics"><div class="metric"><span class="metric-label">有效记录</span><div class="metric-value">{{view?.recordCount.toLocaleString()??'—'}}<small>条</small></div><p class="metric-note">当前所选会话 · 不含绘图降采样</p></div><div class="metric"><span class="metric-label">记录会话</span><div class="metric-value">{{view?.sessions.length??'—'}}<small>轮</small></div><p class="metric-note">每轮时间单独从 start 起算</p></div><div class="metric"><span class="metric-label">CRC 有效页</span><div class="metric-value">{{view?.validPages.toLocaleString()??'—'}}<small>页</small></div><p class="metric-note">原始数据按 256 字节校验</p></div><div class="metric" :class="{attention:!!view?.rejectedPages}"><span class="metric-label">拒绝页</span><div class="metric-value">{{view?.rejectedPages.toLocaleString()??'—'}}<small>页</small></div><p class="metric-note">损坏 / 不完整页不进入 CSV</p></div></div>
          <div v-if="view" class="view-controls"><label>会话<select v-model="session" :disabled="!free"><option v-if="!view.sessions.length" :value="null">没有记录会话</option><option v-for="id in view.sessions" :key="id" :value="id">会话 {{id}}</option></select></label><label>水密度 / kg·m⁻³<input type="number" v-model.number="density" min="1" max="2000" step="0.1" :disabled="!free"></label><button class="soft-button" :disabled="!free" @click="updateView"><Check :size="15"/>应用视图</button><span>曲线显示会话 {{view.selectedSession??'—'}}<br>水密度已应用 {{appliedDensity}} kg/m³<br>UTC 锚点 {{utcText(view.utcStartMs)}}</span></div>
          <div v-if="view?.warnings.length" class="warnings"><div class="warning-title"><AlertTriangle :size="17"/><strong>数据质量与时间说明</strong></div><ul><li v-for="warning in view.warnings" :key="warning">{{warning}}</li></ul></div>
          <div class="chart-filters"><label>信号<select v-model="group" @change="fullRange"><option v-for="g in groups" :key="g.key" :value="g.key">{{g.label}} / {{g.unit}}</option></select></label><label>开始 / s<input type="number" v-model.number="rangeStart" min="0" step="0.1"></label><label>结束 / s<input type="number" v-model.number="rangeEnd" min="0" step="0.1"></label><button class="text-button" :disabled="!view" @click="fullRange">完整范围</button></div>
          <p v-if="!validRange" class="field-error">时间范围须为有限数值，且结束时间大于非负的开始时间。</p>
          <SignalChart :series="chartSeries" :title="currentGroup.label" :from="validRange?rangeStart:0" :to="validRange?rangeEnd:1" :dark="dark" :simulated="datasetSimulated" :session="view?.selectedSession??null" :utc-start-ms="view?.utcStartMs??null"/>
          <section v-if="view" class="card raw-preview"><div class="card-heading"><div class="section-title"><Terminal :size="17"/><strong>原始记录预览</strong><span class="subtle-tag">{{view.preview.length}} 条预览上限</span></div><button class="text-button" @click="showRecords=!showRecords">{{showRecords?'收起':'展开'}}<ChevronRight :size="16" :class="{rotated:showRecords}"/></button></div><div v-if="showRecords" class="raw-table"><p class="footnote">预览按会话与时间范围筛选，仅展示后端提供的有限条目；完整记录请导出 CSV。flags 保留估计时间和数据质量标志。</p><table><thead><tr><th>会话</th><th>类型</th><th>time_us</th><th>UTC</th><th>flags</th><th>X / 压力 Pa</th><th>Y / 水温 °C</th><th>Z / 深度 m</th><th>单位</th></tr></thead><tbody><tr v-for="(row,i) in previewRows" :key="i"><td>{{row.session}}</td><td>{{row.kind}}</td><td>{{row.timeUs}}</td><td>{{utcText(row.utcMs)}}</td><td>{{row.flags}}</td><td>{{number(row.kind==='pressure'?row.pressurePa:row.x)}}</td><td>{{number(row.kind==='pressure'?row.temperatureC:row.y)}}</td><td>{{number(row.kind==='pressure'?row.depthM:row.z)}}</td><td>{{row.units??'见表头'}}</td></tr><tr v-if="!previewRows.length"><td colspan="9">当前预览内没有符合筛选的条目；不代表完整日志没有数据。</td></tr></tbody></table></div></section>
          <div class="workspace-note">传感器原生坐标 · 时间为相对会话起点的估计值 · UTC 仅在已校准会话中粗略标注</div>
        </template>
        <template v-else>
          <section class="card parameter-card"><div class="card-heading"><div class="section-title"><SlidersHorizontal :size="19"/><strong>记录行为</strong><span class="subtle-tag" :class="{changed:dirty}">{{dirty?'待应用修改':deviceParams?'与设备值一致':'未读取设备'}}</span></div><button class="text-button" :disabled="!deviceParams||!free" @click="restoreDraft">恢复设备值</button></div><fieldset :disabled="!idle||!free"><div class="param-grid"><label><span>单轮记录时长 <small>1–600 秒 · 整数</small></span><div class="input-unit"><input type="number" v-model.number="draft.durationS" min="1" max="600" step="1"><span>s</span></div><p>到达时限后停止接收新样本，提交并校验队列中的记录。</p></label><label><span>水面压力基准 <small>30000–200000 Pa · 整数</small></span><div class="input-unit"><input type="number" v-model.number="draft.surfacePa" min="30000" max="200000" step="1"><span>Pa</span></div><p>新会话保存此基准；已有日志的深度仍使用各自元数据。</p></label><label class="toggle-field"><span>上电自动记录 <small>请先检查设备状态</small></span><div class="toggle-row"><input type="checkbox" v-model="draft.autostart"><strong>{{draft.autostart?'已启用':'未启用'}}</strong></div><p>保存后，设备下次上电按此设置工作；不会自动擦除历史日志。</p></label></div></fieldset><div class="parameter-state"><Save :size="16"/><span>{{!deviceParams?'连接设备后读取当前配置。':deviceParams.persisted?(connectionSimulated?'模拟已保存，仅本次应用会话内保留。':'当前设备配置已保存。'):'当前设备配置尚未保存；断电后可能恢复上次保存值。'}}</span></div><p class="config-storage-note">配置使用最后 4 KiB 的 16 页循环存储；回收擦除时断电可能丢失配置，但不会触及实验日志。请在稳定供电下保存。</p><div class="param-footer"><span>修改仅在空闲时允许 · 应用后回读确认</span><button class="text-button" :disabled="!connected||!free" @click="readParameters"><RefreshCw :size="15"/>读取配置</button><button class="soft-button" :disabled="!idle||!free||!dirty" @click="writeParameters"><Check :size="15"/>应用配置</button><button class="secondary" :disabled="!idle||!free||dirty||!deviceParams||deviceParams.persisted" @click="saveParameters"><Save :size="15"/>保存到设备</button></div></section>
          <section class="card zero-card"><div class="section-title"><Waves :size="19"/><strong>水面归零</strong></div><p class="description">将设备置于水面并等待压力读数稳定，使用当前压力作为后续会话的水面基准。归零不会自动保存；需要断电保留时，再执行“保存到设备”。</p><button class="secondary" :disabled="!idle||!free" @click="control('zero')"><Waves :size="16"/>使用当前压力归零</button><p v-if="dirty" class="footnote">编辑区有待应用修改，归零后不会覆盖这些修改；“恢复设备值”可同步新的基准。</p></section>
          <section class="card acquisition-card"><div class="section-title"><Activity :size="19"/><strong>本版保持固定的采样设置</strong></div><dl><div><dt>BMI088 加速度</dt><dd>1600 Hz · ±24 g</dd></div><div><dt>BMI088 角速度</dt><dd>1000 Hz · ±2000 deg/s</dd></div><div><dt>LIS2MDL 地磁</dt><dd>100 Hz · 原生坐标</dd></div><div><dt>MS5837 压力</dt><dd>目标 50 Hz · OSR4096</dd></div></dl><p class="footnote">不开放量程与采样率修改，避免日志元数据和解码比例不一致。上位机不承担实时采集控制。</p></section>
        </template>
      </main>
      <aside class="sidebar">
        <section class="card"><div class="card-heading"><div class="section-title"><Settings2 :size="18"/><strong>设备连接</strong></div><span class="subtle-tag">USART1</span></div><div class="connection-body"><div class="transport-grid"><button :class="{selected:!simulated}" :disabled="connected||!free||!desktop" @click="simulated=false"><Cable :size="18"/>USB 转串口</button><button :class="{selected:simulated}" :disabled="connected||!free" @click="simulated=true"><Cpu :size="18"/>模拟记录仪</button></div><template v-if="!simulated"><label class="field-heading" for="port">端口 · 可手动输入</label><div class="endpoint-row"><input id="port" v-model="port" list="serial-ports" placeholder="例如 COM5" :disabled="connected||!free"><datalist id="serial-ports"><option v-for="endpoint in endpoints" :key="endpoint.id" :value="endpoint.id">{{endpoint.name}}</option></datalist><button class="refresh" :disabled="connected||!free||!desktop" title="扫描串口" aria-label="扫描串口" @click="scan"><RefreshCw :size="17" :class="{spinning:busy==='扫描串口'}"/></button></div><div class="serial-info"><span>115200 baud</span><span>8 数据位 · 无校验 · 1 停止位</span></div></template><p class="connection-help">{{simulated?'无硬件演示。模拟日志、保存结果与设备状态不代表真实实验。':'使用 3.3 V 逻辑串口，TX/RX 交叉并共地。连接时确认 UWREC 协议，不自动开始记录。'}}</p><button class="connect-button" :disabled="!free||(!connected&&!simulated&&!port.trim())" @click="connect"><Unplug v-if="connected" :size="17"/><Cable v-else :size="17"/>{{busy==='连接与握手'?'正在握手…':connected?'断开设备':simulated?'连接模拟器':'连接设备'}}</button></div></section>
        <section class="card session-card"><div class="section-title"><Cpu :size="18"/><strong>设备状态</strong><button class="icon-button" :disabled="!connected||!free" title="刷新状态" aria-label="刷新状态" @click="refresh"><RefreshCw :size="15"/></button></div><dl><div><dt>当前状态</dt><dd>{{stateLabel}}</dd></div><div><dt>会话编号</dt><dd>{{status?.session??'—'}}</dd></div><div><dt>系统电压</dt><dd>{{status?(status.supplyMv/1000).toFixed(3)+' V':'—'}}</dd></div><div><dt>日志末地址</dt><dd>{{status?fmtBytes(status.end):'—'}}</dd></div><div><dt>已提交 / 队列</dt><dd>{{status?status.committed.toLocaleString()+' / '+status.queued:'—'}}</dd></div><div><dt>丢弃 / FIFO 丢失 / I/O</dt><dd>{{status?status.dropped+' / '+status.fifoLoss+' / '+status.ioErrors:'—'}}</dd></div><div><dt>设备 UTC</dt><dd>{{utcText(timeStatus?.utcMs)}}</dd></div><div><dt>存储错误码</dt><dd>{{status?.error??'—'}}</dd></div></dl><div class="time-actions"><button class="secondary" :disabled="!connected||!free" @click="refreshTime"><RefreshCw :size="14"/>读取时间</button><button class="soft-button" :disabled="!idle||!free" @click="syncTime"><Check :size="14"/>校准 UTC</button></div><p class="footnote">仅在你点击时用电脑系统时间校准；RTC 使用内部 LSI，会随温度漂移，重启后未重新校准即无效。记录时间轴仍是会话相对时间。</p><p class="footnote">状态为上次手动读取的快照。停止后请刷新，等待空闲；不要在排空时断电。</p></section>
        <section class="card logs-card"><div class="card-heading"><div class="section-title"><Terminal :size="17"/><strong>操作日志</strong><span class="subtle-tag">{{logs.length}}</span></div><button title="导出操作日志" aria-label="导出操作日志" @click="downloadText('zjc-workbench.log',logs.map(l=>l.time+' ['+l.level+'] '+l.message).join('\n'))"><Download :size="16"/></button></div><div class="log-content"><div v-for="(entry,i) in [...logs].reverse()" :key="logs.length-i" class="log-entry" :class="entry.level"><time>{{entry.time}}</time><p>{{entry.message}}</p></div></div></section>
        <div class="sidebar-bottom"><HardDrive :size="12"/>数据在本地处理 · 无自动上传</div>
      </aside>
    </div>
    <footer class="bottom-bar"><div class="status"><span class="tiny-dot" :class="{green:connected}"></span>{{busy?busy+'…':connected?stateLabel:'离线工作台'}}<span class="footer-divider"></span><span>{{connected&&connectionSimulated?'模拟环境':desktop?'本地桌面应用':'浏览器演示'}}</span></div><div class="bottom-actions"><span class="stop-reminder">先停止并确认空闲，再贴磁铁断电</span><button class="secondary" :disabled="!connected||!free||status?.state==='idle'" @click="control('stop')"><Square :size="16"/>停止记录</button><button class="primary" :disabled="!idle||!free" @click="control('start')"><Play :size="18"/>开始记录</button></div></footer>
    <div v-if="showHelp" class="modal-overlay" @click.self="showHelp=false"><section class="card modal" role="dialog" aria-modal="true" aria-labelledby="help-title"><button class="close" aria-label="关闭说明" @click="showHelp=false"><X :size="20"/></button><Waves :size="30"/><h2 id="help-title">从一次可靠的记录开始。</h2><p>连接后先检查设备状态与参数。水面静置并归零，再开始实验；停止后刷新状态，确认空闲和错误计数后再断电。</p><p>设备日志与本地日志共用解码流程。CSV 保留所选会话的全部有效记录；曲线只用于查看，最多显示每通道 2,000 点。不同单位使用不同图表。</p><p>“应用配置”改变设备当前行为；“保存到设备”才请求断电保留。模拟器仅在本次应用会话中保存，不代表真实 Flash 验证。浏览器不提供原始日志解析和硬件连接。</p><p>时间戳相对于每轮 start，不是入水时刻；校准 UTC 只提供会话起点的粗略锚点。RTC 使用内部 LSI，会随时间漂移，重启后未重新校准即无效；无有效锚点时日志不显示 UTC。原生轴、估计时间标志及数据质量警告应保留。</p><button class="primary" @click="showHelp=false">知道了<ChevronRight :size="16"/></button></section></div>
  </div>
</template>
