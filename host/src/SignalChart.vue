<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, watch } from 'vue';
import { Download, Table2, ChartLine, MoveHorizontal } from 'lucide-vue-next';
import type { Point, Series } from './api';

const props = defineProps<{ series: Series[]; title: string; from: number; to: number; dark: boolean; simulated: boolean; session: number | null; utcStartMs: number | null; gaps?: number[] }>();
const canvas = ref<HTMLCanvasElement>();
const table = ref(false), textured = ref(true), tablePage = ref(0), hoverTime = ref<number | null>(null);
const hoverPosition = ref(50);
const limit = 2000;
function reduce(points: Point[]): Point[] {
  if (points.length <= limit) return points;
  const result: Point[] = [points[0]];
  const bucket = Math.ceil((points.length - 2) / 998);
  for (let first = 1; first < points.length - 1; first += bucket) {
    const last = Math.min(points.length - 1, first + bucket);
    let min = first, max = first;
    for (let i = first + 1; i < last; i++) { if (points[i].value < points[min].value) min = i; if (points[i].value > points[max].value) max = i; }
    result.push(points[Math.min(min, max)]);
    if (min !== max) result.push(points[Math.max(min, max)]);
  }
  result.push(points[points.length - 1]);
  return result;
}
const visible = computed(() => props.series.map(s => ({ ...s, points: reduce(s.points.filter(p => Number.isFinite(p.time) && Number.isFinite(p.value) && p.time >= props.from && p.time <= props.to).sort((a, b) => a.time - b.time)) })));
const count = computed(() => visible.value.reduce((total, s) => total + s.points.length, 0));
const unit = computed(() => props.series[0]?.unit ?? '');
const utcLabel = computed(() => props.utcStartMs === null || !Number.isFinite(props.utcStartMs) ? '无 UTC 锚点' : new Date(props.utcStartMs).toISOString().slice(0, 19) + 'Z（粗略）');
function utcAt(time: number | null): string | null {
  if (props.utcStartMs === null || !Number.isFinite(props.utcStartMs) || time === null || !Number.isFinite(time) || time < 0 || time > 600) return null;
  return new Date(props.utcStartMs + time * 1000).toISOString().slice(0, 19) + 'Z（粗略）';
}
function nearest(points: Point[], time: number): Point | undefined {
  if (!points.length) return undefined;
  let low = 0, high = points.length - 1;
  while (low < high) { const mid = (low + high) >>> 1; if (points[mid].time < time) low = mid + 1; else high = mid; }
  return low > 0 && Math.abs(points[low - 1].time - time) < Math.abs(points[low].time - time) ? points[low - 1] : points[low];
}
const hovered = computed(() => hoverTime.value === null ? [] : visible.value.map((s, index) => ({ label: s.label, index, point: nearest(s.points, hoverTime.value!) })));
const tableTimes = computed(() => Array.from(new Set(visible.value.flatMap(s => s.points.map(p => p.time)))).sort((a, b) => a - b));
const tablePages = computed(() => Math.max(1, Math.ceil(tableTimes.value.length / 25)));
const tableRows = computed(() => tableTimes.value.slice(tablePage.value * 25, (tablePage.value + 1) * 25).map(time => ({ time, values: visible.value.map(s => {
  const point = nearest(s.points, time); return point && Math.abs(point.time - time) < 1e-7 ? point.value : null;
}) })));
const number = (value: number) => Number.isInteger(value) && Math.abs(value) < 1e6 ? String(value) : Math.abs(value) >= 1e6 ? value.toExponential(2) : value.toFixed(Math.abs(value) < 10 ? 3 : 2);
const plot = { left: 84, right: 100, top: 54, bottom: 54 };
function selectTime(time: number) {
  const base = visible.value.find(s => s.points.length)?.points;
  hoverTime.value = base ? nearest(base, time)?.time ?? null : null;
  if (hoverTime.value !== null) hoverPosition.value = Math.max(20, Math.min(80, (hoverTime.value - props.from) / Math.max(1e-9, props.to - props.from) * 100));
  draw();
}
function pointer(event: PointerEvent) {
  const rect = canvas.value?.getBoundingClientRect(); if (!rect) return;
  const fraction = Math.max(0, Math.min(1, (event.clientX - rect.left - plot.left) / (rect.width - plot.left - plot.right)));
  selectTime(props.from + fraction * (props.to - props.from));
}
function keyboard(event: KeyboardEvent) {
  if (!['ArrowLeft', 'ArrowRight', 'Home', 'End'].includes(event.key)) return;
  event.preventDefault();
  const points = visible.value.find(s => s.points.length)?.points; if (!points?.length) return;
  let i = hoverTime.value === null ? 0 : points.findIndex(p => p.time >= hoverTime.value!);
  if (event.key === 'Home') i = 0; else if (event.key === 'End') i = points.length - 1;
  else i = Math.max(0, Math.min(points.length - 1, i + (event.key === 'ArrowRight' ? 1 : -1)));
  selectTime(points[i].time);
}
function draw(withHover = true) {
  const el = canvas.value; if (!el) return;
  const rect = el.getBoundingClientRect(); if (rect.width < 1) return;
  const ratio = Math.min(window.devicePixelRatio || 1, 2), w = rect.width, h = rect.height;
  el.width = Math.round(w * ratio); el.height = Math.round(h * ratio);
  const ctx = el.getContext('2d'); if (!ctx) return;
  ctx.scale(ratio, ratio);
  const style = getComputedStyle(el);
  const ink = style.getPropertyValue('--chart-ink').trim(), grid = style.getPropertyValue('--chart-grid').trim();
  const surface = style.getPropertyValue('--chart-surface').trim();
  const colors = [1, 2, 3].map(slot => style.getPropertyValue(`--series-${slot}`).trim());
  ctx.fillStyle = surface; ctx.fillRect(0, 0, w, h);
  ctx.font = '14px "Segoe UI", "Microsoft YaHei", sans-serif'; ctx.fillStyle = ink; ctx.textAlign = 'left';
  ctx.fillText(`${props.title} · ${unit.value}`, plot.left, 23);
  ctx.textAlign = 'right'; ctx.font = '12px "Segoe UI", sans-serif';
  ctx.fillText(`${props.simulated ? '模拟数据 · ' : ''}会话 ${props.session ?? '—'}`, w - 16, 23);
  const pw = w - plot.left - plot.right, ph = h - plot.top - plot.bottom;
  const values = visible.value.flatMap(s => s.points.map(p => p.value));
  let min = values.length ? Math.min(...values) : -1, max = values.length ? Math.max(...values) : 1;
  const span = max - min || Math.max(Math.abs(max) * 0.1, 1); min -= span * 0.08; max += span * 0.08;
  const x = (t: number) => plot.left + (t - props.from) / Math.max(1e-9, props.to - props.from) * pw;
  const y = (v: number) => plot.top + (max - v) / (max - min) * ph;
  ctx.font = '13px "Segoe UI", sans-serif';
  for (let i = 0; i <= 4; i++) {
    const py = plot.top + ph * i / 4;
    ctx.strokeStyle = grid; ctx.lineWidth = 1; ctx.beginPath(); ctx.moveTo(plot.left, py); ctx.lineTo(w - plot.right, py); ctx.stroke();
    ctx.fillStyle = ink; ctx.textAlign = 'right'; ctx.fillText(number(max - (max - min) * i / 4), plot.left - 10, py + 4);
  }
  ctx.textAlign = 'center';
  for (let i = 0; i <= 4; i++) { const t = props.from + (props.to - props.from) * i / 4; ctx.fillText(number(t), plot.left + pw * i / 4, h - 26); }
  ctx.fillText('相对会话时间 / s', plot.left + pw / 2, h - 7);
  const labels: { label: string; top: number; actual: number; color: string }[] = [];
  visible.value.forEach((series, index) => {
    if (!series.points.length) return;
    const dash = textured.value ? [[], [8, 4], [2, 4]][index] : [];
    ctx.strokeStyle = colors[index]; ctx.lineWidth = 2; ctx.setLineDash(dash);
    ctx.beginPath(); series.points.forEach((p, i) => { if (i && !props.gaps?.some(t => t > series.points[i - 1].time && t <= p.time)) ctx.lineTo(x(p.time), y(p.value)); else ctx.moveTo(x(p.time), y(p.value)); }); ctx.stroke(); ctx.setLineDash([]);
    const last = series.points[series.points.length - 1];
    if (series.points.length === 1) {
      ctx.fillStyle = colors[index]; ctx.strokeStyle = surface; ctx.lineWidth = 2;
      ctx.beginPath(); ctx.arc(x(last.time), y(last.value), 4, 0, 2 * Math.PI); ctx.fill(); ctx.stroke();
    }
    const directLabel = series.key.startsWith('diagnostics.') ? ({ x: 'FIFO', y: 'I/O', z: '队列丢弃' }[series.key.split('.').at(-1) as 'x' | 'y' | 'z']) : series.label.split(' ').at(-1) ?? series.label;
    labels.push({ label: directLabel, top: y(last.value), actual: y(last.value), color: colors[index] });
  });
  labels.sort((a, b) => a.top - b.top);
  labels.forEach((label, i) => { label.top = Math.max(plot.top + 7, label.top, i ? labels[i - 1].top + 18 : 0); });
  for (let i = labels.length - 1; i >= 0; i--) labels[i].top = Math.min(labels[i].top, h - plot.bottom - 4 - (labels.length - i - 1) * 18);
  labels.forEach(label => {
    ctx.strokeStyle = label.color; ctx.lineWidth = 1; ctx.beginPath(); ctx.moveTo(w - plot.right + 2, label.actual); ctx.lineTo(w - plot.right + 10, label.top); ctx.lineTo(w - plot.right + 18, label.top); ctx.stroke();
    ctx.fillStyle = ink; ctx.textAlign = 'left'; ctx.fillText(label.label, w - plot.right + 22, label.top + 4);
  });
  if (withHover && hoverTime.value !== null && count.value) {
    const px = x(hoverTime.value); ctx.strokeStyle = ink; ctx.globalAlpha = 0.45; ctx.lineWidth = 1; ctx.setLineDash([3, 3]);
    ctx.beginPath(); ctx.moveTo(px, plot.top); ctx.lineTo(px, h - plot.bottom); ctx.stroke(); ctx.setLineDash([]); ctx.globalAlpha = 1;
    visible.value.forEach((series, i) => {
      const point = nearest(series.points, hoverTime.value!); if (!point) return;
      ctx.fillStyle = colors[i]; ctx.strokeStyle = surface; ctx.lineWidth = 2; ctx.beginPath(); ctx.arc(x(point.time), y(point.value), 4, 0, 2 * Math.PI); ctx.fill(); ctx.stroke();
    });
  }
}
async function exportPng() {
  const wasTable = table.value;
  table.value = false;
  await nextTick(); draw(false);
  const el = canvas.value; if (!el) return;
  const anchor = document.createElement('a'); anchor.href = el.toDataURL('image/png');
  anchor.download = `zjc-${props.simulated ? 'simulated-' : ''}session-${props.session ?? 'all'}-${props.title}.png`; anchor.click(); draw();
  table.value = wasTable;
}
let observer: ResizeObserver | undefined;
onMounted(() => { observer = new ResizeObserver(() => draw()); if (canvas.value) observer.observe(canvas.value); draw(); });
onUnmounted(() => observer?.disconnect());
watch([visible, () => props.dark, textured, () => props.title], () => { tablePage.value = 0; hoverTime.value = null; void nextTick(() => draw()); }, { deep: true });
</script>

