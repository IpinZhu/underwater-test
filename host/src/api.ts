import { Channel, invoke, isTauri } from '@tauri-apps/api/core';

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
  parameters: Parameters; status: DeviceStatus; timeStatus: TimeStatus; sessions: SessionList;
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

function requireDesktop(feature: string) {
  if (!desktop) throw new Error(`${feature}需要 Tauri 桌面应用`);
}

export function validate(value: Pick<Parameters, 'durationS' | 'autostart' | 'surfacePa'>) {
  if (!Number.isInteger(value.durationS) || value.durationS < 1 || value.durationS > 600)
    throw new Error('记录时长必须是 1–600 秒的整数');
  if (!Number.isInteger(value.surfacePa) || value.surfacePa < 30000 || value.surfacePa > 200000)
    throw new Error('水面压力必须是 30000–200000 Pa 的整数');
  if (typeof value.autostart !== 'boolean') throw new Error('自动记录参数必须为布尔值');
}

export function downloadText(name: string, body: string, type = 'text/plain;charset=utf-8') {
  const url = URL.createObjectURL(new Blob([body], { type }));
  const anchor = document.createElement('a'); anchor.href = url; anchor.download = name; anchor.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

function validateView(density: number, session: number | null) {
  if (!Number.isFinite(density) || density < 1 || density > 2000) throw new Error('水密度应在 1–2000 kg/m³ 之间');
  if (session !== null && (!Number.isInteger(session) || session < 1)) throw new Error('会话编号无效');
}

export const api = {
  async discover(): Promise<Endpoint[]> {
    requireDesktop('串口扫描');
    return invoke('discover');
  },
  async connect(port: string): Promise<Connection> {
    requireDesktop('串口连接');
    return invoke('connect_device', { port });
  },
  async disconnect(): Promise<void> {
    if (!desktop) return;
    return invoke<void>('disconnect');
  },
  async status(): Promise<DeviceStatus> {
    requireDesktop('读取设备状态');
    return invoke('device_status');
  },
  async sessions(): Promise<SessionList> {
    requireDesktop('读取设备会话列表');
    return invoke('list_sessions');
  },
  async sensors(): Promise<SensorSnapshot> {
    requireDesktop('读取传感器即时数据');
    return invoke('read_sensors');
  },
  async timeStatus(): Promise<TimeStatus> {
    requireDesktop('读取设备时间');
    return invoke('time_status');
  },
  async syncTime(): Promise<TimeStatus> {
    requireDesktop('校准 UTC');
    return invoke('sync_time');
  },
  async read(): Promise<Parameters> {
    requireDesktop('读取设备配置');
    return invoke('read_parameters');
  },
  async write(value: Parameters): Promise<Parameters> {
    validate(value);
    requireDesktop('应用设备配置');
    const wire = { durationS: value.durationS, autostart: value.autostart, surfacePa: value.surfacePa };
    return invoke('write_parameters', { params: wire });
  },
  async save(): Promise<Parameters> {
    requireDesktop('保存设备配置');
    return invoke('save_parameters');
  },
  async control(action: 'start' | 'stop' | 'zero'): Promise<ControlResult> {
    requireDesktop('设备控制');
    return invoke('control', { action });
  },
  async download(onProgress: (progress: Progress) => void, sessionIds: number[] | null = null): Promise<DownloadResult> {
    requireDesktop('读取设备日志');
    const channel = new Channel<Progress>(); channel.onmessage = onProgress;
    return invoke('download_log', { sessionIds: sessionIds && sessionIds.length ? sessionIds : null, onProgress: channel });
  },
  async openDownloadFolder(): Promise<void> {
    requireDesktop('打开下载目录');
    return invoke('open_download_folder');
  },
  async clearLogs(onProgress: (progress: Progress) => void): Promise<DeviceStatus> {
    requireDesktop('清空设备数据');
    const channel = new Channel<Progress>(); channel.onmessage = onProgress;
    return invoke('clear_device_logs', { onProgress: channel });
  },
  async cancel(): Promise<void> {
    if (!desktop) return;
    return invoke<void>('cancel_download');
  },
  async load(bytes: Uint8Array): Promise<LogView> {
    requireDesktop('原始日志解析');
    if (bytes.byteLength > MAX_LOG_BYTES) throw new Error('日志不得超过 32 MiB');
    return invoke('load_log', bytes);
  },
  async view(density: number, session: number | null): Promise<LogView> {
    validateView(density, session);
    requireDesktop('日志视图解析');
    return invoke('view_log', { density, session });
  },
  async exportCsv(density: number, session: number | null): Promise<boolean> {
    validateView(density, session);
    requireDesktop('导出 CSV');
    return invoke('export_csv', { density, session });
  },
  async analysisData(session: number): Promise<ArrayBuffer> {
    if (!Number.isInteger(session) || session < 1) throw new Error('请选择单个有效分析会话');
    requireDesktop('读取完整分析数据');
    const response = await invoke<ArrayBuffer | number[]>('analysis_data', { session });
    return response instanceof ArrayBuffer ? response : Uint8Array.from(response).buffer;
  },
  async sessionDepth(density: number, session: number): Promise<DepthSeries> {
    validateView(density, session);
    requireDesktop('读取会话深度序列');
    return invoke('session_depth', { density, session });
  },
  async saveRaw(): Promise<boolean> {
    requireDesktop('保存原始日志');
    return invoke('save_raw');
  },
};

export type LogLevel = 'info' | 'success' | 'warning' | 'error';
export const logApi = {
  path: () => invoke<string>('log_file_path'),
  append: (level: LogLevel, message: string) => invoke<void>('append_log', { level, message }),
  openFolder: () => invoke<void>('open_log_folder'),
};
