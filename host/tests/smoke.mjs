import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const native = process.argv.includes('--native');
const port = native ? Number(process.env.CDP_PORT || 9223) : Number(process.env.CDP_PORT || 9224);
const output = fileURLToPath(new URL('./artifacts/', import.meta.url));
const targets = await fetch(`http://127.0.0.1:${port}/json`).then(r => r.json());
const target = native
  ? targets.find(t => t.type === 'page' && t.url.startsWith('http://tauri.localhost/'))
  : targets.find(t => t.type === 'page' && t.url.startsWith('http://127.0.0.1:1420'));
assert(target, '未找到应用页面');
const socket = new WebSocket(target.webSocketDebuggerUrl);
await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
let id = 0;
const pending = new Map();
const errors = [];
socket.addEventListener('message', event => {
  const message = JSON.parse(event.data);
  if (message.id) {
    const call = pending.get(message.id); if (!call) return;
    clearTimeout(call.timer); pending.delete(message.id);
    message.error ? call.reject(new Error(JSON.stringify(message.error))) : call.resolve(message.result);
  } else if (message.method === 'Runtime.exceptionThrown') errors.push(message.params.exceptionDetails);
});
function send(method, params = {}) {
  return new Promise((resolve, reject) => {
    const key = ++id;
    const timer = setTimeout(() => { pending.delete(key); reject(new Error(`CDP超时: ${method}`)); }, 20000);
    pending.set(key, { resolve, reject, timer }); socket.send(JSON.stringify({ id: key, method, params }));
  });
}
async function evaluate(expression) {
  const result = await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true });
  if (result.exceptionDetails) throw new Error(JSON.stringify(result.exceptionDetails));
  return result.result.value;
}
async function wait(expression) {
  return evaluate(`(async()=>{const end=Date.now()+12000;while(Date.now()<end){if(${expression})return true;await new Promise(r=>setTimeout(r,40));}throw new Error('界面等待超时:'+${JSON.stringify(expression)});})()`);
}
async function click(text) {
  await evaluate(`(()=>{const b=[...document.querySelectorAll('button')].find(b=>b.textContent.replace(/\\s+/g,'').trim()===${JSON.stringify(text.replace(/\s+/g, ''))});if(!b||b.disabled)throw new Error('按钮不可用:'+${JSON.stringify(text)});b.click();})()`);
}
async function fill(selector, value) {
  await evaluate(`(()=>{const el=document.querySelector(${JSON.stringify(selector)});if(!el||el.disabled)throw new Error('输入不可用');el.value=${JSON.stringify(String(value))};el.dispatchEvent(new Event('input',{bubbles:true}));el.dispatchEvent(new Event('change',{bubbles:true}));})()`);
}
async function shot(name) {
  const image = await send('Page.captureScreenshot', { format: 'png', captureBeyondViewport: false });
  await fs.writeFile(path.join(output, `${native ? 'desktop' : 'browser'}-${name}.png`), Buffer.from(image.data, 'base64'));
}
try {
  await send('Page.enable'); await send('Runtime.enable');
  if (!native) await send('Page.navigate', { url: 'http://127.0.0.1:1420' });
  await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 1080, deviceScaleFactor: 1, mobile: false });
  await send('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: output, eventsEnabled: true });
  await wait("document.querySelector('.connect-button')");
  if (native && await evaluate("document.querySelector('.connection-pill').classList.contains('online')")) {
    await click('断开设备');
    await wait("!document.querySelector('.connection-pill').classList.contains('online')");
  }
  if (native) await evaluate("document.querySelectorAll('.tabs>button')[0].click()");
  await shot('empty');
  assert.match(await evaluate("document.querySelector('.environment').textContent"), native ? /DESKTOP/ : /浏览器/);
  await click('连接模拟器');
  await wait("document.querySelector('.connection-pill').classList.contains('online')");
  await click('读取时间');
  await wait("document.querySelector('.notice').textContent.includes('尚未校准')");
  assert(await evaluate("document.querySelector('.session-card').textContent.includes('无 UTC')"));
  await click('校准 UTC');
  await wait("document.querySelector('.notice').textContent.includes('已校准')");
  assert(!(await evaluate("document.querySelector('.session-card').textContent.includes('无 UTC')")));
  await click('读取设备日志');
  await wait("document.querySelector('.raw-preview') && !document.querySelector('.download-progress')");
  await fill('.view-controls select', '2'); await click('应用视图');
  await wait("document.querySelector('.notice').textContent.includes('会话与水密度已应用')");
  await wait("!document.querySelector('.primary').disabled");
  assert(!(await evaluate("document.querySelector('.view-controls').textContent.includes('无 UTC')")));
  assert.match(await evaluate("document.querySelector('.metric-value').textContent"), /[0-9]/);
  await shot('data');
  await click('表格');
  await wait("document.querySelectorAll('.chart-table tbody tr').length>0");
  assert((await evaluate("document.querySelectorAll('.chart-table tbody tr').length")) <= 25);
  await click('图表');
  await click('PNG');
  await fill('.chart-filters select', 'pressure.depth_m');
  await fill('.view-controls input', 1000);
  await click('应用视图');
  await wait("document.querySelector('.notice').textContent.includes('已应用') && !document.querySelector('.view-controls button').disabled");
  await wait("document.querySelector('.view-controls').textContent.includes('1000')");
  await fill('.view-controls input', 0); await click('应用视图');
  await wait("document.querySelector('.notice.error')");
  await fill('.view-controls input', 997); await click('应用视图');
  await wait("document.querySelector('.notice').textContent.includes('已应用')");
  if (!native) { await click('导出 CSV'); await wait("document.querySelector('.notice').textContent.includes('CSV 已导出')"); }
  await click('参数配置');
  await fill('.param-grid input[type=number]', 0); await click('应用配置');
  await wait("document.querySelector('.notice.error')");
  await click('读取配置');
  await wait("document.querySelector('.notice').textContent.includes('保留未应用')");
  assert.equal(await evaluate("document.querySelector('.param-grid input[type=number]').value"), '0');
  await click('恢复设备值');
  await fill('.param-grid input[type=number]', 120); await click('应用配置');
  await wait("document.querySelector('.notice').textContent.includes('回读确认')");
  await click('保存到设备');
  await wait("document.querySelector('.parameter-state').textContent.includes('模拟已保存')");
  await shot('parameters');
  await click('开始记录');
  await wait("document.querySelector('.connection-pill').textContent.includes('记录')");
  assert.equal(await evaluate("document.querySelector('.param-grid input[type=number]').disabled || document.querySelector('fieldset').disabled"), true);
  await click('停止记录');
  await wait("document.querySelector('.notice').textContent.includes('刷新状态')");
  if (!native) await evaluate('new Promise(r=>setTimeout(r,1300))');
  await evaluate("document.querySelector('[aria-label=\"刷新状态\"]').click()");
  await wait("document.querySelector('.connection-pill').textContent.includes('空闲')");
  await click('数据读取');
  await evaluate("localStorage.setItem('zjc-theme','light')");
  if (await evaluate("document.querySelector('.app').classList.contains('dark')"))
    await evaluate("document.querySelector('[aria-label=\"切换明暗主题\"]').click()");
  await wait("!document.querySelector('.app').classList.contains('dark')");
  await evaluate("document.querySelector('[aria-label=\"切换明暗主题\"]').click()");
  await wait("document.querySelector('.app').classList.contains('dark')");
  await evaluate('new Promise(r=>setTimeout(r,300))');
  await shot('dark');
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 1, mobile: true });
  await shot('narrow');
  assert.equal(await evaluate('document.documentElement.scrollWidth <= window.innerWidth'), true, '窄屏不应横向溢出');
  assert.equal(await evaluate("document.querySelector('.primary').getBoundingClientRect().right <= innerWidth + 0.5"), true, '窄屏主操作按钮不应被裁切');
  await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 1080, deviceScaleFactor: 1, mobile: false });
  if (!native) {
    await click('读取设备日志'); await wait("document.querySelector('.download-progress')");
    await click('取消下载');
    await wait("!document.querySelector('.download-progress') && !document.querySelector('.connection-pill').classList.contains('online')");
    assert(await evaluate("!!document.querySelector('.raw-preview')"), '取消下载应保留先前数据');
    const csv = await fs.readFile(path.join(output, 'zjc-simulated.csv'), 'utf8');
    assert.match(csv, /^﻿session,type,time_us,flags/);
    assert.match(csv.split('\r\n')[0], /,utc_ms,utc_iso$/);
    assert(csv.split('\r\n').slice(1).some(line => line.split(',')[16] !== '' && line.split(',')[17].endsWith('Z')), '已校时模拟会话应输出UTC');
    assert(csv.split('\r\n').length > 4000, 'CSV应包含全量记录而非预览');
  } else await click('断开设备');
  assert.equal(errors.length, 0, JSON.stringify(errors));
  console.log(JSON.stringify({ mode: native ? 'desktop' : 'browser', status: 'passed', screenshots: output, consoleErrors: errors.length }));
} finally { socket.close(); }
