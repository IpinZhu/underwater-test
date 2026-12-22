<script setup lang="ts">
import { computed, onMounted, onUnmounted, reactive, ref, watch } from 'vue';
import { Compass, Crosshair, Pause, Play, Radio, RotateCcw, X, ZoomIn, ZoomOut } from 'lucide-vue-next';
import { api, type DepthSeries, type LogLevel, type SensorSnapshot } from './api';
import {
  LiveAttitudeTracker,
  applyCalibrationToPose,
  bodyToNed,
  calibrateStaticSnapshots,
  computePoseCalibration,
  maxDepthInRange,
  resultTimeBounds,
  samplePoseAtTime,
  type AttitudeCalibration,
  type DescentPose,
  type LivePose,
} from './analysis/descent';
import type { AnalysisResult, AxisMap, Calibration, Vec3 } from './analysis/types';

const props = defineProps<{
  result: AnalysisResult | null;
  depthSeries: DepthSeries | null;
  dark: boolean;
  connected: boolean;
  deviceBusy: boolean;
  density: number;
  surfacePa: number;
  imuMap: AxisMap;
  magMap: AxisMap;
  calibration: Calibration | null;
  gyroBias: Vec3;
  stale: boolean;
}>();

const emit = defineEmits<{
  liveError: [message: string];
  applyGyroBias: [bias: Vec3];
  log: [message: string, level: LogLevel];
}>();

const sourceMode = ref<'replay' | 'live'>('replay');
const canvasRef = ref<HTMLCanvasElement | null>(null);
const wrapRef = ref<HTMLDivElement | null>(null);

// Replay state
const playing = ref(false);
const loop = ref(true);
const speed = ref(1);
const currentTime = ref(0);
let rafId: number | null = null;
let lastFrameMs = 0;

// Live sensor polling state
const liveRunning = ref(false);
const useMagLive = ref(true);
const livePose = ref<LivePose | null>(null);
const liveError = ref('');
const liveHz = ref(0);
const tracker = new LiveAttitudeTracker();
let liveTimer: ReturnType<typeof setTimeout> | null = null;
let liveToken = 0;
let liveSamples = 0;
let liveRateWindowStart = 0;

// Attitude calibration state (SO(3) mounting level + optional yaw zero + static gyro bias)
const attitudeCal = ref<AttitudeCalibration | null>(null);
const zeroYawOnCal = ref(true);
const calibrating = ref(false);
const calProgress = ref(0);
const calNotice = ref('');
const calError = ref('');
let calToken = 0;

// Camera & display options
const followDepth = ref(false);
const showBodyAxes = ref(true);
const camera = reactive({
  azimuth: -2.42, // rad: South-West looking North-East
  pitch: 0.34, // rad: slightly above water surface
  zoom: 1,
});
let dragState: { id: number; x: number; y: number; azimuth: number; pitch: number } | null = null;
let resizeObserver: ResizeObserver | null = null;
let canvasSize = { width: 640, height: 360 };

const bounds = computed(() => resultTimeBounds(props.result));
const replayDuration = computed(() => Math.max(0, bounds.value.end - bounds.value.start));
const replayPose = computed<DescentPose | null>(() => {
  if (!props.result) return null;
  return samplePoseAtTime(props.result, props.depthSeries, currentTime.value);
});
const rawActivePose = computed<DescentPose | null>(() => (sourceMode.value === 'live' ? livePose.value : replayPose.value));
const activePose = computed<DescentPose | null>(() =>
  rawActivePose.value ? applyCalibrationToPose(rawActivePose.value, attitudeCal.value) : null,
);

const peakDepth = computed(() => {
  if (sourceMode.value === 'live') {
    const cur = livePose.value?.depthM ?? 0;
    return Math.max(5, Math.ceil(Math.max(cur, 0) * 1.25));
  }
  const from = bounds.value.start;
  const to = bounds.value.end;
  const peak = maxDepthInRange(props.depthSeries, from, to);
  return Math.max(5, Math.ceil(peak * 1.2));
});

const depthAvailable = computed(() => {
  if (sourceMode.value === 'live') return livePose.value?.sensorOk.pressure ?? false;
  return (props.depthSeries?.points.length ?? 0) > 0;
});

const statusTag = computed(() => {
  if (calibrating.value) return `姿态校准中 ${Math.round(calProgress.value * 100)}%`;
  if (sourceMode.value === 'live') {
    if (!props.connected) return '未连接设备';
    if (liveRunning.value) return attitudeCal.value ? '串口实时监测 · 已校准' : '串口实时监测中';
    return attitudeCal.value ? '联机就绪 · 已校准' : '联机就绪';
  }
  if (!props.result) return '等待姿态分析';
  if (props.stale) return '上次结果（参数已改）';
  return playing.value ? `回放中 ${speed.value}×` : attitudeCal.value ? '离线回放 · 已校准' : '离线回放就绪';
});

const fmt = (value: number | null | undefined, digits = 2) =>
  value === null || value === undefined || !Number.isFinite(value) ? '—' : value.toFixed(digits);

function stopReplay() {
  playing.value = false;
  if (rafId !== null) {
    cancelAnimationFrame(rafId);
    rafId = null;
  }
}

function tickReplay(now: number) {
  if (!playing.value || sourceMode.value !== 'replay' || !props.result) {
    rafId = null;
    return;
  }
  if (lastFrameMs > 0) {
    const dt = Math.min(0.1, Math.max(0, (now - lastFrameMs) / 1000)) * speed.value;
    let next = currentTime.value + dt;
    if (next >= bounds.value.end) {
      if (loop.value && replayDuration.value > 0) {
        next = bounds.value.start + ((next - bounds.value.start) % replayDuration.value);
      } else {
        next = bounds.value.end;
        playing.value = false;
      }
    }
    currentTime.value = next;
  }
  lastFrameMs = now;
  if (playing.value) rafId = requestAnimationFrame(tickReplay);
  else rafId = null;
}

