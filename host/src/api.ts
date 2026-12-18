import { Channel, invoke, isTauri } from '@tauri-apps/api/core';
import { encodePacket } from './analysis/packet';

export interface Parameters { durationS: number; autostart: boolean; surfacePa: number; persisted: boolean }
export interface DeviceStatus {
  state: string; session: number; end: number; committed: number; queued: number;
  dropped: number; fifoLoss: number; ioErrors: number; supplyMv: number; error: number;
}
export interface Endpoint { id: string; name: string; kind: string }
export interface TimeStatus { valid: boolean; utcMs: number | null }
export interface DeviceSession {
  id: number; start: number; end: number; records: number; complete: boolean; utcMs: number | null;
}
export interface SessionList { sessions: DeviceSession[]; truncated: boolean }
export interface Connection {
  parameters: Parameters; status: DeviceStatus; timeStatus: TimeStatus; sessions: SessionList; simulated: boolean;
}
export interface ControlResult { message: string; status: DeviceStatus; parameters: Parameters }
export interface Point { time: number; value: number }
export interface Series { key: string; label: string; unit: string; points: Point[] }
export interface DepthPoint { time: number; depthM: number; pressurePa: number; temperatureC: number }
export interface DepthSeries {
  session: number; density: number; surfacePa: number | null;
  points: DepthPoint[]; invalidTime: number; invalidPressure: number;
}
export interface SensorSnapshot {
  initImu: number; initMag: number; initPressure: number; initFlash: number;
  readAcc: number; readGyro: number; readMag: number;
  accRaw: [number, number, number]; gyroRaw: [number, number, number]; magRaw: [number, number, number];
  accG: [number, number, number]; gyroDps: [number, number, number]; magUt: [number, number, number];
  magFresh: boolean; pressurePa: number; temperatureC: number; surfacePa: number; simulated: boolean;
}
export interface LogRow {
  session: number; kind: string; timeUs: number; utcMs: number | null; flags: number;
  rawX: number | null; rawY: number | null; rawZ: number | null;
  x: number | null; y: number | null; z: number | null; units: string | null;
  d1: number | null; d2: number | null; pressurePa: number | null;
  temperatureC: number | null; depthM: number | null;
}
export interface LogView {
  selectedSession: number | null; sessions: number[]; recordCount: number; utcStartMs: number | null;
  validPages: number; rejectedPages: number; warnings: string[]; series: Series[]; preview: LogRow[];
}
export interface DownloadResult {
  view: LogView;
  savedPath: string | null;
  saveWarning: string | null;
}
export interface Progress { received: number; total: number }
export const desktop = isTauri();
export const MAX_LOG_BYTES = 32 * 1024 * 1024;
// UWREC 1 handshake validates this log limit; the final 4 KiB stores configuration.
export const LOG_CAPACITY_BYTES = MAX_LOG_BYTES - 4096;
const defaults = (): Parameters => ({ durationS: 600, autostart: false, surfacePa: 101325, persisted: false });
let params = defaults();
let connected = false;
let connectedAt = 0;
let downloaded = false;
let downloadedSessions: number[] = [1, 2];
let downloadGeneration = 0;
let startedAt: number | null = null;
let stoppingUntil = 0;
let timeAnchor: { utcMs: number; at: number } | null = null;
const defaultSimSessions = (): DeviceSession[] => [
  { id: 1, start: 0, end: 256 * 390, records: 4922, complete: true, utcMs: null },
  { id: 2, start: 256 * 390, end: 256 * 780, records: 4922, complete: true, utcMs: null },
];
let simSessions: DeviceSession[] = defaultSimSessions();
let status: DeviceStatus = {
  state: 'idle', session: 2, end: 256 * 780, committed: 0, queued: 0,
  dropped: 0, fifoLoss: 0, ioErrors: 0, supplyMv: 3910, error: 0,
};