<template>
  <section class="card signal-card">
    <div class="card-heading"><div class="section-title"><ChartLine :size="18"/><strong>{{title}}</strong><span class="subtle-tag">{{unit}}</span></div>
      <div class="heading-actions"><button :disabled="!count" class="text-button" @click="table=!table"><Table2 v-if="!table" :size="15"/><ChartLine v-else :size="15"/>{{table?'图表':'表格'}}</button><button class="text-button" :disabled="!count" @click="exportPng"><Download :size="15"/>PNG</button></div>
    </div>
    <div class="chart-meta"><div v-if="series.length>1" class="legend"><span v-for="(s,i) in series" :key="s.key"><i :class="'series-'+(i+1)"></i>{{s.label}}</span></div><span v-else class="chart-description">{{series[0]?.label || title}}</span><span class="chart-utc">UTC {{utcLabel}}</span><label class="check-label"><input type="checkbox" v-model="textured">区分线型</label></div>
    <div v-show="!table" class="plot-wrap">
      <canvas ref="canvas" class="signal-canvas" tabindex="0" :aria-label="`${title}，单位${unit}，方向键逐点查看，Home和End跳至首尾`" @pointermove="pointer" @pointerleave="hoverTime=null;draw()" @keydown="keyboard" @focus="selectTime(from)" @blur="hoverTime=null;draw()"></canvas>
      <div v-if="!count" class="chart-empty"><MoveHorizontal :size="28"/><strong>此范围暂无数据</strong><span>读取日志后选择会话、信号与时间范围</span></div>
      <div v-if="hoverTime!==null && count" class="chart-tooltip" :style="{left:hoverPosition+'%'}" aria-live="polite"><span>{{number(hoverTime)}} s<span v-if="utcAt(hoverTime)"> · {{utcAt(hoverTime)}}</span></span><div v-for="h in hovered" :key="h.index"><i :class="'series-'+(h.index+1)"></i><strong>{{h.point?number(h.point.value):'—'}} {{unit}}</strong><span>{{h.label}}</span></div></div>
    </div>
    <div v-if="table" class="chart-table"><table><thead><tr><th>相对时间 / s</th><th v-for="s in series" :key="s.key">{{s.label}} / {{s.unit}}</th></tr></thead><tbody><tr v-for="row in tableRows" :key="row.time"><td>{{number(row.time)}}</td><td v-for="(value,i) in row.values" :key="i">{{value===null?'—':number(value)}}</td></tr><tr v-if="!tableRows.length"><td :colspan="series.length+1">此范围暂无数据</td></tr></tbody></table><div class="table-pagination"><button :disabled="tablePage===0" @click="tablePage--">上一页</button><span>{{tablePage+1}} / {{tablePages}}</span><button :disabled="tablePage>=tablePages-1" @click="tablePage++">下一页</button></div></div>
    <div class="chart-footer"><span>{{count.toLocaleString()}} 个显示点 · 每通道最多 2,000 点</span><span>显示降采样不影响 CSV · 时间为估计值</span></div>
  </section>
</template>