function togglePlay() {
  if (!props.result || replayDuration.value <= 0) return;
  if (playing.value) {
    stopReplay();
    return;
  }
  if (currentTime.value >= bounds.value.end - 1e-4) currentTime.value = bounds.value.start;
  playing.value = true;
  lastFrameMs = 0;
  rafId = requestAnimationFrame(tickReplay);
}

function resetReplay() {
  stopReplay();
  currentTime.value = bounds.value.start;
}

function stopLive() {
  liveRunning.value = false;
  liveToken++;
  if (liveTimer !== null) {
    clearTimeout(liveTimer);
    liveTimer = null;
  }
  liveHz.value = 0;
}

function resetLiveTracker() {
  tracker.reset();
  livePose.value = null;
  liveError.value = '';
}

function tareCurrentPose() {
  if (!rawActivePose.value) return;
  calError.value = '';
  const prevBias = attitudeCal.value?.gyroBias;
  const cal = computePoseCalibration(
    rawActivePose.value.q,
    zeroYawOnCal.value,
    'pose-tare',
    0,
    prevBias,
  );
  attitudeCal.value = cal;
  const text = zeroYawOnCal.value
    ? `已将当前姿态归零（安装倾角 φ ${cal.mountRollDeg.toFixed(1)}° / θ ${cal.mountPitchDeg.toFixed(1)}°，偏航偏移 ${cal.yawOffsetDeg.toFixed(1)}°）。`
    : `已校平当前水平姿态（安装倾角 φ ${cal.mountRollDeg.toFixed(1)}° / θ ${cal.mountPitchDeg.toFixed(1)}°，保留航向）。`;
  calNotice.value = text;
  emit('log', text, 'success');
}

function clearAttitudeCalibration() {
  attitudeCal.value = null;
  calNotice.value = '';
  calError.value = '';
  emit('log', '已清除姿态校准，恢复原始融合姿态显示。', 'info');
}

async function runStaticCalibration() {
  if (calibrating.value || !props.connected || props.deviceBusy) return;
  const wasRunning = liveRunning.value;
  stopReplay();
  stopLive();
  sourceMode.value = 'live';
  calibrating.value = true;
  calProgress.value = 0;
  calError.value = '';
  calNotice.value = '请水平静置设备，正在采集 20 帧静止传感器数据…';
  const token = ++calToken;
  const targetSamples = 20;
  const snapshots: SensorSnapshot[] = [];
  try {
    for (let i = 0; i < targetSamples; i++) {
      if (token !== calToken || !props.connected) return;
      const started = performance.now();
      const snap = await api.sensors();
      if (token !== calToken || !props.connected) return;
      snapshots.push(snap);
      calProgress.value = (i + 1) / targetSamples;
      if (i + 1 < targetSamples) {
        const waitMs = Math.max(25, 80 - (performance.now() - started));
        await new Promise(resolve => setTimeout(resolve, waitMs));
      }
    }
    const cal = calibrateStaticSnapshots(snapshots, {
      imuMap: [...props.imuMap] as AxisMap,
      magMap: [...props.magMap] as AxisMap,
      calibration: props.calibration,
      useMagnetometer: useMagLive.value,
      zeroYaw: zeroYawOnCal.value,
    });
    attitudeCal.value = cal;
    const nextBias: Vec3 = cal.gyroBias ?? ([...props.gyroBias] as Vec3);
    if (cal.gyroBias) emit('applyGyroBias', cal.gyroBias);
    tracker.reset();
    const lastSnap = snapshots[snapshots.length - 1];
    livePose.value = tracker.update(lastSnap, performance.now(), {
      imuMap: [...props.imuMap] as AxisMap,
      magMap: [...props.magMap] as AxisMap,
      calibration: props.calibration,
      gyroBias: nextBias,
      density: props.density,
      surfacePaOverride: props.surfacePa,
      useMagnetometer: useMagLive.value,
    });
    const biasText = cal.gyroBias
      ? `，陀螺零偏 [${cal.gyroBias.map(v => v.toFixed(2)).join(', ')}] deg/s`
      : '';
    const text = `静止姿态校准完成（${cal.samples} 帧）：安装倾角 φ ${cal.mountRollDeg.toFixed(1)}° / θ ${cal.mountPitchDeg.toFixed(1)}°${cal.zeroYaw ? `，偏航偏移 ${cal.yawOffsetDeg.toFixed(1)}°` : '，保留航向'}${biasText}。`;
    calNotice.value = text;
    emit('log', text, 'success');
    if (props.connected && !props.deviceBusy) {
      liveError.value = '';
      liveSamples = 0;
      liveRateWindowStart = 0;
      liveRunning.value = true;
      const pollId = ++liveToken;
      void pollLiveOnce(pollId);
    }
  } catch (err) {
    if (token !== calToken) return;
    const msg = err instanceof Error ? err.message : String(err);
    calError.value = `姿态校准失败：${msg}`;
    calNotice.value = '';
    emit('log', calError.value, 'error');
    if (wasRunning && props.connected && !props.deviceBusy) {
      liveRunning.value = true;
      const pollId = ++liveToken;
      void pollLiveOnce(pollId);
    }
  } finally {
    if (token === calToken) calibrating.value = false;
  }
}

