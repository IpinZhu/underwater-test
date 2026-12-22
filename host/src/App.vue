<script setup lang="ts">
import { computed, onMounted, onUnmounted, reactive, ref, watch } from 'vue';
import { Activity, Cable, Check, ChevronDown, ChevronRight, CircleHelp, Cpu, Download, FileDown, FolderOpen, HardDrive, Moon, Play, RefreshCw, Save, Settings2, SlidersHorizontal, Square, Sun, Terminal, Trash2, Unplug, Waves, X, AlertTriangle, CheckCircle2 } from 'lucide-vue-next';
import SignalChart from './SignalChart.vue';
import HelpTip from './HelpTip.vue';
import AnalysisPanel from './AnalysisPanel.vue';
import { createStatusPoller } from './status-poller';
import { api, desktop, downloadText, LOG_CAPACITY_BYTES, MAX_LOG_BYTES, validate, type DeviceSession, type DeviceStatus, type Endpoint, type LogView, type Parameters, type Progress, type Series, type SessionList, type TimeStatus } from './api';
import { useRunLog } from './useRunLog';

const tab = ref<'data' | 'parameters' | 'analysis'>('data');
const dark = ref(false), connected = ref(false);
const port = ref(''), endpoints = ref<Endpoint[]>([]), portMenuOpen = ref(false), portPickerRef = ref<HTMLElement>(), busy = ref(''), cancelling = ref(false);
function portPriority(id: string): number {
  if (/ttyUSB|ttyACM|cu\.usb|cu\.wch|cu\.SLAB|COM\d+/i.test(id)) return 0;
  if (/usb|serial|uart/i.test(id)) return 1;
  return 2;
}
const sortedEndpoints = computed(() =>
  [...endpoints.value].sort((a, b) => portPriority(a.id) - portPriority(b.id) || a.id.localeCompare(b.id, undefined, { numeric: true })),
);
function selectPort(id: string) {
  port.value = id;
  portMenuOpen.value = false;
}
async function togglePortMenu() {
  if (connected.value || !free.value || !desktop) return;
  portMenuOpen.value = !portMenuOpen.value;
  if (portMenuOpen.value && endpoints.value.length === 0) {
    try {
      endpoints.value = await api.discover();
    } catch {}
  }
}
function handleDocumentPointerDown(event: PointerEvent) {
  if (portMenuOpen.value && portPickerRef.value && !portPickerRef.value.contains(event.target as Node)) {
    portMenuOpen.value = false;
  }
}
const status = ref<DeviceStatus>(), timeStatus = ref<TimeStatus>(), view = ref<LogView>(), progress = ref<Progress>({ received: 0, total: 0 });
const deviceSessions = ref<DeviceSession[]>([]), sessionsTruncated = ref(false), selectedDownloadIds = ref<number[]>([]), showClearConfirm = ref(false);
const deviceParams = ref<Parameters>();
const datasetVersion = ref(0);
const draft = reactive<Parameters>({ durationS: 600, autostart: false, surfacePa: 101325, persisted: false });
const fileInput = ref<HTMLInputElement>();
const { logs, log, logPath, storageError, openLogFolder } = useRunLog();
const notice = ref(''), noticeError = ref(false), showHelp = ref(false);
const lastStatusAt = ref(0);
let disposed = false;
function clearConnectionState() {
  connected.value = false; status.value = undefined; timeStatus.value = undefined; deviceParams.value = undefined;
  deviceSessions.value = []; sessionsTruncated.value = false; selectedDownloadIds.value = []; showClearConfirm.value = false;
}
function applyDeviceSessions(list: SessionList, preserveSelection = false) {
  deviceSessions.value = list.sessions;
  sessionsTruncated.value = list.truncated;
  const allIds = list.sessions.map(item => item.id);
  if (preserveSelection) {
    const kept = selectedDownloadIds.value.filter(id => allIds.includes(id));
    selectedDownloadIds.value = kept.length ? kept : allIds;
  } else {
    selectedDownloadIds.value = allIds;
  }
}
const statusPoller = createStatusPoller({
  ready: () => connected.value && !busy.value && !disposed,
  async refresh() {
    const prevEnd = status.value?.end, prevState = status.value?.state;
    const nextStatus = await api.status();
    const nextTime = await api.timeStatus();
    const nextParams = deviceParams.value ? null : await api.read();
    let nextSessions: SessionList | null = null;
    if (nextStatus.state === 'idle' && (nextStatus.end !== prevEnd || prevState !== 'idle')) {
      nextSessions = await api.sessions();
    }
    if (disposed || !connected.value) return;
    status.value = nextStatus; timeStatus.value = nextTime; lastStatusAt.value = Date.now();
    if (nextParams) setParameters(nextParams, true);
    if (nextSessions) applyDeviceSessions(nextSessions, nextStatus.end === prevEnd);
  },
  async onError(error) {
    if (disposed) return;
    await api.disconnect().catch(() => {});
    if (disposed) return;
    clearConnectionState();
    notify(`自动刷新失败，通信已断开，请重新连接。${String(error)}`, true);
  },
});
watch(connected, active => {
  if (active) statusPoller.start();
  else { statusPoller.stop(); lastStatusAt.value = 0; }
});
const source = ref(''), lastSavedPath = ref(''), session = ref<number | null>(null), appliedSession = ref<number | null>(null), density = ref(997), appliedDensity = ref(997);
const group = ref('acceleration'), rangeStart = ref(0), rangeEnd = ref(60), showRecords = ref(false);
const dirty = computed(() => !!deviceParams.value && (draft.durationS !== deviceParams.value.durationS || draft.autostart !== deviceParams.value.autostart || draft.surfacePa !== deviceParams.value.surfacePa));
const idle = computed(() => connected.value && status.value?.state === 'idle');
const free = computed(() => !busy.value);
const progressPercent = computed(() => progress.value.total ? Math.min(100, progress.value.received / progress.value.total * 100) : 0);
const allSessionsSelected = computed(() => deviceSessions.value.length > 0 && selectedDownloadIds.value.length === deviceSessions.value.length);
const selectedDownloadBytes = computed(() => deviceSessions.value.filter(item => selectedDownloadIds.value.includes(item.id)).reduce((sum, item) => sum + (item.end - item.start), 0));
const canDownload = computed(() => idle.value && free.value && (status.value?.end ?? 0) > 0 && (deviceSessions.value.length === 0 || selectedDownloadIds.value.length > 0));
const canClearDevice = computed(() => idle.value && free.value && (status.value?.end ?? 0) > 0);
const downloadButtonLabel = computed(() => deviceSessions.value.length > 0 && !allSessionsSelected.value && selectedDownloadIds.value.length > 0 ? `下载所选（${selectedDownloadIds.value.length} 组）` : '读取设备日志');
const flashUsage = computed(() => connected.value && status.value ? {
  used: status.value.end,
  remaining: LOG_CAPACITY_BYTES - status.value.end,
  percent: status.value.end / LOG_CAPACITY_BYTES * 100,
} : null);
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
function notify(message: string, error = false) { notice.value = message; noticeError.value = error; log(message, error ? 'error' : 'success'); }
async function task(label: string, action: () => Promise<void>) {
  if (busy.value) return;
  busy.value = label;
  try { await statusPoller.waitUntilIdle(); await action(); }
  catch (error) {
    let message = String(error);
    if (connected.value && ['读取状态', '刷新会话列表', '读取配置', '应用配置', '保存配置', '开始记录', '请求停止', '水面归零', '读取设备时间', '校准 UTC', '清空设备数据'].includes(label)) {
      try { status.value = await api.status(); }
      catch {
        await api.disconnect().catch(() => {});
        clearConnectionState();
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
  portMenuOpen.value = false;
  const disconnecting = connected.value;
  await task(connected.value ? '断开连接' : '连接设备', async () => {
    if (disconnecting) {
      await api.disconnect(); clearConnectionState();
      notify('已断开设备；已读取的日志仍保留在工作台。');
    } else {
      await api.connect(port.value.trim());
      connected.value = true;
      notify('串口已打开（460800 8N1），正在读取设备状态与参数。');
    }
  });
  if (!disconnecting && connected.value) statusPoller.trigger();
}
async function scan() {
  await task('扫描串口', async () => {
    endpoints.value = await api.discover();
    if (!port.value && sortedEndpoints.value.length) port.value = sortedEndpoints.value[0].id;
    notify(`发现 ${endpoints.value.length} 个串口；可点击输入框右侧下拉箭头选择，或手动填写端口。`);
  });
}
async function refresh() {
  await task('读取状态', async () => {
    status.value = await api.status(); timeStatus.value = await api.timeStatus(); lastStatusAt.value = Date.now();
    if (status.value.state === 'idle') applyDeviceSessions(await api.sessions(), true);
    notify(status.value.state === 'idle' ? '设备已空闲。若刚执行停止，记录已排空；仍请确认错误计数。' : '状态已更新；记录或排空期间不要断电。');
  });
}
async function refreshSessions() {
  await task('刷新会话列表', async () => {
    const list = await api.sessions();
    applyDeviceSessions(list, true);
    notify(list.sessions.length ? `已刷新设备数据列表，共 ${list.sessions.length} 组。` : '设备中暂无已索引的实验数据。');
  });
}
function toggleAllSessions() {
  selectedDownloadIds.value = allSessionsSelected.value ? [] : deviceSessions.value.map(item => item.id);
}
function selectOnlySession(id: number) {
  selectedDownloadIds.value = [id];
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
    notify('设备 UTC 已校准并回读确认；LSI RTC 走时会漂移，重启后需重新校准。');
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
    notify('设备已确认配置保存并回读校验。');
  });
}
async function control(action: 'start' | 'stop' | 'zero') {
  await task(action === 'start' ? '开始记录' : action === 'stop' ? '请求停止' : '水面归零', async () => {
    const result = await api.control(action);
    status.value = result.status; lastStatusAt.value = Date.now(); setParameters(result.parameters);
    if (action === 'zero') {
      draft.surfacePa = result.parameters.surfacePa;
      notify(`水面归零成功，已回读并填入 ${result.parameters.surfacePa} Pa。${result.parameters.persisted ? '当前设备配置已保存。' : '归零不会自动写入 Flash，请点击“保存到设备”以便断电保留。'}${dirty.value ? '其他待应用修改仍保留，请先应用配置再保存。' : ''}`);
    } else {
      notify(result.message + (action === 'stop' ? ' 等待状态自动更新，确认空闲后再断电。' : ''));
    }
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
    const selective = deviceSessions.value.length > 0 && !allSessionsSelected.value;
    const targetIds = selective ? [...selectedDownloadIds.value].sort((a, b) => a - b) : null;
    progress.value = { received: 0, total: selective ? selectedDownloadBytes.value : (status.value?.end ?? 0) }; cancelling.value = false;
    try {
      const { view: loadedView, savedPath, saveWarning } = await api.download(value => { progress.value = value; }, targetIds);
      if (cancelling.value) throw new Error('下载已取消');
      session.value = loadedView.selectedSession; density.value = appliedDensity.value = 997;
      const scope = targetIds ? `会话 ${targetIds.join(', ')}` : '全部原始日志';
      source.value = `串口 ${port.value.trim()} · ${scope}`;
      lastSavedPath.value = savedPath ?? '';
      datasetVersion.value++; acceptView(loadedView);
      if (savedPath) {
        notify(`日志读取完成（${scope}），${loadedView.recordCount.toLocaleString()} 条有效记录，已自动保存至 ${savedPath}。`);
      } else if (saveWarning) {
        notify(`日志已读取（${scope}，${loadedView.recordCount.toLocaleString()} 条），但自动保存到本地失败（${saveWarning}）；请手动点击“保存原始文件”。`, true);
      } else {
        notify(`日志读取完成（${scope}），${loadedView.recordCount.toLocaleString()} 条有效记录。`);
      }
    } catch (error) {
      await api.disconnect().catch(() => {});
      clearConnectionState();
      throw new Error(`${String(error)}；下载链路已关闭，请等待一秒后重新连接。已加载的数据未改变。`);
    } finally { cancelling.value = false; }
  });
}
async function openDownloadFolder() {
  try { await api.openDownloadFolder(); }
  catch (error) { notify(`打开下载目录失败：${String(error)}`, true); }
}
async function clearDeviceLogs() {
  showClearConfirm.value = false;
  await task('清空设备数据', async () => {
    progress.value = { received: 0, total: status.value?.end ?? 0 };
    const nextStatus = await api.clearLogs(value => { progress.value = value; });
    status.value = nextStatus; lastStatusAt.value = Date.now();
    applyDeviceSessions({ sessions: [], truncated: false });
    notify('设备 Flash 实验数据已清空（已保留保存的配置）；工作台当前已打开的数据未受影响。');
  });
}
async function cancelDownload() {
  cancelling.value = true;
  try { await api.cancel(); clearConnectionState(); log('已取消下载并关闭链路；请等待一秒后重新连接。', 'warning'); }
  catch (error) { notify(String(error), true); cancelling.value = false; }
}
async function openLog(event: Event) {
  const input = event.target as HTMLInputElement; const file = input.files?.[0]; input.value = ''; if (!file) return;
  await task('解析本地日志', async () => {
    if (file.size > MAX_LOG_BYTES) throw new Error('原始日志不得超过 32 MiB');
    const result = await api.load(new Uint8Array(await file.arrayBuffer()));
    session.value = result.selectedSession; density.value = appliedDensity.value = 997;
    source.value = file.name; lastSavedPath.value = ''; datasetVersion.value++; acceptView(result);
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
  document.addEventListener('pointerdown', handleDocumentPointerDown);
  if (desktop) {
    void api.discover().then(list => {
      endpoints.value = list;
      if (!port.value && sortedEndpoints.value.length) port.value = sortedEndpoints.value[0].id;
    }).catch(() => {});
  }
  log(desktop ? '桌面工作台就绪；通过 USB 转串口连接后先检查状态和配置。' : '请启动 Tauri 桌面应用以连接 USB 转串口并解析原始日志。');
});
onUnmounted(() => { disposed = true; document.removeEventListener('pointerdown', handleDocumentPointerDown); statusPoller.stop(); void api.disconnect().catch(() => {}); });
</script>

<template>
  <div class="app" :class="{dark}">
    <nav class="topnav">
      <div class="tabs"><button :class="{active:tab==='data'}" @click="tab='data'"><Activity :size="17"/>数据读取</button><button :class="{active:tab==='parameters'}" @click="tab='parameters'"><SlidersHorizontal :size="17"/>参数配置</button><button :class="{active:tab==='analysis'}" @click="tab='analysis'"><Activity :size="17"/>数据分析</button></div>
      <div class="nav-tools">
        <span class="nav-note">本地运行 · 原始数据保留 · 不自动擦除</span>
        <span class="environment" :title="desktop?'本地桌面应用':'仅桌面端支持 USB 转串口与原始日志'"><span class="environment-full">{{desktop?'DESKTOP':'仅限桌面端'}}</span><span class="environment-compact">{{desktop?'桌面':'网页'}}</span></span>
        <button title="使用说明" aria-label="使用说明" @click="showHelp=true"><CircleHelp :size="19"/></button>
        <button :title="dark?'使用浅色主题':'使用深色主题'" aria-label="切换明暗主题" @click="toggleTheme"><Sun v-if="dark" :size="19"/><Moon v-else :size="19"/></button>
      </div>
    </nav>
    <div class="body">
      <main class="main">
        <div class="page-heading"><div><div class="eyebrow">UNDERWATER RECORDER</div><p>{{tab==='data'?'下载与回看实验记录，用曲线观察，用 CSV 继续分析。':tab==='parameters'?'空闲时调整设备行为，应用、确认，再保存。':'完整采样记录 · 地磁校准 · 姿态融合与结果导出'}}</p></div><span class="outlined-badge"><Cpu :size="14"/>STM32 · UWPG v1</span></div>
        <div v-if="notice" class="notice" :class="{error:noticeError}" role="status"><AlertTriangle v-if="noticeError" :size="18"/><CheckCircle2 v-else :size="18"/><span>{{notice}}</span><button aria-label="关闭提示" @click="notice=''"><X :size="16"/></button></div>
        <div class="device-strip"><div class="device-icon"><Cpu :size="23"/></div><div><strong>{{connected?'ZJC 水下记录仪':'设备尚未连接'}}</strong><span>{{connected?port+' · USART1 / 460800 8N1':'可连接设备读取日志，也可离线打开已有文件'}}</span></div><span class="connection-pill" :class="{online:connected}"><span class="tiny-dot"></span>{{stateLabel}}</span></div>
        <template v-if="tab==='data'">
          <section class="card data-actions"><div class="section-title"><HardDrive :size="19"/><strong>实验日志</strong><span v-if="view" class="subtle-tag">UWPG</span></div><p class="description">{{source || '尚未加载日志。设备空闲时可按组选择性读取或读取全部记录，也可打开本地 .bin 文件。'}}</p>
            <div v-if="connected" class="session-picker">
              <div class="session-picker-head">
                <strong>设备数据组（{{deviceSessions.length ? `已选 ${selectedDownloadIds.length} / ${deviceSessions.length} 组 · ${fmtBytes(selectedDownloadBytes)}` : '暂无已索引会话'}}）</strong>
                <div class="session-picker-actions">
                  <button v-if="deviceSessions.length" class="text-button" :disabled="!free" @click="toggleAllSessions">{{allSessionsSelected?'取消全选':'全选'}}</button>
                  <button class="text-button" :disabled="!idle||!free" @click="refreshSessions"><RefreshCw :size="14"/>刷新列表</button>
                </div>
              </div>
              <div v-if="deviceSessions.length" class="session-picker-list">
                <div v-for="(item, index) in deviceSessions" :key="item.id" class="session-item" :class="{selected:selectedDownloadIds.includes(item.id)}">
                  <label class="session-item-check">
                    <input type="checkbox" v-model="selectedDownloadIds" :value="item.id" :disabled="!free">
                    <span class="session-item-main">
                      <strong>第 {{index + 1}} 组（会话 {{item.id}}）</strong>
                      <span class="session-item-meta">{{item.records.toLocaleString()}} 条 · {{fmtBytes(item.end - item.start)}} · {{item.utcMs ? utcText(item.utcMs) : '无 UTC'}}</span>
                    </span>
                  </label>
                  <span class="subtle-tag" :class="{changed:!item.complete}">{{item.complete?'完整':'未封尾'}}</span>
                  <button class="text-button session-only-button" :disabled="!free" @click="selectOnlySession(item.id)">仅选此组</button>
                </div>
              </div>
              <p v-else class="footnote">{{(status?.end ?? 0) === 0 ? '设备 Flash 当前为空，暂无可下载的实验数据。' : '当前未获取会话索引；设备空闲后可点击“刷新列表”，或直接读取全部原始日志。'}}</p>
              <p v-if="sessionsTruncated" class="footnote">设备记录组数超过 64 组索引上限；如需完整原始区，请全选列表或清空历史数据后再记录。</p>
            </div>
            <div class="button-row"><button class="soft-button" :disabled="!canDownload" :title="!connected?'请先连接设备':!idle?'设备空闲时可下载':!(status?.end)?'设备暂无数据':deviceSessions.length&&!selectedDownloadIds.length?'请至少选择一组数据':'下载所选或全部实验数据（自动保存原始 .bin 到本地）'" @click="readLog"><Download :size="16"/>{{downloadButtonLabel}}</button><button class="secondary" :disabled="!desktop||!free" :title="desktop?'打开原始 Flash 日志':'浏览器不支持原始日志解析，请使用桌面应用'" @click="fileInput?.click()"><FolderOpen :size="16"/>打开本地日志</button><button class="secondary" :disabled="!view||!desktop||!free" title="另存未修改的原始二进制日志" @click="saveRaw"><Save :size="16"/>保存原始文件</button><button class="secondary" :disabled="!view||!free" @click="exportCsv"><FileDown :size="16"/>导出 CSV</button><button class="danger-button" :disabled="!canClearDevice" :title="!connected?'请先连接设备':!idle?'设备空闲时可清空数据':!(status?.end)?'设备中暂无数据可清空':'清空设备 Flash 中的全部历史实验数据（保留已保存配置）'" @click="showClearConfirm=true"><Trash2 :size="16"/>清空设备数据</button></div><input ref="fileInput" type="file" accept=".bin,application/octet-stream" hidden @change="openLog">
            <div v-if="desktop" class="auto-save-bar"><span :title="lastSavedPath">{{lastSavedPath ? `已自动保存：${lastSavedPath}` : '读取设备日志时默认自动保存原始 .bin 到本地下载目录（zjc-recorder/），不覆盖旧文件'}}</span><button class="text-button" :disabled="!free" @click="openDownloadFolder"><FolderOpen :size="15"/>打开下载目录</button></div>
            <p v-else class="footnote">USB 转串口连接与原始日志打开 / 保存需在 Tauri 桌面应用中使用。</p>
            <div v-if="busy==='下载日志'" class="download-progress"><div><strong>{{cancelling?'正在取消并关闭链路…':'正在分块下载…'}}</strong><span>{{fmtBytes(progress.received)}} / {{fmtBytes(progress.total)}} · {{progressPercent.toFixed(0)}}%</span></div><progress :value="progress.received" :max="progress.total||1"></progress><div><span>460800 波特率下，20 MiB 约需 8 分钟；取消后请等待一秒再重新连接。</span><button :disabled="cancelling" class="text-button" @click="cancelDownload">取消下载</button></div></div>
            <div v-if="busy==='清空设备数据'" class="download-progress"><div><strong>正在清空设备 Flash 数据…</strong><span>{{fmtBytes(progress.received)}} / {{fmtBytes(progress.total)}} · {{progressPercent.toFixed(0)}}%</span></div><progress :value="progress.received" :max="progress.total||1"></progress><div><span>仅擦除实验日志区并保留已保存配置；清空期间请保持供电，切勿断电或贴近磁铁。</span></div></div>
          </section>
          <div class="metrics"><div class="metric"><span class="metric-label">有效记录</span><div class="metric-value">{{view?.recordCount.toLocaleString()??'—'}}<small>条</small></div><p class="metric-note">当前所选会话 · 不含绘图降采样</p></div><div class="metric"><span class="metric-label">记录会话</span><div class="metric-value">{{view?.sessions.length??'—'}}<small>轮</small></div><p class="metric-note">每轮时间单独从 start 起算</p></div><div class="metric"><span class="metric-label">CRC 有效页</span><div class="metric-value">{{view?.validPages.toLocaleString()??'—'}}<small>页</small></div><p class="metric-note">原始数据按 256 字节校验</p></div><div class="metric" :class="{attention:!!view?.rejectedPages}"><span class="metric-label">拒绝页</span><div class="metric-value">{{view?.rejectedPages.toLocaleString()??'—'}}<small>页</small></div><p class="metric-note">损坏 / 不完整页不进入 CSV</p></div></div>
          <div v-if="view" class="view-controls"><label>会话<select v-model="session" :disabled="!free"><option v-if="!view.sessions.length" :value="null">没有记录会话</option><option v-for="id in view.sessions" :key="id" :value="id">会话 {{id}}</option></select></label><label>水密度 / kg·m⁻³<input type="number" v-model.number="density" min="1" max="2000" step="0.1" :disabled="!free"></label><button class="soft-button" :disabled="!free" @click="updateView"><Check :size="15"/>应用视图</button><span>曲线显示会话 {{view.selectedSession??'—'}}<br>水密度已应用 {{appliedDensity}} kg/m³<br>UTC 锚点 {{utcText(view.utcStartMs)}}</span></div>
          <div v-if="view?.warnings.length" class="warnings"><div class="warning-title"><AlertTriangle :size="17"/><strong>数据质量与时间说明</strong></div><ul><li v-for="warning in view.warnings" :key="warning">{{warning}}</li></ul></div>
          <div class="chart-filters"><label>信号<select v-model="group" @change="fullRange"><option v-for="g in groups" :key="g.key" :value="g.key">{{g.label}} / {{g.unit}}</option></select></label><label>开始 / s<input type="number" v-model.number="rangeStart" min="0" step="0.1"></label><label>结束 / s<input type="number" v-model.number="rangeEnd" min="0" step="0.1"></label><button class="text-button" :disabled="!view" @click="fullRange">完整范围</button></div>
          <p v-if="!validRange" class="field-error">时间范围须为有限数值，且结束时间大于非负的开始时间。</p>
          <SignalChart :series="chartSeries" :title="currentGroup.label" :from="validRange?rangeStart:0" :to="validRange?rangeEnd:1" :dark="dark" :simulated="false" :session="view?.selectedSession??null" :utc-start-ms="view?.utcStartMs??null"/>
          <section v-if="view" class="card raw-preview"><div class="card-heading"><div class="section-title"><Terminal :size="17"/><strong>原始记录预览</strong><span class="subtle-tag">{{view.preview.length}} 条预览上限</span></div><button class="text-button" @click="showRecords=!showRecords">{{showRecords?'收起':'展开'}}<ChevronRight :size="16" :class="{rotated:showRecords}"/></button></div><div v-if="showRecords" class="raw-table"><p class="footnote">预览按会话与时间范围筛选，仅展示后端提供的有限条目；完整记录请导出 CSV。flags 保留估计时间和数据质量标志。</p><table><thead><tr><th>会话</th><th>类型</th><th>time_us</th><th>UTC</th><th>flags</th><th>X / 压力 Pa</th><th>Y / 水温 °C</th><th>Z / 深度 m</th><th>单位</th></tr></thead><tbody><tr v-for="(row,i) in previewRows" :key="i"><td>{{row.session}}</td><td>{{row.kind}}</td><td>{{row.timeUs}}</td><td>{{utcText(row.utcMs)}}</td><td>{{row.flags}}</td><td>{{number(row.kind==='pressure'?row.pressurePa:row.x)}}</td><td>{{number(row.kind==='pressure'?row.temperatureC:row.y)}}</td><td>{{number(row.kind==='pressure'?row.depthM:row.z)}}</td><td>{{row.units??'见表头'}}</td></tr><tr v-if="!previewRows.length"><td colspan="9">当前预览内没有符合筛选的条目；不代表完整日志没有数据。</td></tr></tbody></table></div></section>
          <div class="workspace-note">传感器原生坐标 · 时间为相对会话起点的估计值 · UTC 仅在已校准会话中粗略标注</div>
        </template>
        <template v-else-if="tab==='parameters'">
          <section class="card parameter-card">
            <div class="card-heading"><div class="section-title"><SlidersHorizontal :size="19"/><strong>记录行为</strong><span class="subtle-tag" :class="{changed:dirty}">{{dirty?'待应用修改':deviceParams?'与设备值一致':'未读取设备'}}</span></div><button class="text-button" :disabled="!deviceParams||!free" @click="restoreDraft">恢复设备值</button></div>
            <fieldset><div class="param-grid">
              <div class="param-field">
                <div class="param-field-heading"><div class="param-field-title"><label for="record-duration">单轮记录时长</label><HelpTip id="record-duration-help" label="单轮记录时长">到达时限后停止接收新样本，提交并校验队列中的记录。</HelpTip></div><small>1–600 秒 · 整数</small></div>
                <div class="input-unit"><input id="record-duration" type="number" v-model.number="draft.durationS" min="1" max="600" step="1" :disabled="!idle||!free" aria-describedby="record-duration-help"><span>s</span></div>
              </div>
              <div class="surface-field">
                <div class="param-field-heading"><div class="param-field-title"><label for="surface-pressure">水面压力基准</label><HelpTip id="surface-pressure-help" label="水面压力基准">将设备置于水面，等压力稳定后点击“水面归零”，自动填入设备读回的基准值，也可手动填写。归零后点击“保存到设备”才会写入 Flash、断电保留。<br><br>新会话使用此基准；已有日志的深度仍使用各自元数据。</HelpTip></div><small>30000–200000 Pa · 整数</small></div>
                <div class="surface-pressure-control"><div class="input-unit"><input id="surface-pressure" type="number" v-model.number="draft.surfacePa" min="30000" max="200000" step="1" :disabled="!idle||!free" aria-describedby="surface-pressure-help"><span>Pa</span></div><button class="soft-button" :disabled="!idle||!free" :title="!connected?'请先连接设备':!idle?'设备空闲时可归零':!free?'请等待当前操作完成':'使用设备当前压力归零，并自动填入读回的基准值'" @click="control('zero')"><Waves :size="16"/>{{busy==='水面归零'?'正在归零…':'水面归零'}}</button></div>
              </div>
              <div class="toggle-field"><div class="param-field-heading"><div class="param-field-title"><label for="record-autostart">上电自动记录</label><HelpTip id="record-autostart-help" label="上电自动记录">保存后，设备下次上电按此设置工作；不会自动擦除历史日志。</HelpTip></div><small>请先检查设备状态</small></div><label class="toggle-row" for="record-autostart"><input id="record-autostart" type="checkbox" v-model="draft.autostart" :disabled="!idle||!free" aria-describedby="record-autostart-help"><strong>{{draft.autostart?'已启用':'未启用'}}</strong></label></div>
            </div></fieldset>
            <div class="parameter-state"><Save :size="16"/><span>{{!deviceParams?'连接设备后读取当前配置。':deviceParams.persisted?'当前设备配置已写入 Flash，断电后保留。':'当前设备配置尚未保存；点击“保存到设备”写入 Flash 后才能断电保留。'}}</span></div>
            <p class="config-storage-note">配置使用最后 4 KiB 的 16 页循环存储；回收擦除时断电可能丢失配置，但不会触及实验日志。请在稳定供电下保存。</p>
            <div class="param-footer"><span>修改仅在空闲时允许 · 应用后回读确认</span><button class="text-button" :disabled="!connected||!free" @click="readParameters"><RefreshCw :size="15"/>读取配置</button><button class="soft-button" :disabled="!idle||!free||!dirty" @click="writeParameters"><Check :size="15"/>应用配置</button><button class="secondary" :disabled="!idle||!free||dirty||!deviceParams||deviceParams.persisted" @click="saveParameters"><Save :size="15"/>保存到设备</button></div>
          </section>
          <section class="card acquisition-card"><div class="section-title"><Activity :size="19"/><strong>ICM-42688-P 固件采样设置</strong></div><dl><div><dt>加速度</dt><dd>1000 Hz · ±16 g</dd></div><div><dt>角速度</dt><dd>1000 Hz · ±2000 deg/s</dd></div><div><dt>LIS2MDL 地磁</dt><dd>100 Hz · 原生坐标</dd></div><div><dt>MS5837 压力</dt><dd>目标 50 Hz · OSR4096</dd></div></dl><p class="footnote">不开放量程与采样率修改，避免日志元数据和解码比例不一致。上位机不承担实时采集控制。</p></section>
        </template>
        <AnalysisPanel :key="datasetVersion" v-show="tab==='analysis'" :loaded="!!view" :sessions="view?.sessions??[]" :selected-session="view?.selectedSession??null" :source="source" :dark="dark" :connected="connected" :device-busy="!!busy" :density="appliedDensity" :surface-pa="deviceParams?.surfacePa??draft.surfacePa" @open-data="tab='data'" @log="log"/>
      </main>
      <aside class="sidebar">
        <section class="card connection-card"><div class="card-heading"><div class="section-title"><Settings2 :size="18"/><strong>设备连接</strong></div><span class="subtle-tag">USB 转串口</span></div><div class="connection-body"><label class="field-heading" for="port">串口端口 · 下拉选择或手动输入</label><div class="endpoint-row"><div ref="portPickerRef" class="port-picker"><input id="port" v-model="port" placeholder="例如 /dev/ttyUSB0 或 COM5" :disabled="connected||!free||!desktop" @keydown.escape="portMenuOpen=false"><button type="button" class="port-toggle" :disabled="connected||!free||!desktop" title="下拉选择串口" aria-label="下拉选择串口" :aria-expanded="portMenuOpen" @click="togglePortMenu"><ChevronDown :size="16" :class="{open:portMenuOpen}"/></button><div v-if="portMenuOpen&&!connected" class="port-menu" role="listbox"><button v-for="endpoint in sortedEndpoints" :key="endpoint.id" type="button" class="port-option" :class="{active:port===endpoint.id}" role="option" :aria-selected="port===endpoint.id" @click="selectPort(endpoint.id)"><span>{{endpoint.id}}</span><Check v-if="port===endpoint.id" :size="14"/></button><p v-if="!sortedEndpoints.length" class="port-empty">暂无可用串口，请点击右侧按钮重新扫描或手动输入。</p></div></div><button class="refresh" :disabled="connected||!free||!desktop" title="扫描串口" aria-label="扫描串口" @click="scan"><RefreshCw :size="17" :class="{spinning:busy==='扫描串口'}"/></button></div><div class="serial-info"><span>460800 baud</span><span>8 数据位 · 无校验 · 1 停止位</span></div><p class="connection-help">使用 3.3 V 逻辑串口，TX/RX 交叉并共地。直接打开串口，不执行握手，不自动开始记录。</p><button class="connect-button" :disabled="!free||!desktop||(!connected&&!port.trim())" @click="connect"><Unplug v-if="connected" :size="17"/><Cable v-else :size="17"/>{{busy==='连接设备'?'正在连接…':connected?'断开设备':'连接设备'}}</button></div></section>
        <section class="card session-card"><div class="section-title"><Cpu :size="18"/><strong>设备状态</strong><HelpTip id="device-status-help" label="设备状态">连接后每 2 秒自动读取设备状态、Flash 空间和 UTC；下载或执行其他操作时暂停刷新。断开连接后停止刷新。停止记录后，请等待状态变为空闲，并确认错误计数后再断电。</HelpTip><span class="subtle-tag status-auto-state" :title="lastStatusAt?'最后更新：'+new Date(lastStatusAt).toLocaleTimeString('zh-CN',{hour12:false}):'等待设备连接'">{{connected?(busy?'刷新暂停':'自动刷新'):'未连接'}}</span><button class="icon-button" :disabled="!connected||!free" title="刷新状态" aria-label="刷新状态" @click="refresh"><RefreshCw :size="15"/></button></div>
          <div class="flash-storage" :class="{'flash-full':flashUsage?.remaining===0}">
            <div class="flash-storage-heading"><span class="flash-storage-label">Flash 剩余空间<HelpTip id="flash-storage-help" label="Flash 空间">日志区容量 {{(LOG_CAPACITY_BYTES/1048576).toFixed(3)}} MiB，不含 4 KiB 配置区。剩余空间根据设备返回的日志末地址计算，连接后随设备状态自动刷新。记录过程中尚未写入的队列数据不计入已用空间。</HelpTip></span><strong class="flash-free" :title="flashUsage?flashUsage.remaining.toLocaleString()+' 字节剩余':''">{{flashUsage?fmtBytes(flashUsage.remaining):'—'}}</strong></div>
            <template v-if="flashUsage">
              <meter min="0" :max="LOG_CAPACITY_BYTES" :value="flashUsage.used" aria-label="Flash 日志区已用空间" :aria-valuetext="'已用 '+fmtBytes(flashUsage.used)+'，剩余 '+fmtBytes(flashUsage.remaining)"></meter>
              <div class="flash-storage-detail"><span>已用 {{fmtBytes(flashUsage.used)}}</span><span>{{flashUsage.percent.toFixed(1)}}%</span></div>
              <p v-if="flashUsage.remaining===0" class="footnote">日志区已满。</p>
            </template>
            <p v-else class="footnote">连接设备后读取剩余空间。</p>
          </div>
          <dl><div><dt>当前状态</dt><dd>{{stateLabel}}</dd></div><div><dt>会话编号</dt><dd>{{status?.session??'—'}}</dd></div><div><dt>系统电压</dt><dd>{{status?(status.supplyMv/1000).toFixed(3)+' V':'—'}}</dd></div><div><dt>日志末地址</dt><dd>{{status?fmtBytes(status.end):'—'}}</dd></div><div><dt>已提交 / 队列</dt><dd>{{status?status.committed.toLocaleString()+' / '+status.queued:'—'}}</dd></div><div><dt>丢弃 / FIFO 丢失 / I/O</dt><dd>{{status?status.dropped+' / '+status.fifoLoss+' / '+status.ioErrors:'—'}}</dd></div><div><dt class="status-term-help">设备 UTC<HelpTip id="device-utc-help" label="设备 UTC">仅在你点击“校准 UTC”时用电脑系统时间校准，自动刷新不会改写设备时钟。RTC 使用内部 LSI，会随温度漂移，重启后未重新校准即无效。记录时间轴仍是会话相对时间。</HelpTip></dt><dd>{{utcText(timeStatus?.utcMs)}}</dd></div><div><dt>存储错误码</dt><dd>{{status?.error??'—'}}</dd></div></dl><div class="time-actions"><button class="secondary" :disabled="!connected||!free" @click="refreshTime"><RefreshCw :size="14"/>读取时间</button><button class="soft-button" :disabled="!idle||!free" @click="syncTime"><Check :size="14"/>校准 UTC</button></div></section>
        <section class="card logs-card"><div class="card-heading"><div class="section-title"><Terminal :size="17"/><strong>操作日志</strong><span class="subtle-tag">{{logs.length}}</span></div><div class="heading-actions"><button title="导出当前列表" aria-label="导出当前列表" :disabled="!logs.length" @click="downloadText('zjc-workbench.log',logs.map(l=>l.time+' ['+l.level+'] '+l.message).join('\n'))"><Download :size="16"/></button><button title="清空当前列表（不删除日志文件）" aria-label="清空当前列表" :disabled="!logs.length" @click="logs=[]"><Trash2 :size="16"/></button></div></div><div class="log-storage"><template v-if="desktop"><span>{{storageError?'保存异常':logPath?'自动保存已开启':'正在定位日志…'}}</span><button class="text-button" :disabled="!logPath" :title="logPath || '日志文件尚不可用'" @click="openLogFolder"><FolderOpen :size="15"/>打开日志目录</button></template><span v-else>仅限桌面端自动保存日志</span><p v-if="storageError" role="alert">{{storageError}}</p></div><div class="log-content"><div v-for="(entry,i) in [...logs].reverse()" :key="logs.length-i" class="log-entry" :class="entry.level"><time>{{entry.time}}</time><p>{{entry.message}}</p></div><p class="empty-logs" v-if="!logs.length">暂无日志</p></div></section>
        <div class="sidebar-bottom"><HardDrive :size="12"/>数据在本地处理 · 无自动上传</div>
      </aside>
    </div>
    <footer class="bottom-bar"><div class="status"><span class="tiny-dot" :class="{green:connected}"></span>{{busy?busy+'…':connected?stateLabel:'离线工作台'}}<span class="footer-divider"></span><span>{{desktop?'本地桌面应用':'仅限桌面端'}}</span></div><div class="bottom-actions"><span class="stop-reminder">先停止并确认空闲，再贴磁铁断电</span><button class="secondary" :disabled="!connected||!free||status?.state==='idle'" @click="control('stop')"><Square :size="16"/>停止记录</button><button class="primary" :disabled="!idle||!free" @click="control('start')"><Play :size="18"/>开始记录</button></div></footer>
    <div v-if="showHelp" class="modal-overlay" @click.self="showHelp=false"><section class="card modal" role="dialog" aria-modal="true" aria-labelledby="help-title"><button class="close" aria-label="关闭说明" @click="showHelp=false"><X :size="20"/></button><Waves :size="30"/><h2 id="help-title">从一次可靠的记录开始。</h2><p>连接后先检查设备状态与参数。水面静置并归零，再开始实验；停止后等待状态自动更新，确认空闲和错误计数后再断电。</p><p>设备日志与本地日志共用解码流程。可在数据读取页按实验组选择性下载（例如仅下载第 1 组或第 2 组），读取后自动保存原始 .bin 到本地下载目录；也可清空设备历史数据（保留已保存配置）。CSV 保留所选会话的全部有效记录；曲线只用于查看，最多显示每通道 2,000 点。</p><p>“应用配置”改变设备当前行为；“保存到设备”才请求断电保留。USB 转串口连接与原始日志解析需在 Tauri 桌面应用中使用。</p><p>时间戳相对于每轮 start，不是入水时刻；校准 UTC 只提供会话起点的粗略锚点。RTC 使用内部 LSI，会随时间漂移，重启后未重新校准即无效；无有效锚点时日志不显示 UTC。原生轴、估计时间标志及数据质量警告应保留。</p><button class="primary" @click="showHelp=false">知道了<ChevronRight :size="16"/></button></section></div>
    <div v-if="showClearConfirm" class="modal-overlay" @click.self="showClearConfirm=false"><section class="card modal danger-modal" role="dialog" aria-modal="true" aria-labelledby="clear-title"><button class="close" aria-label="关闭确认框" @click="showClearConfirm=false"><X :size="20"/></button><AlertTriangle :size="30"/><h2 id="clear-title">确认清空设备实验数据？</h2><p>将永久擦除设备 Flash 中的全部历史实验数据（{{deviceSessions.length ? `共 ${deviceSessions.length} 组 · ` : ''}}{{fmtBytes(status?.end ?? 0)}}），操作不可撤销。</p><p>请先确认重要实验数据已经下载并保存。已保存的设备配置（记录时长、水面压力基准、上电自动记录）会保留；工作台当前已打开的本地或已下载数据不会被清除。清空期间请保持供电，切勿断电或贴近磁铁。</p><div class="modal-actions"><button class="secondary" @click="showClearConfirm=false">取消</button><button class="danger-primary" @click="clearDeviceLogs"><Trash2 :size="16"/>确认清空设备数据</button></div></section></div>
  </div>
</template>
