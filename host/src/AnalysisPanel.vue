<script setup lang="ts">
import { computed, onUnmounted, reactive, ref, watch } from 'vue';
import { Activity, Download, FileDown, FlaskConical, Play, RotateCcw, Square, Upload } from 'lucide-vue-next';
import { api, downloadText, type DepthSeries, type LogLevel, type Series } from './api';
import SignalChart from './SignalChart.vue';
import DescentViewer from './DescentViewer.vue';
import HelpTip from './HelpTip.vue';
import { DEFAULT_OPTIONS } from './analysis/types';
import type { AnalysisOptions, AnalysisResult, AxisMap, Calibration, Vec3 } from './analysis/types';
import { validateCalibration } from './analysis/calibration';
import { analysisCsv } from './analysis/engine';
import { demoDepthSeries } from './analysis/descent';
import './analysis.css';
const props=defineProps<{loaded:boolean;sessions:number[];selectedSession:number|null;source:string;dark:boolean;connected:boolean;deviceBusy:boolean;density:number;surfacePa:number}>();
const emit=defineEmits<{openData:[];log:[message:string,level:LogLevel]}>();
const mode=ref<'log'|'demo'>('log'),selected=ref(props.selectedSession??props.sessions.at(-1)??1),calibrationSession=ref(selected.value);
const options=reactive<AnalysisOptions>(JSON.parse(JSON.stringify(DEFAULT_OPTIONS)));
const imuMap=reactive([1,2,3]),magMap=reactive([-1,2,3]);
const calFrom=ref(0),calTo=ref(60),biasFrom=ref(0),biasTo=ref(1),staticConfirmed=ref(false);
const calibration=ref<Calibration|null>(null),result=ref<AnalysisResult|null>(null),depthSeries=ref<DepthSeries|null>(null),resultSignature=ref('');
const busy=ref(''),progress=ref(0),message=ref(''),error=ref(false),chartGroup=ref('delta'),calFile=ref<HTMLInputElement>();
let worker:Worker|undefined,requestId=0;
const ready=computed(()=>mode.value==='demo'||props.loaded);
const axisOptions=[{value:1,label:'+X'},{value:-1,label:'−X'},{value:2,label:'+Y'},{value:-2,label:'−Y'},{value:3,label:'+Z'},{value:-3,label:'−Z'}];
const sourceName=computed(()=>mode.value==='demo'?'物理合成验证数据（非实测）':props.source||'尚未加载日志');
function snapshot():AnalysisOptions{return JSON.parse(JSON.stringify({...options,accMap:[...imuMap],gyroMap:[...imuMap],magMap:[...magMap]}));}
const signature=computed(()=>JSON.stringify({mode:mode.value,session:selected.value,options:snapshot(),calibration:calibration.value}));
const stale=computed(()=>!!result.value&&resultSignature.value!==signature.value);
watch(()=>props.sessions,()=>{if(!props.sessions.includes(selected.value)){selected.value=props.selectedSession??props.sessions.at(-1)??1;calibrationSession.value=selected.value;}});
watch(()=>props.density,async next=>{
  if(!result.value)return;
  if(result.value.meta.sourceCrc32==='synthetic-v1'){depthSeries.value=demoDepthSeries(next);return;}
  if(props.loaded){try{depthSeries.value=await api.sessionDepth(next,result.value.meta.session);}catch{depthSeries.value=null;}}
});
function inform(text:string,failed=false,record=false,level?:LogLevel){message.value=text;error.value=failed;if(record||failed)emit('log',text,level??(failed?'error':'success'));}
function cancel(){requestId++;worker?.terminate();worker=undefined;busy.value='';inform('分析已取消；原始日志和之前的结果未改变。',false,true,'warning');}
function onApplyGyroBias(bias: Vec3){options.gyroBias=[...bias];}
onUnmounted(()=>{requestId++;worker?.terminate();});
function demo(){
  if(busy.value)cancel();mode.value='demo';selected.value=1;calibrationSession.value=1;calibration.value=null;options.from=20.1;options.to=29.9;calFrom.value=0;calTo.value=19.9;
  imuMap.splice(0,3,1,2,3);magMap.splice(0,3,1,2,3);options.axesConfirmed=true;
  inform('合成示例已载入：前 20 秒三维旋转用于校准，后 10 秒以 30°/s 水平偏航。先拟合地磁校准，再运行分析。');
}
function useLog(){
  if(busy.value)cancel();mode.value='log';selected.value=props.selectedSession??props.sessions.at(-1)??1;calibrationSession.value=selected.value;options.axesConfirmed=false;magMap.splice(0,3,-1,2,3);options.from=0;options.to=60;calFrom.value=0;calTo.value=60;
  if(calibration.value?.source==='synthetic-v1')calibration.value=null;
  inform('已切回当前日志。请核对安装轴映射，并使用同一设备独立三维旋转记录获得校准参数。');
}
async function execute(action:'analyze'|'fit'|'bias'){
  if(busy.value||!ready.value)return;
  if(action==='bias'&&!staticConfirmed.value){inform('请先确认选定区间内设备确实静止；匀速转动不能仅靠这些读数识别。',true);return;}
  if(action==='analyze'&&mode.value==='log'&&calibration.value?.source==='synthetic-v1'){inform('合成示例的校准参数不能用于真实设备日志。',true);return;}
  const id=++requestId,config=snapshot(),startedSignature=signature.value;
  busy.value=action;progress.value=0;inform(action==='fit'?'正在读取完整地磁数据并拟合椭球…':action==='bias'?'正在检查静止区间…':'正在读取完整传感器记录并计算姿态…');
  try{
    const targetSession=action==='fit'?calibrationSession.value:selected.value;
    const buffer=mode.value==='demo'?undefined:await api.analysisData(targetSession);
    const depthPromise=action==='analyze'?(mode.value==='demo'?Promise.resolve(demoDepthSeries(props.density)):api.sessionDepth(props.density,targetSession).catch(()=>null)):Promise.resolve(null);
    if(id!==requestId)return;
    worker=new Worker(new URL('./analysis/worker.ts',import.meta.url),{type:'module'});
    worker.onmessage=async({data})=>{
      if(data.id!==requestId)return;
      if(data.type==='progress'){progress.value=data.ratio;return;}
      worker?.terminate();worker=undefined;busy.value='';
      if(data.type==='error'){inform(data.message,true);return;}
      if(data.type==='fit'){calibration.value=data.calibration;inform('地磁椭球拟合完成。请检查残差与覆盖度；参数仅用于本地离线分析，不会写入设备。',false,true);}
      else if(data.type==='bias'){options.gyroBias=data.bias;inform('陀螺零偏已填入统一坐标系；运行分析时扣除，不写入设备。',false,true);}
      else {
        const fetchedDepth=await depthPromise;
        if(id!==requestId)return;
        depthSeries.value=fetchedDepth;
        result.value=data.result;resultSignature.value=startedSignature;progress.value=1;inform(`分析完成，${data.result.counts.output.toLocaleString()} 个输出点、${data.result.counts.segments} 个独立段。请检查质量提示。`,false,true);
      }
    };
    worker.onerror=event=>{if(id!==requestId)return;worker?.terminate();worker=undefined;busy.value='';inform('分析线程失败：'+event.message,true);};
    worker.postMessage({id,action,buffer,demo:mode.value==='demo',simulated:mode.value==='demo',options:config,calibration:calibration.value?JSON.parse(JSON.stringify(calibration.value)):null,from:action==='bias'?biasFrom.value:calFrom.value,to:action==='bias'?biasTo.value:calTo.value},buffer?[buffer]:[]);
  }catch(e){if(id===requestId){busy.value='';inform(String(e),true);}}
}
async function importCalibration(event:Event){
  const input=event.target as HTMLInputElement;
  try{const file=input.files?.[0];if(!file)return;if(file.size>65536)throw new Error('校准 JSON 不得超过 64 KiB');calibration.value=validateCalibration(JSON.parse(await file.text()));inform('已导入地磁校准。请确认来自同一设备、安装状态和磁环境；重新运行分析后生效。',false,true);}
  catch(e){inform(String(e),true);}finally{input.value='';}
}
function exportCalibration(){if(calibration.value){downloadText('zjc-magnetometer-calibration.json',JSON.stringify(calibration.value,null,2),'application/json');emit('log','已导出地磁校准 JSON。','info');}}
function exportCsv(){if(result.value&&!stale.value){downloadText('zjc-attitude-analysis.csv',analysisCsv(result.value),'text/csv;charset=utf-8');inform('已生成分析 CSV 下载请求，包含全部选定输出频率的姿态点，不受曲线显示降采样影响。',false,true,'info');}}
const methodNames={ekf:'四元数扩展卡尔曼滤波（EKF）',complementary:'四元数互补融合',compass:'倾斜补偿电子罗盘'};
function exportReport(){
  const r=result.value;if(!r||stale.value)return;
  downloadText('zjc-analysis-report.json',JSON.stringify({...r,rows:undefined,source:sourceName.value,algorithmVersion:'zjc-attitude-1.0',algorithm:methodNames[r.options.algorithm],coordinateSystem:'NWU, body-to-world quaternion, intrinsic ZYX, yaw north-to-west positive; clockwise magnetic heading=-yaw',processing:'有效页完整记录 → 异常/溢出排除 → 地磁椭球校正 → 轴映射 → 因果预处理 → 各自时间戳融合 → 选定频率输出 → 仅曲线降采样',notes:['Q/R 与门限为可调模型假设，不代表实测传感器噪声或精度。','delta_* 是各独立段内展开欧拉角相对首点的变化，不等于相对四元数旋转。','acc_used/mag_used 表示该输出时刻是否进行了新的观测更新，0 不等于整个区间未使用。','source_flags 保留原日志标志；原始二进制与旧 CSV 格式未改动。'],references:references.map(s=>({title:s.title,url:s.url}))},null,2),'application/json');
  emit('log','已导出离线分析报告 JSON。','info');
}
const groups=[{key:'delta',title:'姿态角变化（相对段首）',unit:'°',columns:['delta_roll_deg','delta_pitch_deg','delta_yaw_deg'],labels:['横滚 Δφ','俯仰 Δθ','偏航 Δψ']},{key:'angles',title:'姿态欧拉角（NWU / ZYX）',unit:'°',columns:['roll_deg','pitch_deg','yaw_deg'],labels:['横滚 φ','俯仰 θ','偏航 ψ']},{key:'observation',title:'倾斜补偿观测姿态',unit:'°',columns:['compass_roll_deg','compass_pitch_deg','compass_yaw_deg'],labels:['观测横滚','观测俯仰','观测偏航']},{key:'magnetic',title:'校正后地磁',unit:'µT',columns:['mx_cal_uT','my_cal_uT','mz_cal_uT'],labels:['地磁 X','地磁 Y','地磁 Z']},{key:'acceleration',title:'预处理后加速度',unit:'g',columns:['ax_g','ay_g','az_g'],labels:['加速度 X','加速度 Y','加速度 Z']},{key:'gyro',title:'预处理后角速度',unit:'deg/s',columns:['gx_dps','gy_dps','gz_dps'],labels:['角速度 X','角速度 Y','角速度 Z']}];
const currentGroup=computed(()=>groups.find(g=>g.key===chartGroup.value)!);
const series=computed<Series[]>(()=>{
  const r=result.value;if(!r)return[];const n=r.columns.length,g=currentGroup.value;
  return g.columns.map((column,j)=>{const k=r.columns.indexOf(column),points=[];for(let i=0;i<r.rows.length;i+=n)if(Number.isFinite(r.rows[i+k]))points.push({time:r.rows[i],value:r.rows[i+k]});return {key:'analysis.'+column,label:g.labels[j],unit:g.unit,points};});
});
const segmentStarts=computed(()=>{const r=result.value;if(!r)return[];const n=r.columns.length,starts:number[]=[];for(let i=n;i<r.rows.length;i+=n)if(r.rows[i+24]!==r.rows[i-n+24])starts.push(r.rows[i]);return starts;});
const preview=computed(()=>{const r=result.value;if(!r)return[];const n=r.columns.length,rows=[];for(let i=0;i<Math.min(20*n,r.rows.length);i+=n)rows.push(Array.from(r.rows.subarray(i,i+n)));return rows;});
const fmt=(v:number|null|undefined,digits=3)=>v===null||v===undefined||!Number.isFinite(v)?'—':v.toFixed(digits);
const references=[{title:'ST DT0059：传感器椭球拟合校准',url:'https://www.st.com/resource/en/design_tip/dm00286302-ellipsoid-or-sphere-fitting-for-sensor-calibration-stmicroelectronics.pdf'},{title:'NXP AN4248：倾斜补偿电子罗盘',url:'https://www.nxp.com/docs/en/application-note/AN4248.pdf'},{title:'AHRS：四元数扩展卡尔曼模型',url:'https://ahrs.readthedocs.io/en/latest/filters/ekf.html'},{title:'TDK ICM-42688-P 数据手册',url:'https://cdn.sparkfun.com/assets/f/e/4/5/a/ICM-42688-P_Datasheet.pdf'},{title:'Bosch BMI088 数据手册（旧板）',url:'https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bmi088-ds001.pdf'},{title:'ST LIS2MDL 数据手册',url:'https://www.st.com/resource/en/datasheet/lis2mdl.pdf'},{title:'ST 工程师：LIS2MDL 原生左手轴',url:'https://community.st.com/mems-sensors-48/lis2mdl-axis-directions-37653'}];
</script>