async function pollLiveOnce(token: number) {
  if (!liveRunning.value || token !== liveToken) return;
  if (!props.connected) {
    stopLive();
    return;
  }
  if (props.deviceBusy) {
    liveTimer = setTimeout(() => void pollLiveOnce(token), 200);
    return;
  }
  const started = performance.now();
  try {
    const snap = await api.sensors();
    if (!liveRunning.value || token !== liveToken) return;
    const now = performance.now();
    livePose.value = tracker.update(snap, now, {
      imuMap: [...props.imuMap] as AxisMap,
      magMap: [...props.magMap] as AxisMap,
      calibration: props.calibration,
      gyroBias: [...props.gyroBias] as Vec3,
      density: props.density,
      surfacePaOverride: props.surfacePa,
      useMagnetometer: useMagLive.value,
    });
    liveError.value = '';
    liveSamples++;
    if (!liveRateWindowStart) liveRateWindowStart = now;
    const span = (now - liveRateWindowStart) / 1000;
    if (span >= 0.8) {
      liveHz.value = liveSamples / span;
      liveSamples = 0;
      liveRateWindowStart = now;
    }
    const elapsed = performance.now() - started;
    const delay = Math.max(25, 100 - elapsed);
    liveTimer = setTimeout(() => void pollLiveOnce(token), delay);
  } catch (err) {
    if (token !== liveToken) return;
    const msg = String(err);
    liveError.value = `实时读取失败：${msg}`;
    stopLive();
    emit('liveError', liveError.value);
  }
}

function toggleLive() {
  if (liveRunning.value) {
    stopLive();
    return;
  }
  if (!props.connected || props.deviceBusy) return;
  stopReplay();
  sourceMode.value = 'live';
  liveError.value = '';
  liveSamples = 0;
  liveRateWindowStart = 0;
  liveRunning.value = true;
  const token = ++liveToken;
  void pollLiveOnce(token);
}

function setView(preset: 'iso' | 'front' | 'side' | 'top') {
  if (preset === 'iso') {
    camera.azimuth = -2.42;
    camera.pitch = 0.34;
    camera.zoom = 1;
  } else if (preset === 'front') {
    camera.azimuth = -Math.PI / 2;
    camera.pitch = 0.04;
    camera.zoom = 1;
  } else if (preset === 'side') {
    camera.azimuth = Math.PI;
    camera.pitch = 0.04;
    camera.zoom = 1;
  } else {
    camera.azimuth = Math.PI;
    camera.pitch = 1.48;
    camera.zoom = 1;
  }
}

function adjustZoom(factor: number) {
  camera.zoom = Math.max(0.45, Math.min(3.2, camera.zoom * factor));
}

function onPointerDown(event: PointerEvent) {
  const el = canvasRef.value;
  if (!el) return;
  el.setPointerCapture(event.pointerId);
  dragState = {
    id: event.pointerId,
    x: event.clientX,
    y: event.clientY,
    azimuth: camera.azimuth,
    pitch: camera.pitch,
  };
}

function onPointerMove(event: PointerEvent) {
  if (!dragState || event.pointerId !== dragState.id) return;
  const dx = event.clientX - dragState.x;
  const dy = event.clientY - dragState.y;
  camera.azimuth = dragState.azimuth - dx * 0.008;
  camera.pitch = Math.max(-1.42, Math.min(1.52, dragState.pitch + dy * 0.008));
}

function onPointerUp(event: PointerEvent) {
  if (dragState && event.pointerId === dragState.id) dragState = null;
}

function onWheel(event: WheelEvent) {
  event.preventDefault();
  adjustZoom(event.deltaY < 0 ? 1.12 : 1 / 1.12);
}

// 3D math helpers for Canvas 2D projection (World = NED: +X North, +Y East, +Z Down/Depth)
type V3 = [number, number, number];
const vSub = (a: V3, b: V3): V3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const vAdd = (a: V3, b: V3): V3 => [a[0] + b[0], a[1] + b[1], a[2] + b[2]];
const vDot = (a: V3, b: V3) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const vCross = (a: V3, b: V3): V3 => [
  a[1] * b[2] - a[2] * b[1],
  a[2] * b[0] - a[0] * b[2],
  a[0] * b[1] - a[1] * b[0],
];
const vNorm = (a: V3): V3 => {
  const n = Math.hypot(a[0], a[1], a[2]);
  return n > 1e-12 ? [a[0] / n, a[1] / n, a[2] / n] : [0, 0, 0];
};

function shadeHex(rgb: [number, number, number], intensity: number, alpha = 1): string {
  const k = Math.max(0.2, Math.min(1.25, intensity));
  const r = Math.min(255, Math.round(rgb[0] * k));
  const g = Math.min(255, Math.round(rgb[1] * k));
  const b = Math.min(255, Math.round(rgb[2] * k));
  return alpha < 1 ? `rgba(${r},${g},${b},${alpha})` : `rgb(${r},${g},${b})`;
}

