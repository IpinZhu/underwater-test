import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const native = process.argv.includes('--native');
const port = native ? Number(process.env.CDP_PORT || 9223) : Number(process.env.CDP_PORT || 9224);
const appUrl = process.env.APP_URL || 'http://127.0.0.1:1420';
const cdpHost = process.env.CDP_HOST || '127.0.0.1';
const output = fileURLToPath(new URL('./artifacts/', import.meta.url));
const targets = await fetch(`http://${cdpHost}:${port}/json`).then(r => r.json());
const target = native
  ? targets.find(t => t.type === 'page' && t.url.startsWith('http://tauri.localhost/'))
  : targets.find(t => t.type === 'page' && t.url.startsWith(appUrl));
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
  if (!native) await send('Page.navigate', { url: appUrl });
  await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 1080, deviceScaleFactor: 1, mobile: false });
  await send('Emulation.setFocusEmulationEnabled', { enabled: true });
  await send('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: output, eventsEnabled: true });
  await wait("document.querySelector('.connect-button') && document.querySelector('.log-storage')");
  if (native) {
    await wait("document.querySelector('.log-storage button')?.title.endsWith('.log')");
    assert.match(await evaluate("document.querySelector('.log-storage').textContent"), /自动保存已开启/);
  } else {
    assert.match(await evaluate("document.querySelector('.log-storage').textContent"), /仅保留当前列表/);
    assert.equal(await evaluate("document.querySelector('.log-storage button')"), null);
  }
  assert.equal(await evaluate("document.querySelector('.titlebar')"), null);
  assert.equal(await evaluate("document.querySelector('.topnav').getBoundingClientRect().top"), 0);
  assert(await evaluate("document.querySelector('.nav-tools .environment') && document.querySelector('.nav-tools [aria-label=\"使用说明\"]') && document.querySelector('.nav-tools [aria-label=\"切换明暗主题\"]')"));
  await evaluate("document.querySelector('[aria-label=\"使用说明\"]').click()");
  await wait("document.querySelector('[role=dialog]')");
  await evaluate("document.querySelector('[aria-label=\"关闭说明\"]').click()");
  await wait("!document.querySelector('[role=dialog]')");
  if (native && await evaluate("document.querySelector('.connection-pill').classList.contains('online')")) {
    await click('断开设备');
    await wait("!document.querySelector('.connection-pill').classList.contains('online')");
  }
  if (native) await evaluate("document.querySelectorAll('.tabs>button')[0].click()");
  await click('参数配置');
  assert.equal(await evaluate("document.querySelectorAll('.param-grid .field-help-button').length"), 3);
  assert(await evaluate("[...document.querySelectorAll('.field-help-tooltip')].every(el=>getComputedStyle(el).display==='none')"), '说明应默认隐藏');
  await evaluate("document.querySelector('[aria-label=\"单轮记录时长说明\"]').focus()");
  await wait("getComputedStyle(document.querySelector('#record-duration-help')).display!=='none'");
  await send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Escape', code: 'Escape' });
  await send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape' });
  await wait("getComputedStyle(document.querySelector('#record-duration-help')).display==='none'");
  await evaluate("new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r)))");
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 0, y: 0 });
  const helpPoint = await evaluate("(()=>{const r=document.querySelector('[aria-label=\"水面压力基准说明\"]').getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2};})()");
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...helpPoint });
  await wait("getComputedStyle(document.querySelector('#surface-pressure-help')).display!=='none'");
  assert(await evaluate("(()=>{const r=document.querySelector('#surface-pressure-help').getBoundingClientRect();return r.left>=0&&r.right<=innerWidth&&r.top>=0&&r.bottom<=innerHeight;})()"), '提示框不应被裁切');
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 0, y: 0 });
  await wait("getComputedStyle(document.querySelector('#surface-pressure-help')).display==='none'");
  await click('数据读取');
  await shot('empty');
  assert.equal(await evaluate("document.querySelector('.flash-free').textContent"), '—', '未连接时剩余空间应显示未知');
  assert.equal(await evaluate("document.querySelector('.flash-storage meter')"), null);
  assert.match(await evaluate("document.querySelector('.environment').textContent"), native ? /DESKTOP/ : /浏览器/);
  await click('模拟记录仪');
  await click('连接模拟器');
  await wait("document.querySelector('.connection-pill').classList.contains('online')");
  const initialLogBytes = native ? 98304 : 199680;
  assert.equal(await evaluate("document.querySelector('.flash-storage meter').max"), 33550336, '日志容量必须扣除配置保留区');
  assert.equal(await evaluate("document.querySelector('.flash-storage meter').value"), initialLogBytes);
  assert.equal(await evaluate("document.querySelector('.flash-free').textContent"), `${((33550336 - initialLogBytes) / 1048576).toFixed(2)} MiB`);
  await evaluate("document.querySelector('[aria-label=\"刷新状态\"]').click()");
  await wait("document.querySelector('.notice').textContent.includes('设备已空闲')");
  assert.equal(await evaluate("document.querySelector('.flash-storage meter').value"), initialLogBytes, '刷新应使用设备状态中的日志末地址');
  await click('读取时间');
  await wait("document.querySelector('.notice').textContent.includes('尚未校准')");
  assert(await evaluate("document.querySelector('.session-card').textContent.includes('无 UTC')"));
  await click('校准 UTC');
  await wait("document.querySelector('.notice').textContent.includes('已校准')");
  assert(!(await evaluate("document.querySelector('.session-card').textContent.includes('无 UTC')")));
  const refreshTitle = await evaluate("document.querySelector('.status-auto-state').title");
  const logCount = await evaluate("document.querySelectorAll('.log-entry').length");
  await wait(`document.querySelector('.status-auto-state').title!==${JSON.stringify(refreshTitle)}`);
  assert.equal(await evaluate("document.querySelectorAll('.log-entry').length"), logCount, '自动刷新不应持续增加操作日志');
  assert.equal(await evaluate("document.querySelector('.status-auto-state').textContent"), '自动刷新');
  assert.equal(await evaluate("document.querySelectorAll('.session-item').length"), 2, '连接后应列出设备中的 2 组实验数据');
  await evaluate("document.querySelectorAll('.session-only-button')[0].click()");
  await click('下载所选（1 组）');
  await wait("document.querySelector('.raw-preview') && !document.querySelector('.download-progress')");
  assert.equal(await evaluate("document.querySelectorAll('.view-controls select option').length"), 1, '选择性下载应只包含所选的 1 组会话');
  assert.equal(await evaluate("document.querySelector('.view-controls select').value"), '1');
  await click('全选');
  await click('读取设备日志');
  await wait("document.querySelectorAll('.view-controls select option').length===2 && !document.querySelector('.download-progress')");
  await fill('.view-controls select', '2'); await click('应用视图');
  await wait("document.querySelector('.notice').textContent.includes('会话与水密度已应用')");
  await wait("!document.querySelector('.bottom-actions .primary').disabled");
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
  await fill('.param-grid input[type=number]', 121);
  await fill('#surface-pressure', 99999);
  await evaluate("document.querySelector('.toggle-field input').click()");
  await click('水面归零');
  await wait("document.querySelector('.notice').textContent.includes('已回读并填入')");
  assert.equal(await evaluate("document.querySelector('#surface-pressure').value"), '101325', '归零必须覆盖压力草稿并填入设备读回值');
  assert.equal(await evaluate("document.querySelector('.param-grid input[type=number]').value"), '121', '归零应保留未应用的记录时长');
  assert.equal(await evaluate("document.querySelector('.toggle-field input').checked"), true, '归零应保留未应用的自动记录设置');
  assert(await evaluate("[...document.querySelectorAll('button')].find(b=>b.textContent.trim()==='保存到设备').disabled"), '其他草稿未应用时不能保存');
  assert(await evaluate("document.querySelector('.parameter-state').textContent.includes('尚未保存')"), '归零不得自动保存配置');
  await click('恢复设备值');
  assert.equal(await evaluate("document.querySelector('.param-grid input[type=number]').value"), '120');
  assert.equal(await evaluate("document.querySelector('.toggle-field input').checked"), false);
  await fill('#surface-pressure', 99999);
  await click('水面归零');
  await wait("document.querySelector('.notice').textContent.includes('已回读并填入') && !document.querySelector('.surface-pressure-control button').disabled");
  assert.equal(await evaluate("document.querySelector('#surface-pressure').value"), '101325');
  assert(!(await evaluate("[...document.querySelectorAll('button')].find(b=>b.textContent.trim()==='保存到设备').disabled")), '仅压力草稿归零后应可直接保存');
  await click('保存到设备');
  await wait("document.querySelector('.parameter-state').textContent.includes('模拟已保存')");
  await shot('parameters');
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 1, mobile: true });
  await shot('parameters-narrow');
  assert.equal(await evaluate('document.documentElement.scrollWidth <= window.innerWidth'), true, '参数页窄屏不应横向溢出');
  assert(await evaluate("document.querySelector('.surface-pressure-control button').getBoundingClientRect().right <= innerWidth"), '窄屏归零按钮不应被裁切');
  await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 1080, deviceScaleFactor: 1, mobile: false });
  await click('数据分析');
  assert(await evaluate("[...document.querySelectorAll('.analysis-run button')].find(b=>b.textContent.includes('运行')).disabled"), '未确认轴向不得直接运行');
  // Full cached log -> binary IPC -> worker, separately from the coherent demo.
  await evaluate("[...document.querySelectorAll('.analysis-check input')].slice(0,2).forEach(el=>el.click())");
  await click('运行数据分析');
  await wait("document.querySelector('.analysis-message').textContent.includes('分析完成') || document.querySelector('.analysis-message.error')");
  assert(!(await evaluate("!!document.querySelector('.analysis-message.error')")), await evaluate("document.querySelector('.analysis-message').textContent"));
  assert(await evaluate("document.querySelector('.analysis-warnings').textContent.includes('未应用地磁校准')"));
  assert((await evaluate("document.querySelector('.analysis-quality').textContent")).includes(native?'600':'1,201'), '分析必须读取完整传感器流');
  await click('载入合成验证示例'); await click('拟合地磁椭球校准');
  await wait("document.querySelector('[data-calibration-ready=true]') || document.querySelector('.analysis-message.error')");
  assert(await evaluate("!!document.querySelector('[data-calibration-ready=true]')"), await evaluate("document.querySelector('.analysis-message').textContent"));
  await click('运行数据分析'); await wait("document.querySelector('.analysis-message').textContent.includes('分析完成')");
  await wait("document.querySelector('[data-descent-viewer=true] .descent-canvas')?.width > 0");
  await fill('.descent-timeline input[type=range]', 25);
  await wait("document.querySelector('[data-descent-depth]')?.textContent.endsWith(' m')");
  const replayDepth = await evaluate("parseFloat(document.querySelector('[data-descent-depth]').textContent)");
  assert(replayDepth > 1.0 && replayDepth < 4.6, `合成下落回放25秒深度异常: ${replayDepth}`);
  await shot('analysis');
  await evaluate("document.querySelector('.descent-card').scrollIntoView({block:'center'})");
  await new Promise(r => setTimeout(r, 200));
  await shot('descent-replay');
  await click('联机实时');
  await click('开始实时监测');
  await wait("document.querySelector('[data-descent-depth]')?.textContent.endsWith(' m') && document.querySelector('.descent-card .subtle-tag').textContent.includes('实时监测中')");
  await new Promise(r => setTimeout(r, 200));
  await shot('descent-live');
  await click('停止实时监测');
  await click('离线回放');
  for(const name of ['zjc-attitude-analysis.csv','zjc-analysis-report.json','zjc-magnetometer-calibration.json'])await fs.rm(path.join(output,name),{force:true});
  await click('导出姿态 CSV'); await click('导出分析报告 JSON'); await click('导出校准 JSON');
  await new Promise(r=>setTimeout(r,500));
  const analysisCsv=await fs.readFile(path.join(output,'zjc-attitude-analysis.csv'),'utf8');
  const csvLines=analysisCsv.trim().split('\r\n'),columns=csvLines[0].replace(/^\uFEFF/,'').split(','),last=csvLines.at(-1).split(',');
  assert.equal(csvLines.length,982,'合成示例20.1–29.9秒应导出981个点');
  assert(Math.abs(Number(last[columns.indexOf('delta_yaw_deg')])-294)<0.5,'校准融合后应恢复294度偏航变化');
  assert.equal(last[columns.indexOf('mag_calibrated')],'1');assert.equal(last[columns.indexOf('simulated')],'1');
  const report=JSON.parse(await fs.readFile(path.join(output,'zjc-analysis-report.json'),'utf8'));
  assert.equal(report.calibration.schema,'zjc-mag-calibration-v1');assert.equal(report.meta.simulated,true);assert(report.references.length>=5);assert.equal(report.rows,undefined);
  await fill('.analysis-fields input[type=number]',20.2);
  assert(await evaluate("[...document.querySelectorAll('.analysis-run button')].find(b=>b.textContent.includes('CSV')).disabled"),'参数变更后应禁用旧结果导出');
  await fill('.analysis-fields input[type=number]',20.1);
  await evaluate("document.querySelector('.analysis-preview').open=true;document.querySelector('.analysis-settings').open=true");
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 1, mobile: true });
  await shot('analysis-narrow');
  assert.equal(await evaluate('document.documentElement.scrollWidth <= window.innerWidth'), true, '分析页窄屏不应溢出');
  await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 1080, deviceScaleFactor: 1, mobile: false });
  await click('参数配置');
  await click('开始记录');
  await wait("document.querySelector('.connection-pill').textContent.includes('记录')");
  assert.equal(await evaluate("document.querySelector('.param-grid input[type=number]').disabled || document.querySelector('fieldset').disabled"), true);
  assert(await evaluate("document.querySelector('.surface-pressure-control button').matches(':disabled')"), '记录期间不允许水面归零');
  await click('停止记录');
  await wait("document.querySelector('.notice').textContent.includes('状态自动更新')");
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
  assert(await evaluate("[...document.querySelectorAll('.nav-tools>button')].every(button=>{const r=button.getBoundingClientRect();return r.left>=0&&r.right<=innerWidth&&r.bottom<=document.querySelector('.topnav').getBoundingClientRect().bottom;})"), '窄屏导航工具不应被裁切');
  await evaluate("document.querySelector('.log-storage').scrollIntoView({block:'center'})");
  await shot('logs-narrow');
  assert(await evaluate("document.querySelector('.log-storage').getBoundingClientRect().right <= innerWidth + 0.5"), '窄屏日志存储栏不应被裁切');
  assert.equal(await evaluate('document.documentElement.scrollWidth <= window.innerWidth'), true, '窄屏不应横向溢出');
  assert.equal(await evaluate("document.querySelector('.bottom-actions .primary').getBoundingClientRect().right <= innerWidth + 0.5"), true, '窄屏主操作按钮不应被裁切');
  await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 1080, deviceScaleFactor: 1, mobile: false });
  if (!native) {
    await click('读取设备日志'); await wait("document.querySelector('.download-progress')");
    await click('取消下载');
    await wait("!document.querySelector('.download-progress') && !document.querySelector('.connection-pill').classList.contains('online')");
    assert(await evaluate("!!document.querySelector('.raw-preview')"), '取消下载应保留先前数据');
    await click('连接模拟器');
    await wait("document.querySelector('.connection-pill').classList.contains('online')");
    await click('清空设备数据');
    await wait("document.querySelector('.danger-modal')");
    await click('确认清空设备数据');
    await wait("document.querySelector('.notice').textContent.includes('已清空') && !document.querySelector('.download-progress')");
    assert.equal(await evaluate("document.querySelector('.flash-storage meter').value"), 0, '清空后已用空间应归零');
    assert.equal(await evaluate("document.querySelectorAll('.session-item').length"), 0, '清空后设备会话列表应为空');
    assert(await evaluate("!!document.querySelector('.raw-preview')"), '清空设备数据不应删除工作台已打开的数据');
    await click('断开设备');
    await wait("!document.querySelector('.connection-pill').classList.contains('online')");
    const csv = await fs.readFile(path.join(output, 'zjc-simulated.csv'), 'utf8');
    assert.match(csv, /^﻿session,type,time_us,flags/);
    assert.match(csv.split('\r\n')[0], /,utc_ms,utc_iso$/);
    assert(csv.split('\r\n').slice(1).some(line => line.split(',')[16] !== '' && line.split(',')[17].endsWith('Z')), '已校时模拟会话应输出UTC');
    assert(csv.split('\r\n').length > 4000, 'CSV应包含全量记录而非预览');
  } else {
    await click('清空设备数据');
    await wait("document.querySelector('.danger-modal')");
    await click('确认清空设备数据');
    await wait("document.querySelector('.notice').textContent.includes('已清空') && !document.querySelector('.download-progress')");
    assert.equal(await evaluate("document.querySelector('.flash-storage meter').value"), 0);
    await click('断开设备');
    await wait("!document.querySelector('.connection-pill').classList.contains('online')");
  }
  assert.equal(await evaluate("document.querySelector('.flash-free').textContent"), '—', '断开后不能继续显示旧容量读数');
  assert.equal(await evaluate("document.querySelector('.flash-storage meter')"), null);
  if (native) {
    const logPath = await evaluate("document.querySelector('.log-storage button').title");
    assert(logPath.endsWith('.log'), '桌面日志路径应指向 .log 文件');
    await new Promise(r => setTimeout(r, 150));
    const logText = await fs.readFile(logPath, 'utf8');
    assert.match(logText, /\[INFO\] \[desktop\] ZJC Recorder .* 启动/);
    assert.match(logText, /\[ERROR\] \[workbench\]/);
    assert.match(logText, /\[SUCCESS\] \[workbench\] .*已断开设备/);
  }
  await evaluate("document.querySelector('[aria-label=\"清空当前列表\"]').click()");
  await wait("document.querySelector('.empty-logs')");
  assert.equal(await evaluate("document.querySelector('[aria-label=\"导出当前列表\"]').disabled"), true);
  assert.equal(await evaluate("document.querySelector('[aria-label=\"清空当前列表\"]').disabled"), true);
  if (native) {
    const logPath = await evaluate("document.querySelector('.log-storage button').title");
    assert.match(await fs.readFile(logPath, 'utf8'), /已断开设备/, '清空界面列表不应删除磁盘日志文件');
  }
  assert.equal(errors.length, 0, JSON.stringify(errors));
  console.log(JSON.stringify({ mode: native ? 'desktop' : 'browser', status: 'passed', screenshots: output, consoleErrors: errors.length }));
} finally { socket.close(); }
