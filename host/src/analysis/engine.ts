import { COLUMNS } from './types.ts';
import type { AnalysisInput, AnalysisOptions, AnalysisResult, AxisMap, Calibration, Matrix, Stream, Vec3 } from './types.ts';
import { DEG, add, compass, dot, eigenSymmetric, euler, eye, gyroStep, inverse, inverseRotate, median, mul, mv, norm, qEuler, qmul, rotate, scale, slerp, sub, transpose, unit, wrap, zeros } from './math.ts';
import { correctMag, validateCalibration } from './calibration.ts';
import { vectorAt } from './packet.ts';
export function validateMap(map:AxisMap,proper=false){
  if(!Array.isArray(map)||map.length!==3||map.some(v=>!Number.isInteger(v)||Math.abs(v)<1||Math.abs(v)>3)||new Set(map.map(Math.abs)).size!==3)throw new Error('轴映射必须恰好包含 X、Y、Z 各一次');
  const a=map.map(v=>[0,1,2].map(j=>j===Math.abs(v)-1?Math.sign(v):0));
  const det=a[0][0]*(a[1][1]*a[2][2]-a[1][2]*a[2][1])-a[0][1]*(a[1][0]*a[2][2]-a[1][2]*a[2][0])+a[0][2]*(a[1][0]*a[2][1]-a[1][1]*a[2][0]);
  if(proper&&det<0)throw new Error('BMI088 轴映射必须保持右手系；地磁原生轴可单独修正手性');
  return det;
}
export const mapVector=(v:number[],map:AxisMap):Vec3=>map.map(axis=>Math.sign(axis)*v[Math.abs(axis)-1]) as Vec3;
export function validateOptions(o:AnalysisOptions){
  if(!o.axesConfirmed)throw new Error('请先确认三传感器已映射到同一右手坐标系');
  for(const m of [o.accMap,o.gyroMap])validateMap(m,true);validateMap(o.magMap);
  const limits:[string,number,number,number][]=[['开始时间',o.from,0,600],['结束时间',o.to,0,600],['输出频率',o.outputHz,1,200],['窗口',o.window,1,31],['低通截止频率',o.cutoffHz,0.1,500],['预处理 Q/R',o.filterQRatio,0.000001,10000],['加速度门限',o.accTolerance,0.01,1],['地磁门限',o.magTolerance,0.01,1],['地磁方向门限',o.magneticInnovationDeg,1,180],['陀螺噪声',o.gyroNoiseDeg,0.0001,100],['加速度方向噪声',o.accDirectionNoise,0.001,1],['地磁方向噪声',o.magDirectionNoise,0.001,1],['互补时间常数',o.complementaryTau,0.01,100],['断段门限',o.maxGap,0.01,1],['加速度最大龄期',o.accMaxAge,0.001,1],['地磁最大龄期',o.magMaxAge,0.001,2]];
  for(const [label,v,min,max] of limits)if(!Number.isFinite(v)||v<min||v>max)throw new Error(`${label} 须在 ${min}–${max} 之间`);
  if(o.to<=o.from||!Number.isInteger(o.window)||o.window%2!==1||o.filterR.length!==3||o.filterR.some(v=>!Number.isFinite(v)||v<=0)||o.gyroBias.length!==3||o.gyroBias.some(v=>!Number.isFinite(v)||Math.abs(v)>100))throw new Error('时间范围、奇数窗口或噪声/零偏参数无效');
  if(!['ekf','complementary','compass'].includes(o.algorithm)||!['none','mean','median','lowpass','kalman'].includes(o.filter))throw new Error('未知的分析方法');
}
export function filterStream(source:Stream,map:AxisMap,o:AnalysisOptions,kind:number,calibration:Calibration|null,gyroRange:number|null=null):{stream:Stream;invalid:number}{
  const out:Stream={t:source.t,v:new Float64Array(source.v.length),flags:source.flags};
  const queue:number[][]=[[],[],[]],state=[NaN,NaN,NaN],p=[1,1,1];let last=NaN,invalid=0;
  for(let i=0;i<source.t.length;i++){
    let v=vectorAt(source,i);if(kind===3)v=correctMag(v,calibration);v=mapVector(v,map);
    const dt=source.t[i]-last;
    const saturated=kind===2&&gyroRange!==null&&v.some(x=>Math.abs(x)>=gyroRange*0.98);
    if(source.flags[i]&2 || saturated || !v.every(Number.isFinite) || source.t[i]>600 || source.t[i]<0){out.v.fill(NaN,i*3,i*3+3);last=NaN;invalid++;continue;}
    if(!Number.isFinite(last)||dt>o.maxGap){state.fill(NaN);queue.forEach(q=>q.splice(0));p.fill(1);}
    for(let j=0;j<3;j++){
      const value=v[j];let filtered=value;
      if(!Number.isFinite(state[j])){state[j]=value;p[j]=o.filterR[kind-1];}
      if(o.filter==='mean'||o.filter==='median'){
        const q=queue[j];q.push(value);if(q.length>o.window)q.shift();filtered=o.filter==='mean'?q.reduce((a,b)=>a+b,0)/q.length:median(q);
      } else if(o.filter==='lowpass')filtered=state[j]+(1-Math.exp(-2*Math.PI*o.cutoffHz*Math.max(0,dt||0)))*(value-state[j]);
      else if(o.filter==='kalman'){
        const r=o.filterR[kind-1];p[j]+=r*o.filterQRatio*Math.max(0,dt||0);const k=p[j]/(p[j]+r);filtered=state[j]+k*(value-state[j]);p[j]*=1-k;
      }
      state[j]=filtered;out.v[i*3+j]=filtered;
    }
    last=source.t[i];
  }
  return {stream:out,invalid};
}
function normaliseCovariance(q:number[],p:Matrix,magnitude=1):Matrix{
  const projection=eye(4).map((r,i)=>r.map((v,j)=>(v-q[i]*q[j])/magnitude));
  const result=mul(mul(projection,p),transpose(projection));
  return result.map((r,i)=>r.map((v,j)=>(v+result[j][i])/2+q[i]*q[j]*1e-12+(i===j?1e-12:0)));
}
class QuaternionEkf {
  q:number[];p:Matrix=scale(eye(4),0.02);
  constructor(q:number[]){this.q=q;}
  predict(omega:number[],dt:number,noiseDeg:number){
    const dq=gyroStep(omega,dt),[w,x,y,z]=dq;
    const f=[[w,-x,-y,-z],[x,w,z,-y],[y,-z,w,x],[z,y,-x,w]];
    const [a,b,c,d]=this.q,g=[[-b,-c,-d],[a,-d,c],[d,a,-b],[-c,b,a]];
    this.q=unit(qmul(this.q,dq));this.p=normaliseCovariance(this.q,add(mul(mul(f,this.p),transpose(f)),scale(mul(g,transpose(g)),0.25*(noiseDeg*DEG)**2*dt)));
  }
  update(measurement:number[],reference:number[],sigma:number){
    const predicted=inverseRotate(this.q,reference),h=zeros(3,4),eps=1e-6;
    for(let j=0;j<4;j++){const plus=[...this.q],minus=[...this.q];plus[j]+=eps;minus[j]-=eps;const a=inverseRotate(unit(plus),reference),b=inverseRotate(unit(minus),reference);for(let i=0;i<3;i++)h[i][j]=(a[i]-b[i])/(2*eps);}
    const r=scale(eye(3),sigma*sigma),ht=transpose(h),s=add(mul(mul(h,this.p),ht),r),k=mul(mul(this.p,ht),inverse(s));
    const correction=mv(k,measurement.map((v,i)=>v-predicted[i])),raw=this.q.map((v,i)=>v+correction[i]);this.q=unit(raw);
    const ikh=sub(eye(4),mul(k,h));this.p=normaliseCovariance(this.q,add(mul(mul(ikh,this.p),transpose(ikh)),mul(mul(k,r),transpose(k))),norm(raw));
  }
}
function latest(s:Stream,index:number,t:number):number {while(index+1<s.t.length&&s.t[index+1]<=t+1e-9)index++;return index;}
export function analyze(input:AnalysisInput,o:AnalysisOptions,calibration:Calibration|null,onProgress:(ratio:number)=>void=()=>{}):AnalysisResult{
  validateOptions(o);
  if(!input.meta.simulated && validateMap(o.magMap)!==-1)throw new Error('原生 LIS2MDL 为左手坐标系，地磁映射必须包含手性修正，并由实板方向验证');
  if(!input.meta.simulated && o.accMap.some((v,i)=>v!==o.gyroMap[i]))throw new Error('同一 BMI088 的加速度与陀螺必须使用相同的安装轴映射');
  if(calibration)validateCalibration(calibration);else if(!o.allowUncalibrated)throw new Error('请先拟合或导入地磁校准；未经校准仅可在明确勾选后进行调试分析');
  if(!input.acceleration.t.length||!input.gyro.t.length||!input.magnetic.t.length)throw new Error('所选会话缺少有明确单位的三轴加速度、陀螺或地磁记录');
  const fa=filterStream(input.acceleration,o.accMap,o,1,null),fg=filterStream(input.gyro,o.gyroMap,o,2,null,input.meta.gyroRange),fm=filterStream(input.magnetic,o.magMap,o,3,calibration);
  const [a,g,m]=[fa.stream,fg.stream,fm.stream];
  const magneticNorms:number[]=[];for(let i=0;i<m.t.length;i++)if(m.t[i]>=o.from&&m.t[i]<=o.to){const n=norm(vectorAt(m,i));if(Number.isFinite(n)&&n>1e-6)magneticNorms.push(n);}
  const field=calibration?.radius??median(magneticNorms);if(!Number.isFinite(field)||field<1e-6)throw new Error('地磁幅值无效，不能建立磁北参考');
  const counts:Record<string,number>={inputAcceleration:a.t.length,inputGyro:g.t.length,inputMagnetic:m.t.length,output:0,processedGyro:0,accUpdates:0,magUpdates:0,segments:0,accRejected:0,magRejected:0,overflowOrNonfinite:fa.invalid+fg.invalid+fm.invalid,duplicates:input.duplicates,invalidTime:input.meta.invalidTime,unknownUnits:input.meta.unknownUnits,gyroClipped:0,singularEuler:0};
  const warnings=[...input.meta.warnings];
  if(o.filter==='lowpass')for(const [name,stream] of [['加速度',a],['陀螺',g],['地磁',m]] as const){
    const intervals:number[]=[];for(let i=1;i<stream.t.length&&intervals.length<1000;i++)if(stream.t[i]>=o.from&&stream.t[i]<=o.to&&stream.t[i]-stream.t[i-1]<=o.maxGap)intervals.push(stream.t[i]-stream.t[i-1]);
    const dt=median(intervals);if(Number.isFinite(dt)&&dt>0&&o.cutoffHz>=0.5/dt)warnings.push(`${name}低通截止频率达到或超过该流采样的奈奎斯特频率，请降低截止值；该设置不能作为可靠的抗混叠滤波。`);
  }
  let ia=-1,im=-1,lastA=-1,lastM=-1,lastTime=NaN,lastOmega:number[]|null=null,q:number[]|null=null,ekf:QuaternionEkf|null=null,referenceM:number[]=[1,0,0],nextOutput=0,segment=0,lastAngles:number[]|null=null,unwrapped=[0,0,0],origin=[0,0,0];const output:number[]=[];
  for(let i=0;i<g.t.length;i++){
    const t=g.t[i];if(t<o.from)continue;if(t>o.to)break;counts.processedGyro++;
    if(i%3000===0)onProgress((t-o.from)/(o.to-o.from));
    ia=latest(a,ia,t);im=latest(m,im,t);
    const av=ia>=0?vectorAt(a,ia):[NaN,NaN,NaN],mag=im>=0?vectorAt(m,im):[NaN,NaN,NaN],rawGyro=vectorAt(g,i),omega=rawGyro.map((v,j)=>(v-o.gyroBias[j])*DEG),an=norm(av),mn=norm(mag),dt=t-lastTime;
    const clipped=input.meta.gyroRange!==null&&vectorAt(input.gyro,i).some(v=>Math.abs(v)>=input.meta.gyroRange!*0.98);
    if(!omega.every(Number.isFinite)||clipped){if(clipped)counts.gyroClipped++;q=null;ekf=null;lastTime=NaN;lastOmega=null;continue;}
    let accValid=ia>=0&&t-a.t[ia]<=o.accMaxAge&&Number.isFinite(an)&&Math.abs(an-1)<=o.accTolerance&&Math.abs(norm(vectorAt(input.acceleration,ia))-1)<=o.accTolerance;
    let magValid=im>=0&&t-m.t[im]<=o.magMaxAge&&Number.isFinite(mn)&&Math.abs(mn/field-1)<=o.magTolerance&&Math.abs(norm(correctMag(vectorAt(input.magnetic,im),calibration))/field-1)<=o.magTolerance;
    if(Number.isFinite(lastTime)&&dt>o.maxGap){q=null;ekf=null;lastAngles=null;lastOmega=null;}
    if(!q){
      if(!accValid||!magValid){lastTime=t;lastOmega=omega;continue;}
      const initial=compass(av,mag),candidate=qEuler(...initial),worldM=unit(rotate(candidate,mag));
      if(Math.hypot(worldM[0],worldM[1])<0.1){lastTime=t;lastOmega=omega;continue;}
      referenceM=unit([Math.hypot(worldM[0],worldM[1]),0,worldM[2]]);q=candidate;ekf=new QuaternionEkf(q);segment++;counts.segments=segment;lastA=lastM=-1;lastAngles=null;nextOutput=t;
    } else if(dt>0&&dt<=o.maxGap){
      const w=omega.map((v,j)=>lastOmega?(v+lastOmega[j])/2:v);
      if(o.algorithm==='ekf'){ekf!.predict(w,dt,o.gyroNoiseDeg);q=ekf!.q;}
      else if(o.algorithm==='complementary')q=unit(qmul(q,gyroStep(w,dt)));
    }
    const freshA=accValid&&ia!==lastA,freshM=magValid&&im!==lastM;
    if(magValid&&freshM){const predicted=inverseRotate(q,referenceM),angle=Math.acos(Math.max(-1,Math.min(1,dot(unit(mag),predicted))))/DEG;if(angle>o.magneticInnovationDeg)magValid=false;}
    if(!accValid)counts.accRejected++;if(!magValid)counts.magRejected++;
    const observations=accValid&&magValid?compass(av,mag):null;
    let usedA=false,usedM=false;
    if(o.algorithm==='ekf'){
      if(freshA){ekf!.update(unit(av),[0,0,1],o.accDirectionNoise);lastA=ia;usedA=true;}
      if(freshM&&magValid){ekf!.update(unit(mag),referenceM,o.magDirectionNoise);lastM=im;usedM=true;}
      q=ekf!.q;
    } else if(o.algorithm==='complementary'){
      if(freshA){const angles=observations??compass(av,inverseRotate(q,referenceM),euler(q)[2]);if(!magValid)angles[2]=euler(q)[2];const elapsed=lastA>=0?a.t[ia]-a.t[lastA]:0.01;q=slerp(q,qEuler(...angles),1-Math.exp(-Math.max(0,elapsed)/o.complementaryTau));lastA=ia;usedA=true;usedM=magValid&&freshM;if(usedM)lastM=im;}
    } else {
      if(observations){q=qEuler(...observations);usedA=true;usedM=true;lastA=ia;lastM=im;}else{lastTime=t;lastOmega=omega;continue;}
    }
    if(usedA)counts.accUpdates++;if(usedM)counts.magUpdates++;
    const angles=euler(q);if(Math.abs(angles[1]/DEG)>85)counts.singularEuler++;
    if(!lastAngles){unwrapped=[...angles];origin=[...angles];}else unwrapped=angles.map((v,j)=>unwrapped[j]+wrap(v-lastAngles![j]));lastAngles=[...angles];
    if(t+1e-9>=nextOutput){
      const obs=observations??[NaN,NaN,NaN],flags=g.flags[i]|(ia>=0?a.flags[ia]:0)|(im>=0?m.flags[im]:0);
      output.push(t,...angles.map(v=>v/DEG),...unwrapped.map((v,j)=>(v-origin[j])/DEG),((-angles[2]/DEG)%360+360)%360,...obs.map(v=>v/DEG),...av,...rawGyro,...mag,an,mn,Number(usedA),Number(usedM),segment,flags,...q);
      nextOutput=t+1/o.outputHz;counts.output++;
    }
    lastTime=t;lastOmega=omega;
  }
  if(!counts.output)throw new Error('没有可用的姿态结果：检查时间区间、单位、轴映射、静止初始化、磁场和加速度质量');
  if(!calibration)warnings.push('未应用地磁校准，偏航仅供调试，不应视为已校准航向。');
  warnings.push('离线 NWU 右手坐标系，ZYX 欧拉角；偏航从磁北向西为正，顺时针磁航向另列 heading_cw_deg；未做磁偏角修正。');
  warnings.push('加速度含运动分量。自由下落或剧烈运动时重力约束可能不可用，系统依赖陀螺推算并可能漂移；门限不是精度保证。');
  if(counts.accRejected)warnings.push('部分帧未使用加速度重力约束；快速运动与自由下落期间的横滚/俯仰主要由陀螺传播。');
  if(counts.magRejected)warnings.push('部分帧未使用地磁观测；相关区间偏航依赖陀螺，可能漂移，不能解释为持续磁北校正。');
  if(counts.segments>1)warnings.push(`陀螺数据中断或饱和后重建了 ${counts.segments} 个独立段，相对角变化各段重新从零开始。`);
  if(counts.singularEuler)warnings.push('存在接近俯仰 ±90° 的样本，欧拉角有万向节奇异性；请同时查看导出的四元数。');
  if(counts.invalidTime||counts.unknownUnits||counts.overflowOrNonfinite||counts.duplicates)warnings.push('分析排除了异常时间、未知单位、溢出/非有限样本或重复时间；原始日志未修改，数量见质量统计。');
  onProgress(1);return {schema:'zjc-attitude-analysis-v1',meta:input.meta,options:o,calibration,columns:[...COLUMNS],rows:Float64Array.from(output),warnings,counts,duration:output[output.length-COLUMNS.length]-output[0]};
}
export function estimateGyroBias(input:AnalysisInput,from:number,to:number):Vec3{
  if(!Number.isFinite(from)||!Number.isFinite(to)||from<0||to>600||to<=from)throw new Error('静止区间须满足 0 ≤ 开始 < 结束 ≤ 600 秒');
  const samples:Vec3[]=[];let ai=-1;
  for(let i=0;i<input.gyro.t.length;i++){const t=input.gyro.t[i];if(t<from||t>to)continue;ai=latest(input.acceleration,ai,t);const v=vectorAt(input.gyro,i),a=ai<0?null:vectorAt(input.acceleration,ai);if(!a||input.acceleration.flags[ai]&2||!a.every(Number.isFinite)||!v.every(Number.isFinite)||t-input.acceleration.t[ai]>0.05||Math.abs(norm(a)-1)>0.05||input.gyro.flags[i]&2||input.meta.gyroRange!==null&&v.some(x=>Math.abs(x)>=input.meta.gyroRange!*0.98))continue;samples.push(v);}
  if(samples.length<50||to-from<0.5)throw new Error('零偏估计需要至少 0.5 秒、50 条有效静止样本且加速度模长接近 1 g');
  const mean=[0,1,2].map(j=>samples.reduce((s,v)=>s+v[j],0)/samples.length),std=[0,1,2].map(j=>Math.sqrt(samples.reduce((s,v)=>s+(v[j]-mean[j])**2,0)/samples.length));
  if(Math.max(...std)>0.3||Math.max(...mean.map(Math.abs))>5)throw new Error('选定区间不是可靠静止段，拒绝将真实角速度当成陀螺零偏');
  return mean as Vec3;
}
export function analysisCsv(result:AnalysisResult):string{
  const n=result.columns.length,lines=['session,utc_ms,utc_iso,analysis_method,mag_calibrated,simulated,source_crc32,'+result.columns.join(',')];
  for(let i=0;i<result.rows.length;i+=n){const row=Array.from(result.rows.subarray(i,i+n)),utc=result.meta.utcStartMs===null?null:result.meta.utcStartMs+Math.round(row[0]*1000);lines.push([result.meta.session,utc??'',utc===null?'':new Date(utc).toISOString(),result.options.algorithm,Number(!!result.calibration),Number(result.meta.simulated),result.meta.sourceCrc32,...row.map(v=>Number.isFinite(v)?v:'')].join(','));}
  return '\uFEFF'+lines.join('\r\n');
}