function renderScene() {
  const canvas = canvasRef.value;
  if (!canvas) return;
  const ctx = canvas.getContext('2d');
  if (!ctx) return;

  const dpr = Math.min(window.devicePixelRatio || 1, 2);
  const w = Math.max(260, Math.floor(canvasSize.width));
  const h = Math.max(240, Math.floor(canvasSize.height));
  if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
    canvas.width = Math.round(w * dpr);
    canvas.height = Math.round(h * dpr);
  }
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);

  const dark = props.dark;
  const bgTop = dark ? '#17211d' : '#f4f8fb';
  const bgWater = dark ? '#122229' : '#e4f1f8';
  const ink = dark ? '#d5e0d9' : '#2d3b34';
  const muted = dark ? '#90a49b' : '#5e7068';
  const gridStroke = dark ? 'rgba(130, 178, 198, 0.22)' : 'rgba(42, 120, 168, 0.2)';
  const surfaceFill = dark ? 'rgba(56, 152, 204, 0.14)' : 'rgba(52, 152, 219, 0.13)';
  const surfaceEdge = dark ? 'rgba(102, 196, 238, 0.55)' : 'rgba(37, 122, 184, 0.5)';

  // Reserve a slim right-side 2D depth gauge strip
  const gaugeWidth = w < 420 ? 54 : 68;
  const viewW = w - gaugeWidth;

  const bgGrad = ctx.createLinearGradient(0, 0, 0, h);
  bgGrad.addColorStop(0, bgTop);
  bgGrad.addColorStop(0.28, bgTop);
  bgGrad.addColorStop(1, bgWater);
  ctx.fillStyle = bgGrad;
  ctx.fillRect(0, 0, w, h);

  const pose = activePose.value;
  const q = pose ? pose.q : [1, 0, 0, 0];
  const rawDepth = pose?.depthM ?? 0;
  const maxDepth = Math.max(peakDepth.value, Math.ceil(Math.max(rawDepth, 0) * 1.15));
  const depthClamped = Number.isFinite(rawDepth) ? rawDepth : 0;

  // Camera setup in NED (+Z downward)
  const targetZ = followDepth.value ? depthClamped : maxDepth * 0.48;
  const target: V3 = [0, 0, targetZ];
  const baseSpan = followDepth.value ? Math.max(1.5, maxDepth * 0.28) : Math.max(3.2, maxDepth * 0.68);
  const camDist = (baseSpan * 2.15) / camera.zoom;
  const cosP = Math.cos(camera.pitch);
  const sinP = Math.sin(camera.pitch);
  const camPos: V3 = [
    camDist * cosP * Math.cos(camera.azimuth),
    camDist * cosP * Math.sin(camera.azimuth),
    targetZ - camDist * sinP,
  ];
  const forward = vNorm(vSub(target, camPos));
  const right = vNorm(vCross(forward, [0, 0, -1]));
  const screenUp = vNorm(vCross(right, forward));
  const focal = Math.min(viewW, h) * 1.28;
  const cx = viewW * 0.5;
  const cy = h * 0.5;

  const project = (p: V3): { x: number; y: number; z: number } | null => {
    const rel = vSub(p, camPos);
    const cz = vDot(rel, forward);
    if (cz <= 0.05) return null;
    const rx = vDot(rel, right);
    const ry = vDot(rel, screenUp);
    return { x: cx + (rx / cz) * focal, y: cy - (ry / cz) * focal, z: cz };
  };

  const drawSegment = (a: V3, b: V3, color: string, width = 1.2, dash: number[] = []) => {
    const pa = project(a);
    const pb = project(b);
    if (!pa || !pb) return;
    ctx.save();
    ctx.strokeStyle = color;
    ctx.lineWidth = width;
    if (dash.length) ctx.setLineDash(dash);
    ctx.beginPath();
    ctx.moveTo(pa.x, pa.y);
    ctx.lineTo(pb.x, pb.y);
    ctx.stroke();
    ctx.restore();
  };

  const drawLabel = (p: V3, text: string, color: string, dx = 6, dy = 4, font = '11px "Segoe UI","Microsoft YaHei",sans-serif') => {
    const pp = project(p);
    if (!pp) return;
    ctx.save();
    ctx.font = font;
    ctx.fillStyle = color;
    ctx.fillText(text, pp.x + dx, pp.y + dy);
    ctx.restore();
  };

  // 1. Water surface plane at Z = 0 m
  const halfGrid = Math.max(1.2, maxDepth * 0.28);
  const corners: V3[] = [
    [-halfGrid, -halfGrid, 0],
    [halfGrid, -halfGrid, 0],
    [halfGrid, halfGrid, 0],
    [-halfGrid, halfGrid, 0],
  ];
  const projectedCorners = corners.map(project);
  if (projectedCorners.every(Boolean)) {
    ctx.save();
    ctx.fillStyle = surfaceFill;
    ctx.strokeStyle = surfaceEdge;
    ctx.lineWidth = 1.2;
    ctx.beginPath();
    projectedCorners.forEach((pt, idx) => {
      if (idx === 0) ctx.moveTo(pt!.x, pt!.y);
      else ctx.lineTo(pt!.x, pt!.y);
    });
    ctx.closePath();
    ctx.fill();
    ctx.stroke();
    ctx.restore();
  }
  const gridSteps = 4;
  for (let i = -gridSteps; i <= gridSteps; i++) {
    const k = (i / gridSteps) * halfGrid;
    drawSegment([k, -halfGrid, 0], [k, halfGrid, 0], gridStroke, 0.9);
    drawSegment([-halfGrid, k, 0], [halfGrid, k, 0], gridStroke, 0.9);
  }
  drawLabel([-halfGrid, halfGrid, 0], '水面 Z = 0 m', surfaceEdge, 4, -5);

  // 2. World NED coordinate axes at origin (0, 0, 0)
  const axisLen = halfGrid * 0.72;
  drawSegment([0, 0, 0], [axisLen, 0, 0], '#d95926', 1.8);
  drawLabel([axisLen, 0, 0], '+X 北', '#d95926', 4, 3);
  drawSegment([0, 0, 0], [0, axisLen, 0], '#1baf7a', 1.8);
  drawLabel([0, axisLen, 0], '+Y 东', '#1baf7a', 4, 3);

  // Vertical Z-axis pointing straight DOWN (underwater depth)
  const zAxisColor = dark ? '#5eb3f6' : '#2271b3';
  drawSegment([0, 0, 0], [0, 0, maxDepth], zAxisColor, 2.0);
  // Arrowhead at bottom of Z-axis
  const arrowSize = Math.max(0.12, maxDepth * 0.032);
  drawSegment([0, 0, maxDepth], [arrowSize * 0.6, 0, maxDepth - arrowSize], zAxisColor, 1.8);
  drawSegment([0, 0, maxDepth], [-arrowSize * 0.6, 0, maxDepth - arrowSize], zAxisColor, 1.8);
  drawLabel([0, 0, maxDepth], `+Z 深度 (${maxDepth} m ↓)`, zAxisColor, 8, 4, '600 11px "Segoe UI","Microsoft YaHei",sans-serif');

  // Depth ticks along Z-axis
  const tickStep = maxDepth <= 6 ? 1 : maxDepth <= 15 ? 2 : maxDepth <= 30 ? 5 : 10;
  const tickLen = halfGrid * 0.08;
  for (let z = tickStep; z < maxDepth; z += tickStep) {
    drawSegment([-tickLen, 0, z], [tickLen, 0, z], zAxisColor, 1.1);
    drawLabel([tickLen, 0, z], `${z} m`, muted, 5, 3);
  }

  // Subtle horizontal depth ring around cylinder's current depth plane
  const ringR = halfGrid * 0.36;
  const ringSegs = 28;
  const ringColor = dark ? 'rgba(102, 183, 128, 0.38)' : 'rgba(54, 139, 80, 0.35)';
  for (let i = 0; i < ringSegs; i++) {
    const a0 = (i / ringSegs) * Math.PI * 2;
    const a1 = ((i + 1) / ringSegs) * Math.PI * 2;
    drawSegment(
      [Math.cos(a0) * ringR, Math.sin(a0) * ringR, depthClamped],
      [Math.cos(a1) * ringR, Math.sin(a1) * ringR, depthClamped],
      ringColor,
      1.1,
      [3, 3],
    );
  }
  // Highlight vertical descent line from water surface (0,0,0) to cylinder center (0,0,depth)
  drawSegment([0, 0, 0], [0, 0, depthClamped], dark ? '#66b780' : '#368b50', 2.4);

  // 3. Build shaded 3D cuboid centered at (0, 0, depthClamped)
  const center: V3 = [0, 0, depthClamped];
  const boxUnit = followDepth.value ? Math.max(0.18, maxDepth * 0.048) : Math.max(0.24, maxDepth * 0.056);
  const hx = boxUnit * 1.15; // length along +Xb (front/heading)
  const hy = boxUnit * 0.72; // width along Yb
  const hz = boxUnit * 1.55; // height along Zb (vertical when level)
  const lightDir = vNorm([-0.45, -0.35, -0.82]); // light coming from upper-front-left (negative Z is up)

  const toWorld = (local: V3): V3 => vAdd(center, bodyToNed(q, local));

  interface Face {
    pts: { x: number; y: number }[];
    depth: number;
    fill: string;
    stroke: string;
  }
  const faces: Face[] = [];
  const frontRgb: [number, number, number] = [232, 102, 48];
  const backRgb: [number, number, number] = dark ? [88, 134, 120] : [68, 116, 102];
  const sideRgb: [number, number, number] = dark ? [102, 158, 140] : [82, 140, 122];
  const topRgb: [number, number, number] = dark ? [96, 198, 146] : [54, 158, 104];
  const bottomRgb: [number, number, number] = dark ? [84, 100, 114] : [68, 82, 94];

  const cuboidFaces: { verts: V3[]; normalBody: V3; rgb: [number, number, number] }[] = [
    // +X front face (orange)
    { verts: [[hx, -hy, -hz], [hx, hy, -hz], [hx, hy, hz], [hx, -hy, hz]], normalBody: [1, 0, 0], rgb: frontRgb },
    // -X back face
    { verts: [[-hx, hy, -hz], [-hx, -hy, -hz], [-hx, -hy, hz], [-hx, hy, hz]], normalBody: [-1, 0, 0], rgb: backRgb },
    // +Y left side face
    { verts: [[hx, hy, -hz], [-hx, hy, -hz], [-hx, hy, hz], [hx, hy, hz]], normalBody: [0, 1, 0], rgb: sideRgb },
    // -Y right side face
    { verts: [[-hx, -hy, -hz], [hx, -hy, -hz], [hx, -hy, hz], [-hx, -hy, hz]], normalBody: [0, -1, 0], rgb: sideRgb },
    // +Z top face (emerald green)
    { verts: [[-hx, -hy, hz], [hx, -hy, hz], [hx, hy, hz], [-hx, hy, hz]], normalBody: [0, 0, 1], rgb: topRgb },
    // -Z bottom face
    { verts: [[-hx, hy, -hz], [hx, hy, -hz], [hx, -hy, -hz], [-hx, -hy, -hz]], normalBody: [0, 0, -1], rgb: bottomRgb },
  ];

  const edgeStroke = dark ? 'rgba(220, 240, 230, 0.55)' : 'rgba(28, 48, 38, 0.45)';
  for (const def of cuboidFaces) {
    const worldVerts = def.verts.map(toWorld);
    const proj = worldVerts.map(project);
    if (proj.some(p => !p)) continue;
    const normal = vNorm(bodyToNed(q, def.normalBody));
    const centroid: V3 = [
      (worldVerts[0][0] + worldVerts[1][0] + worldVerts[2][0] + worldVerts[3][0]) * 0.25,
      (worldVerts[0][1] + worldVerts[1][1] + worldVerts[2][1] + worldVerts[3][1]) * 0.25,
      (worldVerts[0][2] + worldVerts[1][2] + worldVerts[2][2] + worldVerts[3][2]) * 0.25,
    ];
    const toCam = vNorm(vSub(camPos, centroid));
    if (vDot(normal, toCam) < -0.02) continue;
    const diff = Math.max(0, vDot(normal, lightDir));
    const intensity = 0.46 + 0.64 * diff;
    const depthAvg = (proj[0]!.z + proj[1]!.z + proj[2]!.z + proj[3]!.z) * 0.25;
    faces.push({
      pts: proj.map(p => ({ x: p!.x, y: p!.y })),
      depth: depthAvg,
      fill: shadeHex(def.rgb, intensity),
      stroke: edgeStroke,
    });
  }

  faces.sort((a, b) => b.depth - a.depth);
  for (const face of faces) {
    ctx.beginPath();
    face.pts.forEach((pt, idx) => {
      if (idx === 0) ctx.moveTo(pt.x, pt.y);
      else ctx.lineTo(pt.x, pt.y);
    });
    ctx.closePath();
    ctx.fillStyle = face.fill;
    ctx.fill();
    ctx.strokeStyle = face.stroke;
    ctx.lineWidth = 1.1;
    ctx.stroke();
  }

  // Heading marker on top face (+X_body direction arrow)
  const topNormal = vNorm(bodyToNed(q, [0, 0, 1]));
  const topCenter = toWorld([0, 0, hz]);
  if (vDot(topNormal, vNorm(vSub(camPos, topCenter))) > -0.02) {
    const tail = toWorld([-hx * 0.45, 0, hz]);
    const tip = toWorld([hx * 0.72, 0, hz]);
    const wingL = toWorld([hx * 0.28, hy * 0.36, hz]);
    const wingR = toWorld([hx * 0.28, -hy * 0.36, hz]);
    drawSegment(tail, tip, '#ffffff', 2.0);
    drawSegment(tip, wingL, '#ffffff', 1.8);
    drawSegment(tip, wingR, '#ffffff', 1.8);
  }

  // Optional body-fixed coordinate axes triad
  if (showBodyAxes.value) {
    const bLen = hz * 1.48;
    const xEnd = toWorld([bLen, 0, 0]);
    const yEnd = toWorld([0, bLen, 0]);
    const zEnd = toWorld([0, 0, bLen]);
    drawSegment(center, xEnd, '#eb6834', 2.1);
    drawLabel(xEnd, 'Xb', '#eb6834', 4, 3);
    drawSegment(center, yEnd, '#1baf7a', 2.1);
    drawLabel(yEnd, 'Yb', '#1baf7a', 4, 3);
    drawSegment(center, zEnd, '#3987e5', 2.1);
    drawLabel(zEnd, 'Zb(顶)', '#3987e5', 4, 3);
  }

  // Current depth badge cleanly offset to the right of the cylinder in screen space
  const depthText = pose?.depthM !== null && pose?.depthM !== undefined ? `Z = ${pose.depthM.toFixed(2)} m` : 'Z = —';
  const cylCenterProj = project(center);
  if (cylCenterProj) {
    const labelX = Math.min(viewW - 92, cylCenterProj.x + 56);
    const labelY = cylCenterProj.y;
    ctx.save();
    ctx.strokeStyle = dark ? 'rgba(102, 183, 128, 0.7)' : 'rgba(54, 139, 80, 0.7)';
    ctx.lineWidth = 1.2;
    ctx.setLineDash([3, 2]);
    ctx.beginPath();
    ctx.moveTo(cylCenterProj.x + 18, labelY);
    ctx.lineTo(labelX - 4, labelY);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.font = '600 12px "Segoe UI","Microsoft YaHei",sans-serif';
    const tw = ctx.measureText(depthText).width;
    ctx.fillStyle = dark ? 'rgba(24, 34, 29, 0.88)' : 'rgba(255, 255, 255, 0.9)';
    ctx.strokeStyle = dark ? '#3f5248' : '#c8d6cf';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.roundRect(labelX - 4, labelY - 11, tw + 12, 22, 5);
    ctx.fill();
    ctx.stroke();
    ctx.fillStyle = ink;
    ctx.fillText(depthText, labelX + 2, labelY + 4);
    ctx.restore();
  }

  // 4. Right-hand 2D vertical depth ruler (Z pointing strictly downward)
  const gx = viewW;
  ctx.save();
  ctx.fillStyle = dark ? 'rgba(22, 28, 25, 0.84)' : 'rgba(255, 255, 255, 0.82)';
  ctx.fillRect(gx, 0, gaugeWidth, h);
  ctx.strokeStyle = dark ? '#354039' : '#d8e0dc';
  ctx.lineWidth = 1;
  ctx.beginPath();
  ctx.moveTo(gx + 0.5, 0);
  ctx.lineTo(gx + 0.5, h);
  ctx.stroke();

  const padTop = 34;
  const padBot = 24;
  const trackH = Math.max(40, h - padTop - padBot);
  const trackX = gx + 14;
  ctx.fillStyle = muted;
  ctx.font = '600 11px "Segoe UI","Microsoft YaHei",sans-serif';
  ctx.fillText('深度 Z↓', gx + 8, 18);

  // Depth bar track
  ctx.strokeStyle = dark ? '#3b4a43' : '#c6d4ce';
  ctx.lineWidth = 3;
  ctx.lineCap = 'round';
  ctx.beginPath();
  ctx.moveTo(trackX, padTop);
  ctx.lineTo(trackX, padTop + trackH);
  ctx.stroke();

  const frac = Math.max(0, Math.min(1, depthClamped / maxDepth));
  const curY = padTop + frac * trackH;
  ctx.strokeStyle = dark ? '#66b780' : '#368b50';
  ctx.lineWidth = 3;
  ctx.beginPath();
  ctx.moveTo(trackX, padTop);
  ctx.lineTo(trackX, curY);
  ctx.stroke();

  // Gauge ticks
  ctx.font = '10px "Segoe UI","Microsoft YaHei",sans-serif';
  ctx.fillStyle = muted;
  for (let z = 0; z <= maxDepth; z += tickStep) {
    const ty = padTop + (z / maxDepth) * trackH;
    ctx.strokeStyle = dark ? '#556960' : '#9ab0a7';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(trackX - 4, ty);
    ctx.lineTo(trackX + 4, ty);
    ctx.stroke();
    ctx.fillText(`${z}m`, trackX + 8, ty + 3);
  }

  // Live pointer triangle on gauge
  ctx.fillStyle = '#eb6834';
  ctx.beginPath();
  ctx.moveTo(trackX + 2, curY);
  ctx.lineTo(trackX - 7, curY - 5);
  ctx.lineTo(trackX - 7, curY + 5);
  ctx.closePath();
  ctx.fill();
  ctx.restore();

  // Subtle corner hint
  ctx.save();
  ctx.font = '11px "Segoe UI","Microsoft YaHei",sans-serif';
  ctx.fillStyle = muted;
  ctx.fillText('拖拽旋转视角 · 滚轮缩放 · 橙色正面=+Xb · 绿顶=+Zb', 12, h - 10);
  ctx.restore();
}