export function validate(value: Pick<Parameters, 'durationS' | 'autostart' | 'surfacePa'>) {
  if (!Number.isInteger(value.durationS) || value.durationS < 1 || value.durationS > 600)
    throw new Error('记录时长必须是 1–600 秒的整数');
  if (!Number.isInteger(value.surfacePa) || value.surfacePa < 30000 || value.surfacePa > 200000)
    throw new Error('水面压力必须是 30000–200000 Pa 的整数');
  if (typeof value.autostart !== 'boolean') throw new Error('自动记录参数必须为布尔值');
}
function requireConnection() { if (!connected) throw new Error('设备未连接'); }
function simulatedStatus(): DeviceStatus {
  if (startedAt !== null) {
    const elapsed = Math.min(params.durationS, (Date.now() - startedAt) / 1000);
    status.committed = Math.floor(elapsed * 2750);
    if (elapsed >= params.durationS) { startedAt = null; status.state = 'idle'; }
  }
  if (stoppingUntil && Date.now() >= stoppingUntil) {
    status.state = 'idle'; status.queued = 0; stoppingUntil = 0;
  }
  return { ...status };
}
function assertIdle() {
  requireConnection();
  if (simulatedStatus().state !== 'idle') throw new Error('请先停止记录并刷新状态，等待设备空闲');
}
export function downloadText(name: string, body: string, type = 'text/plain;charset=utf-8') {
  const url = URL.createObjectURL(new Blob([body], { type }));
  const anchor = document.createElement('a'); anchor.href = url; anchor.download = name; anchor.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

function simulatedRows(density: number, session: number | null): LogRow[] {
  const rows: LogRow[] = [];
  for (const id of session === null ? [1, 2] : [session]) {
    for (let i = 0; i <= 1200; i++) {
      const t = i / 20;
      const empty = (): LogRow => ({
        session: id, kind: '', timeUs: Math.round(t * 1e6), utcMs: null, flags: 5,
        rawX: null, rawY: null, rawZ: null, x: null, y: null, z: null,
        units: null, d1: null, d2: null, pressurePa: null, temperatureC: null, depthM: null,
      });
      for (const kind of ['acceleration', 'gyro', 'magnetic']) {
        const row = empty(); row.kind = kind;
        const scale = kind === 'acceleration' ? 0.2 : kind === 'gyro' ? 18 : 24;
        row.x = Math.sin(t * 1.8 + id) * scale;
        row.y = Math.cos(t * 1.2) * scale * 0.7;
        row.z = (kind === 'acceleration' ? 1 : kind === 'magnetic' ? 35 : 0) + Math.sin(t * 0.6) * scale * 0.4;
        const lsb = kind === 'acceleration' ? 24 / 32768 : kind === 'gyro' ? 2000 / 32768 : 0.15;
        row.rawX = Math.round(row.x / lsb); row.rawY = Math.round(row.y / lsb); row.rawZ = Math.round(row.z / lsb);
        row.units = kind === 'acceleration' ? 'g' : kind === 'gyro' ? 'deg/s' : 'uT';
        rows.push(row);
      }
      const pressure = empty(); pressure.kind = 'pressure'; pressure.flags = 1;
      pressure.pressurePa = Math.round(101325 + Math.sin(Math.PI * t / 60) ** 2 * 29000);
      pressure.temperatureC = 21 + Math.sin(t / 20) * 0.3;
      pressure.depthM = (pressure.pressurePa - 101325) / (density * 9.80665);
      pressure.d1 = 4000000 + Math.round(t * 100); pressure.d2 = 7800000; rows.push(pressure);
      if (i % 20 === 0) {
        const voltage = empty(); voltage.kind = 'voltage'; voltage.flags = 0;
        voltage.x = voltage.rawX = 3950 - Math.round(t * 0.5); voltage.units = 'mV'; rows.push(voltage);
        const diagnostic = empty(); diagnostic.kind = 'diagnostics'; diagnostic.flags = 0;
        diagnostic.x = diagnostic.y = diagnostic.z = diagnostic.rawX = diagnostic.rawY = diagnostic.rawZ = 0;
        diagnostic.units = 'count'; rows.push(diagnostic);
      }
    }
  }
  return rows;
}
function simulatedUtcStart(session: number | null): number | null {
  return (session ?? 2) === 2 && timeAnchor !== null ? timeAnchor.utcMs : null;
}
function simulatedSessionList(): SessionList {
  return {
    sessions: simSessions.map(item => ({
      ...item,
      utcMs: item.id === 2 && timeAnchor !== null ? timeAnchor.utcMs : item.utcMs,
    })),
    truncated: false,
  };
}
function simulatedView(density: number, session: number | null): LogView {
  if (!downloaded) throw new Error('请先读取模拟日志');
  const available = downloadedSessions.length ? downloadedSessions : [1, 2];
  const selected = session ?? (available.includes(2) ? 2 : available[0]);
  if (!available.includes(selected)) throw new Error(`已下载日志中不存在会话 ${selected}`);
  const rows = simulatedRows(density, selected);
  const utcStartMs = simulatedUtcStart(selected);
  if (utcStartMs !== null) for (const row of rows) row.utcMs = utcStartMs + Math.round(row.timeUs / 1000);
  const series: Series[] = [];
  const names: Record<string, string> = { acceleration: '加速度', gyro: '角速度', magnetic: '地磁', voltage: '系统电压', diagnostics: '诊断' };
  for (const kind of ['acceleration', 'gyro', 'magnetic', 'voltage', 'diagnostics']) {
    const source = rows.filter(r => r.session === selected && r.kind === kind);
    for (const axis of kind === 'voltage' ? ['x'] as const : ['x', 'y', 'z'] as const) {
      series.push({ key: `${kind}.${axis}`, label: `${names[kind]} ${kind === 'voltage' ? '' : axis.toUpperCase()}`.trim(),
        unit: source[0]?.units ?? '', points: source.map(row => ({ time: row.timeUs / 1e6, value: row[axis]! })) });
    }
  }
  for (const [field, key, label, unit] of [
    ['pressurePa', 'pressure_pa', '压力', 'Pa'], ['temperatureC', 'temperature_c', '水温', '°C'], ['depthM', 'depth_m', '深度', 'm'],
  ] as const) {
    series.push({ key: `pressure.${key}`, label, unit, points: rows.filter(r => r.session === selected && r.kind === 'pressure').map(r => ({ time: r.timeUs / 1e6, value: r[field]! })) });
  }
  const warnings = ['模拟数据，仅用于验证操作流程；不是设备实测记录。', '时间为相对会话起点的估计时间；UTC 仅在手动校时后对模拟会话 2 演示，不代表真实 RTC。'];
  if (utcStartMs === null && selected === 2) warnings.push('模拟会话 2 尚未校时，因此没有 UTC 锚点。');
  return { selectedSession: selected, sessions: [...available], recordCount: rows.length, utcStartMs, validPages: available.length * 390, rejectedPages: 0,
    warnings, series, preview: rows.slice(0, 150) };
}
function simulatedSensors(): SensorSnapshot {
  requireConnection();
  const elapsed = (performance.now() - connectedAt) / 1000;
  const cycle = elapsed % 18;
  let depthM = 0;
  if (cycle >= 2 && cycle < 13) depthM = 4.5 * (0.5 - 0.5 * Math.cos(Math.PI * (cycle - 2) / 11));
  else if (cycle >= 13 && cycle < 15) depthM = 4.5;
  else if (cycle >= 15) depthM = 4.5 * (0.5 + 0.5 * Math.cos(Math.PI * (cycle - 15) / 3));
  const roll = 0.32 * Math.sin(elapsed * 0.85), pitch = 0.24 * Math.cos(elapsed * 0.62), yaw = (elapsed * 0.35) % (2 * Math.PI);
  const rd = 0.32 * 0.85 * Math.cos(elapsed * 0.85), pd = -0.24 * 0.62 * Math.sin(elapsed * 0.62), yd = 0.35;
  const inv = (v: [number, number, number]): [number, number, number] => {
    const cr = Math.cos(roll), sr = Math.sin(roll), cp = Math.cos(pitch), sp = Math.sin(pitch), cy = Math.cos(yaw), sy = Math.sin(yaw);
    const x1 = cy * v[0] + sy * v[1], y1 = -sy * v[0] + cy * v[1], z1 = v[2];
    const x2 = cp * x1 - sp * z1, y2 = y1, z2 = sp * x1 + cp * z1;
    return [x2, cr * y2 + sr * z2, -sr * y2 + cr * z2];
  };
  const acc = inv([0, 0, 1]), rad2deg = 180 / Math.PI;
  const gyro: [number, number, number] = [
    (rd - yd * Math.sin(pitch)) * rad2deg,
    (pd * Math.cos(roll) + yd * Math.sin(roll) * Math.cos(pitch)) * rad2deg,
    (-pd * Math.sin(roll) + yd * Math.cos(roll) * Math.cos(pitch)) * rad2deg,
  ];
  const magU = inv([24, 0, -38]);
  const mag: [number, number, number] = [-magU[0], magU[1], magU[2]];
  const toRaw = (val: number, lsb: number) => Math.max(-32768, Math.min(32767, Math.round(val / lsb)));
  const accLsb = 16 / 32768, gyroLsb = 2000 / 32768, magLsb = 0.15;
  const accRaw: [number, number, number] = [toRaw(acc[0], accLsb), toRaw(acc[1], accLsb), toRaw(acc[2], accLsb)];
  const gyroRaw: [number, number, number] = [toRaw(gyro[0], gyroLsb), toRaw(gyro[1], gyroLsb), toRaw(gyro[2], gyroLsb)];
  const magRaw: [number, number, number] = [toRaw(mag[0], magLsb), toRaw(mag[1], magLsb), toRaw(mag[2], magLsb)];
  const surfacePa = params.surfacePa;
  return {
    initImu: 0, initMag: 0, initPressure: 0, initFlash: 0,
    readAcc: 0, readGyro: 0, readMag: 0,
    accRaw, gyroRaw, magRaw,
    accG: [accRaw[0] * accLsb, accRaw[1] * accLsb, accRaw[2] * accLsb],
    gyroDps: [gyroRaw[0] * gyroLsb, gyroRaw[1] * gyroLsb, gyroRaw[2] * gyroLsb],
    magUt: [magRaw[0] * magLsb, magRaw[1] * magLsb, magRaw[2] * magLsb],
    magFresh: true,
    pressurePa: Math.round(surfacePa + depthM * 997 * 9.80665),
    temperatureC: 21.4 - depthM * 0.12,
    surfacePa,
    simulated: true,
  };
}
function validateView(density: number, session: number | null) {
  if (!Number.isFinite(density) || density < 1 || density > 2000) throw new Error('水密度应在 1–2000 kg/m³ 之间');
  if (session !== null && (!Number.isInteger(session) || session < 1)) throw new Error('会话编号无效');
}

export const api = {
  async discover(): Promise<Endpoint[]> {
    if (!desktop) throw new Error('串口扫描需要 Tauri 桌面应用');
    return invoke('discover');
  },
  async connect(port: string, simulated: boolean): Promise<Connection> {
    if (desktop) return invoke('connect_device', { port, simulated });
    if (!simulated) throw new Error('浏览器模式无法连接真实串口，请启动桌面应用');
    connected = true; connectedAt = performance.now(); timeAnchor = null;
    return {
      parameters: { ...params }, status: simulatedStatus(), timeStatus: { valid: false, utcMs: null },
      sessions: simulatedSessionList(), simulated: true,
    };
  },
  async disconnect() {
    if (desktop) return invoke<void>('disconnect');
    connected = false; timeAnchor = null; ++downloadGeneration;
  },
  async status(): Promise<DeviceStatus> {
    if (desktop) return invoke('device_status');
    requireConnection(); return simulatedStatus();
  },
  async sessions(): Promise<SessionList> {
    if (desktop) return invoke('list_sessions');
    assertIdle(); return simulatedSessionList();
  },
  async sensors(): Promise<SensorSnapshot> {
    if (desktop) return invoke('read_sensors');
    return simulatedSensors();
  },
  async timeStatus(): Promise<TimeStatus> {
    if (desktop) return invoke('time_status');
    requireConnection();
    return timeAnchor === null ? { valid: false, utcMs: null }
      : { valid: true, utcMs: timeAnchor.utcMs + Math.round(performance.now() - timeAnchor.at) };
  },
  async syncTime(): Promise<TimeStatus> {
    if (desktop) return invoke('sync_time');
    assertIdle();
    const utcMs = Date.now();
    if (utcMs < 1577836800000 || utcMs >= 4102444800000) throw new Error('请先校准电脑系统时间至 2020–2099 年');
    timeAnchor = { utcMs, at: performance.now() };
    return { valid: true, utcMs };
  },
  async read(): Promise<Parameters> {
    if (desktop) return invoke('read_parameters');
    requireConnection(); return { ...params };
  },
  async write(value: Parameters): Promise<Parameters> {
    validate(value);
    const wire = { durationS: value.durationS, autostart: value.autostart, surfacePa: value.surfacePa };
    if (desktop) return invoke('write_parameters', { params: wire });
    assertIdle(); params = { ...wire, persisted: false }; return { ...params };
  },
  async save(): Promise<Parameters> {
    if (desktop) return invoke('save_parameters');
    assertIdle(); params.persisted = true; return { ...params };
  },
  async control(action: 'start' | 'stop' | 'zero'): Promise<ControlResult> {
    if (desktop) return invoke('control', { action });
    requireConnection();
    if (action === 'start') {
      assertIdle(); status.state = 'recording/draining'; ++status.session; startedAt = Date.now();
    } else if (action === 'stop') {
      startedAt = null; status.state = 'recording/draining'; stoppingUntil = Date.now() + 1200; status.queued = 19;
    } else {
      assertIdle(); params = { ...params, surfacePa: 101325, persisted: false };
    }
    return { message: action === 'stop' ? '已请求停止；请刷新状态，等待 idle 后再断电。' : action === 'start' ? '模拟记录已开始。' : '模拟水面压力已归零（未保存）。', status: simulatedStatus(), parameters: { ...params } };
  },
  async download(onProgress: (progress: Progress) => void, sessionIds: number[] | null = null): Promise<DownloadResult> {
    if (desktop) {
      const channel = new Channel<Progress>(); channel.onmessage = onProgress;
      return invoke('download_log', { sessionIds: sessionIds && sessionIds.length ? sessionIds : null, onProgress: channel });
    }
    assertIdle(); const generation = ++downloadGeneration;
    const chosen = sessionIds && sessionIds.length
      ? simSessions.filter(item => sessionIds.includes(item.id))
      : simSessions;
    if (!chosen.length) throw new Error('设备尚无已提交的日志数据');
    const total = chosen.reduce((sum, item) => sum + (item.end - item.start), 0);
    for (let step = 0; step <= 10; step++) {
      if (generation !== downloadGeneration) throw new Error('下载已取消，模拟链路已关闭');
      onProgress({ received: Math.round(total * step / 10), total });
      await new Promise(resolve => setTimeout(resolve, 65));
    }
    downloaded = true;
    downloadedSessions = chosen.map(item => item.id);
    return { view: simulatedView(997, null), savedPath: null, saveWarning: null };
  },
  async openDownloadFolder(): Promise<void> {
    if (!desktop) throw new Error('打开本地目录需要桌面应用');
    return invoke('open_download_folder');
  },
  async clearLogs(onProgress: (progress: Progress) => void): Promise<DeviceStatus> {
    if (desktop) {
      const channel = new Channel<Progress>(); channel.onmessage = onProgress;
      return invoke('clear_device_logs', { onProgress: channel });
    }
    assertIdle();
    const total = status.end;
    for (let step = 0; step <= 4; step++) {
      onProgress({ received: Math.round(total * step / 4), total });
      await new Promise(resolve => setTimeout(resolve, 45));
    }
    simSessions = [];
    status.end = 0; status.session = 0; status.committed = 0; status.queued = 0;
    status.dropped = 0; status.fifoLoss = 0; status.ioErrors = 0; status.error = 0;
    return simulatedStatus();
  },
  async cancel() {
    if (desktop) return invoke<void>('cancel_download');
    ++downloadGeneration; connected = false; timeAnchor = null;
  },
  async load(bytes: Uint8Array): Promise<LogView> {
    if (!desktop) throw new Error('原始日志解析需要桌面应用');
    if (bytes.byteLength > MAX_LOG_BYTES) throw new Error('日志不得超过 32 MiB');
    return invoke('load_log', bytes);
  },
  async view(density: number, session: number | null): Promise<LogView> {
    validateView(density, session);
    if (desktop) return invoke('view_log', { density, session });
    return simulatedView(density, session);
  },
  async exportCsv(density: number, session: number | null): Promise<boolean> {
    validateView(density, session);
    if (desktop) return invoke('export_csv', { density, session });
    if (!downloaded) throw new Error('请先读取模拟日志');
    const fields: (keyof LogRow)[] = ['session', 'kind', 'timeUs', 'flags', 'rawX', 'rawY', 'rawZ', 'x', 'y', 'z', 'units', 'd1', 'd2', 'pressurePa', 'temperatureC', 'depthM'];
    const headers = ['session', 'type', 'time_us', 'flags', 'raw_x', 'raw_y', 'raw_z', 'x', 'y', 'z', 'units', 'd1', 'd2', 'pressure_pa', 'temperature_c', 'depth_m', 'utc_ms', 'utc_iso'];
    const rows = simulatedRows(density, session ?? 2);
    const utcStartMs = simulatedUtcStart(session);
    if (utcStartMs !== null) for (const row of rows) row.utcMs = utcStartMs + Math.round(row.timeUs / 1000);
    const lines = rows.map(row => [...fields.map(field => row[field] ?? ''), row.utcMs ?? '', row.utcMs === null ? '' : new Date(row.utcMs).toISOString()].join(','));
    downloadText('zjc-simulated.csv', '﻿' + headers.join(',') + '\r\n' + lines.join('\r\n'), 'text/csv;charset=utf-8');
    return true;
  },
  async analysisData(session: number): Promise<ArrayBuffer> {
    if (!Number.isInteger(session) || session < 1) throw new Error('请选择单个有效分析会话');
    if (desktop) {
      const response = await invoke<ArrayBuffer | number[]>('analysis_data', { session });
      return response instanceof ArrayBuffer ? response : Uint8Array.from(response).buffer;
    }
    if (!downloaded) throw new Error('请先读取模拟日志');
    const rows = simulatedRows(997, session).filter(r => ['acceleration','gyro','magnetic'].includes(r.kind));
    const kinds = ['acceleration','gyro','magnetic'];
    return encodePacket({ schema:'zjc-analysis-input-v1', session, utcStartMs:simulatedUtcStart(session), sourceCrc32:'browser-demo-'+session, simulated:true, counts:kinds.map(k=>rows.filter(r=>r.kind===k).length), invalidTime:0, unknownUnits:0, accelerationRange:24, gyroRange:2000, warnings:['浏览器原有模拟日志仅演示界面，不是物理一致的姿态真值。'] }, rows.map(r=>({kind:kinds.indexOf(r.kind)+1,t:r.timeUs/1e6,v:[r.x!,r.y!,r.z!],flags:r.flags})));
  },
  async sessionDepth(density: number, session: number): Promise<DepthSeries> {
    validateView(density, session);
    if (desktop) return invoke('session_depth', { density, session });
    if (!downloaded) throw new Error('请先读取模拟日志');
    const points = simulatedRows(density, session)
      .filter(r => r.kind === 'pressure' && r.depthM !== null && r.pressurePa !== null && r.temperatureC !== null)
      .map(r => ({ time: r.timeUs / 1e6, depthM: r.depthM!, pressurePa: r.pressurePa!, temperatureC: r.temperatureC! }));
    return { session, density, surfacePa: 101325, points, invalidTime: 0, invalidPressure: 0 };
  },
  async saveRaw(): Promise<boolean> {
    if (!desktop) throw new Error('原始日志保存需要桌面应用');
    return invoke('save_raw');
  },
};

// Desktop-only commands: the web preview must never claim to have written a file.
export type LogLevel = 'info' | 'success' | 'warning' | 'error';
export const logApi = {
  path: () => invoke<string>('log_file_path'),
  append: (level: LogLevel, message: string) => invoke<void>('append_log', { level, message }),
  openFolder: () => invoke<void>('open_log_folder'),
};