<template>
  <div class="analysis-panel">
    <section class="card analysis-card">
      <div class="analysis-heading"><div class="section-title"><Activity :size="19"/><strong>离线数据分析</strong><span class="subtle-tag">{{mode==='demo'?'合成验证':'实验日志'}}</span></div><div class="button-row"><button class="secondary" :disabled="!!busy" @click="demo"><FlaskConical :size="16"/>载入合成验证示例</button><button v-if="mode==='demo'" class="text-button" :disabled="!!busy" @click="useLog">返回当前日志</button></div></div>
      <p class="analysis-description">{{sourceName}}。地磁计提供磁北约束，俯仰与横滚还需要加速度，动态姿态需结合陀螺；全部处理在本地进行。</p>
      <div v-if="!ready" class="analysis-empty"><span>先读取设备日志或打开本地日志，选择单个会话进行分析；也可使用合成示例验证算法。</span><button class="soft-button" @click="emit('openData')">前往数据读取</button></div>
      <fieldset :disabled="!!busy"><div class="analysis-fields">
        <label>分析会话<select v-model.number="selected" :disabled="mode==='demo'||!loaded"><option v-if="mode==='demo'" :value="1">合成会话</option><option v-for="s in sessions" :key="s" :value="s">会话 {{s}}</option></select></label>
        <label>姿态算法<select v-model="options.algorithm"><option value="ekf">四元数扩展卡尔曼 EKF</option><option value="complementary">四元数互补融合</option><option value="compass">倾斜补偿电子罗盘（观测对照）</option></select></label>
        <label>开始时间 / s<input v-model.number="options.from" type="number" min="0" max="600" step="0.1"></label><label>结束时间 / s<input v-model.number="options.to" type="number" min="0" max="600" step="0.1"></label>
        <label>输出频率 / Hz<input v-model.number="options.outputHz" type="number" min="1" max="200"></label><label>预处理方法<select v-model="options.filter"><option value="none">不预处理</option><option value="mean">因果滑动均值</option><option value="median">因果滑动中值</option><option value="lowpass">一阶低通</option><option value="kalman">逐轴标量卡尔曼</option></select></label>
      </div></fieldset>
      <p class="analysis-description">按原始采样时间融合，输出频率只决定保留哪些姿态点。图表显示再降采样，CSV 保留所有选定输出点。</p>
    </section>

    <DescentViewer :result="result" :depth-series="depthSeries" :dark="dark" :connected="connected" :device-busy="deviceBusy" :density="density" :surface-pa="surfacePa" :imu-map="(imuMap as unknown as AxisMap)" :mag-map="(magMap as unknown as AxisMap)" :calibration="calibration" :gyro-bias="(options.gyroBias as Vec3)" :stale="stale" @live-error="msg=>emit('log',msg,'error')" @apply-gyro-bias="onApplyGyroBias" @log="(msg,level)=>emit('log',msg,level)"/>

    <section class="card analysis-card">
      <div class="analysis-heading"><div class="section-title"><strong>1. 地磁硬铁 / 软铁校准</strong><HelpTip id="analysis-mag-help" label="地磁校准">需要同一设备在相同安装与磁环境下充分三维旋转。普通下落实验通常不具备完整校准覆盖。椭球校正只确定形状与偏置，不能仅凭这些数据确定绝对磁场强度或安装旋转。</HelpTip></div><div class="button-row"><button class="secondary" :disabled="!!busy" @click="calFile?.click()"><Upload :size="16"/>导入校准 JSON</button><button class="secondary" :disabled="!calibration||!!busy" @click="exportCalibration"><Download :size="16"/>导出校准 JSON</button></div></div>
      <input ref="calFile" hidden type="file" accept=".json" @change="importCalibration">
      <fieldset :disabled="!!busy"><div class="analysis-fields">
        <label>校准记录会话<select v-model.number="calibrationSession" :disabled="mode==='demo'||!loaded"><option v-if="mode==='demo'" :value="1">合成三维旋转段</option><option v-for="s in sessions" :key="s" :value="s">会话 {{s}}</option></select></label><label>校准开始 / s<input v-model.number="calFrom" type="number" min="0" max="600" step="0.1"></label><label>校准结束 / s<input v-model.number="calTo" type="number" min="0" max="600" step="0.1"></label><button class="soft-button analysis-field-action" :disabled="!ready||!!busy" @click="execute('fit')">拟合地磁椭球校准</button>
      </div></fieldset>
      <div v-if="calibration" class="analysis-calibration" data-calibration-ready="true"><div><strong>硬铁偏置 / µT</strong><span>{{calibration.bias.map(v=>fmt(v)).join('，')}}</span></div><div><strong>软铁校正矩阵 W</strong><code v-for="(row,i) in calibration.matrix" :key="i">{{row.map(v=>fmt(v,6)).join('  ')}}</code></div><div><strong>拟合质量</strong><span>相对 RMS {{fmt(calibration.residual===null?null:calibration.residual*100,3)}}% · 覆盖特征值比 {{fmt(calibration.coverage)}} · 条件比 {{fmt(calibration.condition)}} · 排除 {{calibration.rejected}} / {{calibration.samples}}</span></div></div>
      <label class="analysis-check"><input v-model="options.allowUncalibrated" type="checkbox" :disabled="!!busy">允许未校准地磁进行调试分析（会明确标记，不能当作已校准航向）</label>
    </section>

    <section class="card analysis-card">
      <div class="section-title"><strong>2. 安装轴与坐标约定</strong><HelpTip id="analysis-axes-help" label="分析坐标">每个下拉框表示统一坐标 X/Y/Z 从哪个原生轴读取。IMU 的加速度和陀螺仪使用同一右手旋转；LIS2MDL 原生为左手系，需要额外手性修正。默认地磁 −X/Y/Z 只是修正手性的候选，不代表已完成板坐标映射。</HelpTip></div>
      <p class="analysis-description">请按记录所用板卡实测 IMU 与地磁安装轴。ICM-42688-P 和旧 BMI088 的轴映射及校准需分别验证。统一坐标采用右手 XYZ；世界坐标为北-西-上（NWU），姿态使用 ZYX 欧拉角。</p>
      <fieldset :disabled="!!busy"><div class="analysis-axis-grid"><strong>统一坐标 ← 原生轴</strong><span>X</span><span>Y</span><span>Z</span><label>IMU 加速度 / 陀螺</label><select v-for="(_,i) in imuMap" :key="'imu'+i" v-model.number="imuMap[i]" :aria-label="'IMU 统一 '+['X','Y','Z'][i]"><option v-for="a in axisOptions" :key="a.value" :value="a.value">{{a.label}}</option></select><label>LIS2MDL 地磁</label><select v-for="(_,i) in magMap" :key="'mag'+i" v-model.number="magMap[i]" :aria-label="'地磁 统一 '+['X','Y','Z'][i]"><option v-for="a in axisOptions" :key="a.value" :value="a.value">{{a.label}}</option></select></div></fieldset>
      <label class="analysis-check"><input v-model="options.axesConfirmed" type="checkbox" :disabled="!!busy">已确认所选映射将三传感器统一到同一右手坐标系（合成示例可自动确认，实板需验证）</label>
    </section>

    <details class="card analysis-card analysis-settings">
      <summary>3. 滤波、零偏与质量门限</summary>
      <fieldset :disabled="!!busy"><div class="analysis-fields">
        <label>均值 / 中值窗口（奇数）<input v-model.number="options.window" type="number" min="1" max="31" step="2"></label><label>一阶低通截止 / Hz<input v-model.number="options.cutoffHz" type="number" min="0.1" max="500"></label><label>标量卡尔曼 Q/R / s⁻¹<input v-model.number="options.filterQRatio" type="number" min="0.000001" step="0.1"></label>
        <label v-for="(name,i) in ['加速度 R / g²','陀螺 R / (deg/s)²','地磁 R / µT²']" :key="name">{{name}}<input v-model.number="options.filterR[i]" type="number" min="0.000001" step="0.001"></label>
        <label>EKF 陀螺噪声密度 / deg/s/√Hz<input v-model.number="options.gyroNoiseDeg" type="number" min="0.0001" step="0.1"></label><label>EKF 加速度方向 σ<input v-model.number="options.accDirectionNoise" type="number" min="0.001" step="0.01"></label><label>EKF 地磁方向 σ<input v-model.number="options.magDirectionNoise" type="number" min="0.001" step="0.01"></label><label>互补时间常数 / s<input v-model.number="options.complementaryTau" type="number" min="0.01" step="0.1"></label>
        <label>加速度模长容差 / g<input v-model.number="options.accTolerance" type="number" min="0.01" max="1" step="0.01"></label><label>地磁模长相对容差<input v-model.number="options.magTolerance" type="number" min="0.01" max="1" step="0.05"></label><label>地磁方向创新门限 / °<input v-model.number="options.magneticInnovationDeg" type="number" min="1" max="180"></label><label>陀螺断段门限 / s<input v-model.number="options.maxGap" type="number" min="0.01" max="1" step="0.01"></label><label>加速度最大龄期 / s<input v-model.number="options.accMaxAge" type="number" min="0.001" max="1" step="0.01"></label><label>地磁最大龄期 / s<input v-model.number="options.magMaxAge" type="number" min="0.001" max="2" step="0.01"></label>
        <label v-for="(_,i) in options.gyroBias" :key="'bias'+i">统一坐标 {{['X','Y','Z'][i]}} 陀螺零偏 / deg/s<input v-model.number="options.gyroBias[i]" type="number" min="-100" max="100" step="0.01"></label>
        <label>静止段开始 / s<input v-model.number="biasFrom" type="number" min="0" max="600" step="0.1"></label><label>静止段结束 / s<input v-model.number="biasTo" type="number" min="0" max="600" step="0.1"></label><button class="secondary analysis-field-action" :disabled="!ready||!!busy||!staticConfirmed" @click="execute('bias')">估计静止陀螺零偏</button>
      </div></fieldset>
      <label class="analysis-check"><input v-model="staticConfirmed" type="checkbox" :disabled="!!busy">确认选定区间内设备确实静止；均匀缓慢转动与恒定零偏无法仅靠统计区分</label>
    </details>

    <div class="analysis-run"><button class="primary" :disabled="!ready||!!busy||!options.axesConfirmed||(!calibration&&!options.allowUncalibrated)" @click="execute('analyze')"><Play :size="18"/>运行数据分析</button><button v-if="busy" class="secondary" @click="cancel"><Square :size="16"/>取消计算</button><button class="secondary" :disabled="!result||stale||!!busy" @click="exportCsv"><FileDown :size="16"/>导出姿态 CSV</button><button class="secondary" :disabled="!result||stale||!!busy" @click="exportReport"><Download :size="16"/>导出分析报告 JSON</button><span v-if="busy">{{Math.round(progress*100)}}%</span></div>
    <div v-if="message" class="analysis-message" :class="{error}" role="status">{{message}}</div>
    <p v-if="stale" class="analysis-message">分析参数、会话或校准已改变。当前曲线为上次结果，重新分析后才能导出。</p>

    <template v-if="result">
      <section class="card analysis-card"><div class="section-title"><strong>结果与质量统计</strong><span class="subtle-tag">{{methodNames[result.options.algorithm]}}</span></div><div class="analysis-quality"><span v-for="(value,key) in result.counts" :key="key">{{({inputAcceleration:'加速度输入',inputGyro:'陀螺输入',inputMagnetic:'地磁输入',output:'输出点',processedGyro:'区间陀螺帧',accUpdates:'加速度观测更新',magUpdates:'地磁观测更新',segments:'独立段',accRejected:'重力观测拒绝帧',magRejected:'地磁观测拒绝帧',overflowOrNonfinite:'溢出/非有限/近饱和',duplicates:'重复时间',invalidTime:'异常时间',unknownUnits:'未知单位',gyroClipped:'陀螺近饱和',singularEuler:'欧拉奇异区'})[key]||key}}：<strong>{{value.toLocaleString()}}</strong></span></div><ul class="analysis-warnings"><li v-for="text in result.warnings" :key="text">{{text}}</li></ul></section>
      <div class="analysis-chart-choice"><label>结果曲线<select v-model="chartGroup"><option v-for="g in groups" :key="g.key" :value="g.key">{{g.title}} / {{g.unit}}</option></select></label></div>
      <SignalChart :series="series" :gaps="segmentStarts" :title="currentGroup.title" :from="result.options.from" :to="result.options.to" :dark="dark" :simulated="result.meta.simulated" :session="result.meta.session" :utc-start-ms="result.meta.utcStartMs"/>
      <details class="card analysis-card analysis-preview"><summary>前 20 个输出点（完整结果请导出 CSV）</summary><div class="analysis-table"><table><thead><tr><th>时间 / s</th><th>横滚 / °</th><th>俯仰 / °</th><th>偏航 / °</th><th>Δ横滚 / °</th><th>Δ俯仰 / °</th><th>Δ偏航 / °</th><th>段</th></tr></thead><tbody><tr v-for="row in preview" :key="row[0]"><td>{{fmt(row[0])}}</td><td v-for="i in [1,2,3,4,5,6]" :key="i">{{fmt(row[i])}}</td><td>{{row[24]}}</td></tr></tbody></table></div></details>
    </template>

    <details open class="card analysis-card analysis-methods"><summary>所用算法、分析方法与限制</summary>
      <ol><li><strong>输入与时间。</strong>只分析一个会话内的完整 CRC 有效记录，按各传感器时间排序。异常下溢时间、缺失物理单位、重复时间、FIFO 溢出等有单独计数；原始日志和已有 CSV 不修改。不同采样率用因果保持对齐到陀螺时刻，只用过去的新鲜样本，重复保持值不重复作为 EKF 新观测。同一陀螺间隔内多余的加速度样本在预处理后对齐，未逐条作为独立观测使用；降低对齐速率时应采用低通抑制混叠。</li>
      <li><strong>地磁椭球校准。</strong>拟合 <code>(m−b)ᵀ A (m−b)=1</code>，以 Tukey 权重迭代最小二乘降低离群影响，拒绝非正定/病态矩阵。通过对称特征分解取得 <code>W=A½ / det(A)⅙</code>，应用 <code>m_cal=W(m−b)</code>；W 行列式归一，整体灵敏度不能由旋转轨迹独立确定。至少 300 个样本、6 个八分区且需通过三维覆盖、畸变与残差检查；拟合失败不能视为已校准。</li>
      <li><strong>预处理。</strong>均值和中值使用当前及过去的奇数窗口；一阶低通使用 <code>α=1−exp(−2πfcΔt)</code>；逐轴标量卡尔曼采用随机游走模型 <code>P⁻=P+R·(Q/R)·Δt，K=P⁻/(P⁻+R)</code>。这些均为因果滤波，会有延迟；与姿态 EKF 是两个不同步骤。滤波参数按物理单位调节，默认值不是实测噪声标定。</li>
      <li><strong>姿态 EKF。</strong>状态为归一化四元数 q，陀螺先扣手工/静止估计零偏，以相邻角速度均值和实际 Δt 作四元数指数传播；P 由四元数右乘转移矩阵和陀螺噪声密度预测。加速度和校准地磁单位向量作非线性观测，观测 Jacobian 用中心差分计算；Kalman 增益修正后使用 Joseph 形式更新协方差，并投影到单位四元数切空间。不在滤波中估计零偏状态。</li>
      <li><strong>其他姿态方法。</strong>互补法在陀螺传播姿态与倾斜补偿观测之间作四元数球面插值，观测权重为 <code>1−exp(−Δt/τ)</code>。电子罗盘法直接由加速度求横滚/俯仰，将校准磁向量去倾斜后求偏航，用作观测对照，不适合把运动加速度当作重力。</li>
      <li><strong>质量门控。</strong>加速度偏离 1 g、地磁模长/方向异常、样本过旧时不使用对应观测。陀螺断点和近饱和会重建独立段。自由下落时加速度不能可靠给出重力方向，磁干扰或轴映射错误也会使结果失真；滤波不能恢复缺失信息。</li>
      <li><strong>输出。</strong>右手体坐标 → NWU 世界坐标，欧拉顺序 ZYX，横滚绕 X、俯仰绕 Y、偏航绕 Z，角度单位 °。ψ 磁北向西为正；CSV 的顺时针磁航向为 <code>(−ψ) mod 360°</code>，不是经磁偏角修正的真北航向。Δ角是每段展开欧拉角相对首点的变化，俯仰近 ±90° 时应优先使用导出的 qw/qx/qy/qz。</li></ol>
      <p class="analysis-description">参考下列原始资料独立实现，未调用或声称等同厂商完整传感器融合库。算法、轴映射、校准、门限、数据来源 CRC32 和排除计数均写入分析报告。</p><ul class="analysis-references"><li v-for="s in references" :key="s.url"><a :href="s.url" target="_blank" rel="noreferrer">{{s.title}}</a></li></ul>
    </details>
  </div>
</template>