watch(
  () => props.result,
  next => {
    stopReplay();
    if (next) {
      currentTime.value = resultTimeBounds(next).start;
      if (!liveRunning.value) sourceMode.value = 'replay';
    }
    renderScene();
  },
  { immediate: true },
);

watch(
  () => props.connected,
  isConnected => {
    if (!isConnected) {
      if (liveRunning.value) stopLive();
      if (calibrating.value) {
        calToken++;
        calibrating.value = false;
      }
    }
  },
);

watch(
  [activePose, () => props.dark, () => props.depthSeries, followDepth, showBodyAxes, () => camera.azimuth, () => camera.pitch, () => camera.zoom, sourceMode, attitudeCal],
  () => renderScene(),
  { deep: true },
);

onMounted(() => {
  if (wrapRef.value) {
    const updateSize = () => {
      if (!wrapRef.value) return;
      const rect = wrapRef.value.getBoundingClientRect();
      if (rect.width > 0 && rect.height > 0) {
        canvasSize = { width: rect.width, height: rect.height };
        renderScene();
      }
    };
    resizeObserver = new ResizeObserver(updateSize);
    resizeObserver.observe(wrapRef.value);
    updateSize();
  }
  renderScene();
});

onUnmounted(() => {
  calToken++;
  calibrating.value = false;
  stopReplay();
  stopLive();
  resizeObserver?.disconnect();
});
</script>

<template>
  <section class="card analysis-card descent-card" data-descent-viewer="true">
    <div class="analysis-heading descent-header">
      <div class="section-title">
        <Compass :size="19" />
        <strong>3D 下落位置与姿态</strong>
        <span class="subtle-tag">{{ statusTag }}</span>
      </div>
      <div class="descent-mode-switch" role="tablist" aria-label="3D 显示数据源">
        <button
          role="tab"
          :aria-selected="sourceMode === 'replay'"
          :class="{ active: sourceMode === 'replay' }"
          @click="sourceMode = 'replay'"
        >
          离线回放
        </button>
        <button
          role="tab"
          :aria-selected="sourceMode === 'live'"
          :class="{ active: sourceMode === 'live' }"
          @click="stopReplay(); sourceMode = 'live'"
        >
          <Radio :size="14" />联机实时
        </button>
      </div>
    </div>

    <p class="analysis-description">
      世界坐标采用 NED（+X 北、+Y 东、<strong>+Z 朝下代表下水深度</strong>），水平位置固定于原点，长方体实时反映深度与三维姿态。
    </p>

    <div class="descent-toolbar">
      <div class="descent-view-buttons">
        <button class="secondary" type="button" @click="setView('iso')">3D 透视</button>
        <button class="secondary" type="button" @click="setView('front')">正视 X-Z</button>
        <button class="secondary" type="button" @click="setView('side')">侧视 Y-Z</button>
        <button class="secondary" type="button" @click="setView('top')">俯视 X-Y</button>
        <button class="secondary" type="button" title="放大" aria-label="放大视角" @click="adjustZoom(1.2)">
          <ZoomIn :size="15" />
        </button>
        <button class="secondary" type="button" title="缩小" aria-label="缩小视角" @click="adjustZoom(1 / 1.2)">
          <ZoomOut :size="15" />
        </button>
      </div>
      <div class="descent-toggles">
        <label class="descent-check"><input v-model="followDepth" type="checkbox" />镜头跟随深度</label>
        <label class="descent-check"><input v-model="showBodyAxes" type="checkbox" />显示体坐标轴</label>
      </div>
    </div>

    <div ref="wrapRef" class="descent-stage">
      <canvas
        ref="canvasRef"
        class="descent-canvas"
        aria-label="长方体三维下落深度与姿态视图"
        @pointerdown="onPointerDown"
        @pointermove="onPointerMove"
        @pointerup="onPointerUp"
        @pointercancel="onPointerUp"
        @wheel="onWheel"
      ></canvas>
      <div v-if="sourceMode === 'replay' && !result" class="descent-empty-overlay">
        <span>先运行下方的“运行数据分析”（或载入合成验证示例），即可按时间轴 3D 回放下落深度与姿态。</span>
      </div>
      <div v-else-if="sourceMode === 'live' && !connected" class="descent-empty-overlay">
        <span>请先在右侧通过 USB 转串口连接设备，再点击下方“开始实时监测”。</span>
      </div>
    </div>

    <div class="descent-readouts">
      <div class="descent-metric">
        <span>下水深度 Z↓</span>
        <strong data-descent-depth>{{ activePose?.depthM !== null && activePose?.depthM !== undefined ? `${activePose.depthM.toFixed(2)} m` : '—' }}</strong>
      </div>
      <div class="descent-metric">
        <span>横滚 φ</span>
        <strong>{{ activePose ? `${fmt(activePose.rollDeg, 1)}°` : '—' }}</strong>
      </div>
      <div class="descent-metric">
        <span>俯仰 θ</span>
        <strong>{{ activePose ? `${fmt(activePose.pitchDeg, 1)}°` : '—' }}</strong>
      </div>
      <div class="descent-metric">
        <span>偏航 ψ / 航向</span>
        <strong>{{ activePose ? `${fmt(activePose.yawDeg, 1)}° / ${fmt(activePose.headingCwDeg, 0)}°` : '—' }}</strong>
      </div>
      <div class="descent-metric">
        <span>{{ sourceMode === 'live' ? '采样 / 压力' : '回放时间 / 压力' }}</span>
        <strong>
          <template v-if="sourceMode === 'live'">
            {{ liveRunning && liveHz > 0 ? `${liveHz.toFixed(1)} Hz` : '待机' }} · {{ activePose?.pressurePa ? `${Math.round(activePose.pressurePa)} Pa` : '—' }}
          </template>
          <template v-else>
            {{ activePose ? `${activePose.timeS.toFixed(2)} s` : '—' }} · {{ activePose?.pressurePa ? `${Math.round(activePose.pressurePa)} Pa` : '—' }}
          </template>
        </strong>
      </div>
    </div>

    <div v-if="sourceMode === 'replay'" class="descent-controls">
      <div class="descent-transport">
        <button class="soft-button" type="button" :disabled="!result || replayDuration <= 0" @click="togglePlay">
          <Pause v-if="playing" :size="16" /><Play v-else :size="16" />{{ playing ? '暂停回放' : '播放回放' }}
        </button>
        <button class="secondary" type="button" :disabled="!result" @click="resetReplay">
          <RotateCcw :size="15" />回到起点
        </button>
        <button class="secondary" type="button" :disabled="!rawActivePose" title="以当前时间点姿态作为 0°/0° 参考（SO(3) 校平）" @click="tareCurrentPose">
          <Crosshair :size="15" />当前姿态归零
        </button>
        <button v-if="attitudeCal" class="text-button" type="button" @click="clearAttitudeCalibration">
          <X :size="14" />清除姿态校准
        </button>
        <label class="descent-speed">
          <span>倍速</span>
          <select v-model.number="speed" :disabled="!result">
            <option :value="0.25">0.25×</option>
            <option :value="0.5">0.5×</option>
            <option :value="1">1×</option>
            <option :value="2">2×</option>
            <option :value="4">4×</option>
          </select>
        </label>
        <label class="descent-check"><input v-model="loop" type="checkbox" :disabled="!result" />循环播放</label>
      </div>
      <div v-if="result" class="descent-timeline">
        <input
          v-model.number="currentTime"
          type="range"
          :min="bounds.start"
          :max="Math.max(bounds.start + 0.01, bounds.end)"
          step="0.01"
          aria-label="回放时间轴"
        />
        <span class="descent-time-text">
          {{ currentTime.toFixed(2) }} s / {{ bounds.end.toFixed(2) }} s · 段 {{ activePose?.segment ?? '—' }}
        </span>
      </div>
      <p v-if="result && !depthAvailable" class="descent-note">
        当前会话缺少有效压力/02BA01 校准数据，长方体仅展示三维姿态，深度保持在 Z = 0 m。
      </p>
      <p v-else-if="result?.meta.simulated" class="descent-note">
        当前为模拟/合成数据演示（水密度 {{ density }} kg/m³），不代表真实设备实测深度或姿态。
      </p>
      <div v-if="attitudeCal" class="descent-cal-banner">
        <span>
          已应用姿态校准（安装倾角 φ {{ fmt(attitudeCal.mountRollDeg, 1) }}° / θ {{ fmt(attitudeCal.mountPitchDeg, 1) }}°{{ attitudeCal.zeroYaw ? `，偏航偏移 ${fmt(attitudeCal.yawOffsetDeg, 1)}°` : '，保留航向' }}）— 仅影响 3D 回放展示，不修改分析 CSV。
        </span>
      </div>
    </div>

    <div v-else class="descent-controls">
      <div class="descent-transport">
        <button
          class="soft-button"
          type="button"
          :disabled="!connected || deviceBusy || calibrating"
          :title="!connected ? '请先在右侧连接设备' : deviceBusy ? '请等待当前设备操作完成' : ''"
          @click="toggleLive"
        >
          <Pause v-if="liveRunning" :size="16" /><Radio v-else :size="16" />{{ liveRunning ? '停止实时监测' : '开始实时监测' }}
        </button>
        <button
          class="soft-button"
          type="button"
          :disabled="!connected || deviceBusy || calibrating"
          title="水平静置设备约 2 秒，自动估计三轴陀螺零偏并校平安装倾角"
          @click="runStaticCalibration"
        >
          <Crosshair :size="16" />{{ calibrating ? `正在校准 ${Math.round(calProgress * 100)}%…` : '静止姿态校准' }}
        </button>
        <button
          class="secondary"
          type="button"
          :disabled="!rawActivePose || calibrating"
          title="以当前融合姿态作为参考零位"
          @click="tareCurrentPose"
        >
          当前姿态归零
        </button>
        <button class="secondary" type="button" :disabled="!livePose || calibrating" @click="resetLiveTracker">
          <RotateCcw :size="15" />重置融合姿态
        </button>
        <button v-if="attitudeCal" class="text-button" type="button" :disabled="calibrating" @click="clearAttitudeCalibration">
          <X :size="14" />清除校准
        </button>
        <label class="descent-check"><input v-model="useMagLive" type="checkbox" :disabled="calibrating" />融合地磁航向</label>
        <label class="descent-check"><input v-model="zeroYawOnCal" type="checkbox" :disabled="calibrating" />校准同时归零偏航</label>
      </div>
      <div v-if="attitudeCal || calNotice || calError" class="descent-cal-banner" :class="{ error: !!calError }">
        <span v-if="calError">{{ calError }}</span>
        <span v-else-if="calNotice">{{ calNotice }}</span>
        <span v-else-if="attitudeCal">
          已应用姿态校准（安装倾角 φ {{ fmt(attitudeCal.mountRollDeg, 1) }}° / θ {{ fmt(attitudeCal.mountPitchDeg, 1) }}°{{ attitudeCal.zeroYaw ? `，偏航偏移 ${fmt(attitudeCal.yawOffsetDeg, 1)}°` : '，保留航向' }}{{ attitudeCal.gyroBias ? `，陀螺零偏 [${attitudeCal.gyroBias.map(v => fmt(v, 2)).join(', ')}] deg/s` : '' }}）— 仅校正显示与零偏，不修改设备或原始日志。
        </span>
      </div>
      <p class="descent-note">
        联机模式约 10 Hz 轮询设备 <code>sensors</code>（按当前固件 ±16 g / ±2000 deg/s / 0.15 µT、轴映射、水面基准 {{ surfacePa }} Pa 与水密度 {{ density }} kg/m³ 计算）。若放置水平时偏斜，可水平静置点击“静止姿态校准”；若转动方向相反，请核对下方“2. 安装轴与坐标约定”。
      </p>
      <p v-if="liveError" class="descent-note descent-error" role="alert">{{ liveError }}</p>
      <ul v-else-if="livePose?.warnings.length" class="descent-warnings">
        <li v-for="warning in livePose.warnings" :key="warning">{{ warning }}</li>
      </ul>
    </div>
  </section>
</template>
