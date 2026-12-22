import assert from 'node:assert/strict';
import test from 'node:test';
import { DEFAULT_OPTIONS, COLUMNS } from '../src/analysis/types.ts';
import { decodePacket, demoPacket, encodePacket } from '../src/analysis/packet.ts';
import { analyze, analysisCsv, estimateGyroBias, filterStream, validateMap } from '../src/analysis/engine.ts';
import { fitMagnetometer, correctMag, validateCalibration } from '../src/analysis/calibration.ts';
import { DEG, compass, euler, inverseRotate, mv, norm, qEuler, qmul, wrap } from '../src/analysis/math.ts';
import { LiveAttitudeTracker, applyAttitudeCalibration, applyCalibrationToPose, bodyToNed, calibrateStaticSnapshots, computePoseCalibration, demoDepthSeries, nwuToNed, sampleDepthAtTime, samplePoseAtTime } from '../src/analysis/descent.ts';

const opts=(extra={})=>({...structuredClone(DEFAULT_OPTIONS),axesConfirmed:true,allowUncalibrated:true,filter:'none',from:0,to:3,...extra});
function stream(samples){return {t:Float64Array.from(samples.map(s=>s[0])),v:Float64Array.from(samples.flatMap(s=>s.slice(1,4))),flags:new Uint8Array(samples.length)};}
function input({duration=3,gyroHz=100,accHz=100,magHz=100,roll=0,pitch=0,yawRate=0,bias=[0,0,0],noise=0}={}){
  let seed=123456;
  const random=()=>{seed^=seed<<13;seed^=seed>>>17;seed^=seed<<5;return ((seed>>>0)/4294967296-0.5)*2;};
  const samples=(hz,kind)=>Array.from({length:Math.round(duration*hz)+1},(_,i)=>{
    const t=i/hz,q=qEuler(roll,pitch,yawRate*t*DEG);
    const v=kind===1?inverseRotate(q,[0,0,1]):kind===2?[-yawRate*Math.sin(pitch),yawRate*Math.sin(roll)*Math.cos(pitch),yawRate*Math.cos(roll)*Math.cos(pitch)].map((v,j)=>v+bias[j]):inverseRotate(q,[25,0,-40]);
    return [t,...v.map(v=>v+random()*noise*(kind===1?0.05:kind===2?0.3:0.8))];
  });
  const a=stream(samples(accHz,1)),g=stream(samples(gyroHz,2)),m=stream(samples(magHz,3));
  return {meta:{schema:'zjc-analysis-input-v1',session:7,utcStartMs:null,sourceCrc32:'test',simulated:true,counts:[a.t.length,g.t.length,m.t.length],invalidTime:0,unknownUnits:0,accelerationRange:24,gyroRange:2000,warnings:[]},acceleration:a,gyro:g,magnetic:m,duplicates:0};
}
const col=(r,name)=>Array.from({length:r.counts.output},(_,i)=>r.rows[i*COLUMNS.length+COLUMNS.indexOf(name)]);
const near=(a,b,tolerance=1e-4)=>assert(Math.abs(a-b)<tolerance,`${a} vs ${b}`);
const angularNear=(a,b,tolerance=0.02)=>near(wrap((a-b)*DEG)/DEG,0,tolerance);

for(const algorithm of ['ekf','complementary','compass'])test(`${algorithm}: recovers static tilted attitude and maintains unit quaternion`,()=>{
  const r=analyze(input({roll:23*DEG,pitch:-31*DEG}),opts({algorithm}),null);
  for(const x of col(r,'roll_deg'))near(x,23,0.01);
  for(const x of col(r,'pitch_deg'))near(x,-31,0.01);
  for(let i=0;i<r.rows.length;i+=COLUMNS.length)near(norm(Array.from(r.rows.slice(i+26,i+30))),1,1e-10);
});
for(const algorithm of ['ekf','complementary','compass'])test(`${algorithm}: tracks multi-turn yaw without a 360 degree delta jump`,()=>{
  const r=analyze(input({yawRate:300}),opts({algorithm}),null);
  near(col(r,'delta_yaw_deg').at(-1),900,0.05);
  angularNear(col(r,'yaw_deg').at(-1),900);
  angularNear(col(r,'heading_cw_deg').at(-1),-900);
});
test('EKF improves stationary noisy pitch over instantaneous eCompass observations',()=>{
  const r=analyze(input({duration:5,noise:1}),opts({to:5}),null);
  const rms=name=>Math.sqrt(col(r,name).slice(100).reduce((s,x)=>s+x*x,0)/(r.counts.output-100));
  assert(rms('pitch_deg')<rms('compass_pitch_deg')*0.8);
});
test('magnetometer observations are not reapplied as new measurements at gyro frequency',()=>{
  const r=analyze(input({gyroHz:1000,magHz:100}),opts({outputHz:20}),null);
  assert.equal(r.counts.processedGyro,3001);
  assert.equal(r.counts.magUpdates,301);
  assert(r.counts.output<70);
});
test('motion acceleration and magnetic disturbances are gated without changing source samples',()=>{
  const d=input({yawRate:20}),before=d.acceleration.v.slice();
  for(let i=100;i<200;i++){d.acceleration.v[i*3+2]=3;d.magnetic.v[i*3]=900;}
  const original=d.acceleration.v.slice();const r=analyze(d,opts(),null);
  assert(r.counts.accRejected>=100);assert(r.counts.magRejected>=100);
  near(col(r,'delta_yaw_deg').at(-1),60,0.2);
  assert.deepEqual(d.acceleration.v,original);assert.notDeepEqual(before,original);
});
test('stale magnetic data is rejected rather than silently reused forever',()=>{
  const d=input({yawRate:10});d.magnetic={t:d.magnetic.t.slice(0,1),v:d.magnetic.v.slice(0,3),flags:d.magnetic.flags.slice(0,1)};
  const r=analyze(d,opts(),null);assert(r.counts.magRejected>200);assert.equal(r.counts.magUpdates,1);
});
test('gaps create independent segments whose relative angles restart at zero',()=>{
  const d=input({yawRate:30});const keep=s=>{const rows=[];for(let i=0;i<s.t.length;i++)if(s.t[i]<1||s.t[i]>2)rows.push([s.t[i],...s.v.slice(i*3,i*3+3)]);return stream(rows);};
  d.gyro=keep(d.gyro);const r=analyze(d,opts(),null);
  assert.equal(r.counts.segments,2);const segments=col(r,'segment'),delta=col(r,'delta_yaw_deg');near(delta[segments.indexOf(2)],0);
});
test('FIFO overflow and original gyro saturation cannot be hidden by lowpass preprocessing',()=>{
  const d=input({yawRate:10});d.gyro.flags[100]=2;d.gyro.v[200*3]=1999;
  const r=analyze(d,opts({filter:'lowpass'}),null);
  assert(r.counts.overflowOrNonfinite>=1);assert.equal(r.counts.gyroClipped,1);assert(r.counts.segments>=3);
});
test('real LIS2MDL data must have a handedness correction and matching IMU maps',()=>{
  const d=input();d.meta.simulated=false;
  assert.throws(()=>analyze(d,opts(),null),/左手/);
  for(let i=0;i<d.magnetic.v.length;i+=3)d.magnetic.v[i]*=-1;
  const r=analyze(d,opts({magMap:[-1,2,3]}),null);near(col(r,'roll_deg').at(-1),0);
  assert.throws(()=>analyze(d,opts({magMap:[-1,2,3],gyroMap:[2,-1,3]}),null),/相同/);
});
test('rejects unconfirmed, repeated, reflective BMI axes and invalid numerical options',()=>{
  assert.throws(()=>validateMap([1,1,3]),/各一次/);assert.throws(()=>validateMap([-1,2,3],true),/右手/);
  for(const change of [{axesConfirmed:false},{from:2,to:1},{window:4},{outputHz:0},{cutoffHz:NaN},{filterR:[1,-1,1]}])assert.throws(()=>analyze(input(),opts(change),null));
  assert.throws(()=>analyze(input(),opts({allowUncalibrated:false}),null),/地磁校准/);
});
test('full 3D ellipsoid calibration recovers known hard iron and non-diagonal soft iron',()=>{
  const raw=[],transform=[[1.2,0.14,0.05],[0.14,0.8,-0.04],[0.05,-0.04,1.1]],bias=[8,-6,3];
  for(let i=0;i<1200;i++){const z=1-2*(i+0.5)/1200,phi=i*Math.PI*(3-Math.sqrt(5)),r=Math.sqrt(1-z*z),v=mv(transform,[r*Math.cos(phi)*50,r*Math.sin(phi)*50,z*50]).map((x,j)=>x+bias[j]);raw.push([i/100,...v]);}
  const d=input();d.magnetic=stream(raw);const c=fitMagnetometer(d,0,12);
  c.bias.forEach((v,i)=>near(v,bias[i],1e-5));assert(Math.abs(c.matrix[0][1])>0.01);
  const norms=raw.map(s=>norm(correctMag(s.slice(1),c)));assert(Math.max(...norms)-Math.min(...norms)<1e-4);
  assert(c.coverage>0.1);assert(c.residual<1e-6);
});
test('rejects insufficient and planar magnetic calibration data',()=>{
  const d=input();d.magnetic=stream(Array.from({length:500},(_,i)=>[i/100,50*Math.cos(i/40),50*Math.sin(i/40),2]));
  assert.throws(()=>fitMagnetometer(d,0,5),/病态|覆盖|椭球/);
  assert.throws(()=>fitMagnetometer(input(),0,0.5),/300/);
});
test('calibration validator rejects non-SPD matrices and malformed files',()=>{
  const c=fitMagnetometer(decodePacket(demoPacket()),0,19.9);
  assert.throws(()=>validateCalibration({...c,matrix:[[-1,0,0],[0,1,0],[0,0,1]]}),/正定/);
  assert.throws(()=>validateCalibration({...c,bias:[NaN,0,0]}),/无效/);
});
test('all causal preprocessing choices preserve DC and median suppresses an isolated spike',()=>{
  for(const filter of ['none','mean','median','lowpass','kalman']){
    const d=input();const result=filterStream(d.acceleration,[1,2,3],opts({filter}),1,null);for(let i=2;i<result.stream.v.length;i+=3)near(result.stream.v[i],1);
  }
  const d=input();d.acceleration.v[50*3+2]=10;
  const f=filterStream(d.acceleration,[1,2,3],opts({filter:'median'}),1,null);near(f.stream.v[50*3+2],1);
});
test('stationary bias estimation is explicit and rejects moving intervals',()=>{
  const bias=[0.2,-0.1,0.05],estimated=estimateGyroBias(input({bias}),0,1);estimated.forEach((x,j)=>near(x,bias[j],1e-8));
  assert.throws(()=>estimateGyroBias(input({yawRate:30}),0,1),/静止/);
  assert.throws(()=>estimateGyroBias(input(),-1,1),/区间/);
  const bad=input();bad.acceleration.flags.fill(2);assert.throws(()=>estimateGyroBias(bad,0,1),/有效静止/);
});
test('binary input codec rejects malformed lengths and sorts/deduplicates within sensor streams',()=>{
  const meta=input().meta;meta.counts=[3,0,0];const packet=encodePacket(meta,[{kind:1,t:1,v:[1,2,3],flags:1},{kind:1,t:0,v:[2,3,4],flags:0},{kind:1,t:1,v:[3,4,5],flags:1}]);
  const d=decodePacket(packet);assert.equal(d.duplicates,1);assert.deepEqual(Array.from(d.acceleration.t),[0,1]);
  assert.throws(()=>decodePacket(packet.slice(0,-1)),/长度/);
});
test('CSV exports every selected output point, flags, quaternion, and optional UTC',()=>{
  const d=input({yawRate:30});let r=analyze(d,opts(),null);let csv=analysisCsv(r);assert.equal(csv.charCodeAt(0),0xfeff);assert.equal(csv.trim().split('\r\n').length,r.counts.output+1);
  assert(csv.includes('delta_yaw_deg'));assert(csv.includes('qw,qx,qy,qz'));
  assert.equal(csv.split('\r\n')[1].split(',')[1],'');
  d.meta.utcStartMs=1793059200000;r=analyze(d,opts(),null);csv=analysisCsv(r);assert(csv.split('\r\n')[1].split(',')[2].endsWith('Z'));
});
test('NWU to NED mapping keeps +Z pointing downward for underwater depth',()=>{
  assert.deepEqual(nwuToNed([1,2,3]),[1,-2,-3]);
  const top=bodyToNed([1,0,0,0],[0,0,1]),bottom=bodyToNed([1,0,0,0],[0,0,-1]),front=bodyToNed([1,0,0,0],[1,0,0]);
  assert.deepEqual(top,[0,0,-1]);
  assert.deepEqual(bottom,[0,0,1]);
  assert.deepEqual(front,[1,0,0]);
  // +90 deg yaw in NWU (North -> West) maps body +X to -Y in NED (West = -East).
  const yawed=bodyToNed(qEuler(0,0,Math.PI/2),[1,0,0]);
  near(yawed[0],0,1e-9);near(yawed[1],-1,1e-9);near(yawed[2],0,1e-9);
});
test('offline descent replay interpolates quaternion and depth without blending across segment gaps',()=>{
  const d=input({roll:15*DEG,pitch:-10*DEG,yawRate:30});
  const r=analyze(d,opts({outputHz:10}),null);
  const depth={session:7,density:997,surfacePa:101325,invalidTime:0,invalidPressure:0,points:[{time:0,depthM:0,pressurePa:101325,temperatureC:21},{time:3,depthM:4.5,pressurePa:145324,temperatureC:20.4}]};
  const mid=samplePoseAtTime(r,depth,1.5);
  assert(mid);
  near(mid.depthM,2.25,1e-4);
  near(mid.rollDeg,15,0.05);
  near(mid.pitchDeg,-10,0.05);
  angularNear(mid.yawDeg,45,0.2);
  // Large depth gap returns null instead of stale interpolation.
  const sparse={...depth,points:[{time:0,depthM:0,pressurePa:101325,temperatureC:21},{time:20,depthM:4,pressurePa:140000,temperatureC:20}]};
  assert.equal(sampleDepthAtTime(sparse,10).depthM,null);
  const demo=demoDepthSeries();
  assert(demo.points.at(-1).depthM>4);
});
test('live attitude tracker fuses sensors snapshots and computes downward depth',()=>{
  const tracker=new LiveAttitudeTracker();
  const qTrue=qEuler(18*DEG,-22*DEG,35*DEG);
  const acc=inverseRotate(qTrue,[0,0,1]),magU=inverseRotate(qTrue,[24,0,-38]);
  const snap={
    initImu:0,initMag:0,initPressure:0,initFlash:0,readAcc:0,readGyro:0,readMag:0,
    accRaw:[0,0,0],gyroRaw:[0,0,0],magRaw:[0,0,0],
    accG:acc,gyroDps:[0,0,0],magUt:[-magU[0],magU[1],magU[2]],
    magFresh:true,pressurePa:Math.round(101325+3.2*997*9.80665),temperatureC:20.5,surfacePa:101325,simulated:false,
  };
  const pose=tracker.update(snap,1000,{imuMap:[1,2,3],magMap:[-1,2,3],calibration:null,gyroBias:[0,0,0],density:997,useMagnetometer:true});
  near(pose.depthM,3.2,0.01);
  near(pose.rollDeg,18,0.05);
  near(pose.pitchDeg,-22,0.05);
  angularNear(pose.yawDeg,35,0.1);
  assert.equal(pose.accUsed,true);
  assert.equal(pose.magUsed,true);
});
test('SO(3) attitude calibration levels mounting tilt without roll/pitch cross-coupling during pure yaw',()=>{
  const q0=qEuler(18*DEG,-12*DEG,47*DEG);
  const full=computePoseCalibration(q0,true,'pose-tare');
  const zeroed=euler(applyAttitudeCalibration(q0,full));
  near(zeroed[0]/DEG,0,1e-6);
  near(zeroed[1]/DEG,0,1e-6);
  near(zeroed[2]/DEG,0,1e-6);
  // Rotate the tilted-mounted board horizontally by +60 deg around world Z: roll & pitch must remain 0.
  const qYawed=qmul(qEuler(0,0,60*DEG),q0);
  const afterYaw=euler(applyAttitudeCalibration(qYawed,full));
  near(afterYaw[0]/DEG,0,1e-6);
  near(afterYaw[1]/DEG,0,1e-6);
  angularNear(afterYaw[2]/DEG,60,1e-4);
  // Level-only mode keeps world heading while zeroing roll and pitch.
  const levelOnly=computePoseCalibration(q0,false,'pose-tare');
  const leveled=euler(applyAttitudeCalibration(q0,levelOnly));
  near(leveled[0]/DEG,0,1e-6);
  near(leveled[1]/DEG,0,1e-6);
  assert(Math.abs(leveled[2]/DEG)>10);
});
test('static live calibration estimates gyro bias and mounting alignment, and rejects motion',()=>{
  const qMount=qEuler(14*DEG,-9*DEG,28*DEG);
  const acc=inverseRotate(qMount,[0,0,1]);
  const magU=inverseRotate(qMount,[24,0,-38]);
  const trueBias=[1.25,-0.8,0.45];
  const makeSnap=(gyroExtra=[0,0,0],accExtra=[0,0,0])=>({
    initImu:0,initMag:0,initPressure:0,initFlash:0,readAcc:0,readGyro:0,readMag:0,
    accRaw:[0,0,0],gyroRaw:[0,0,0],magRaw:[0,0,0],
    accG:acc.map((v,i)=>v+accExtra[i]),
    gyroDps:trueBias.map((v,i)=>v+gyroExtra[i]),
    magUt:[-magU[0],magU[1],magU[2]],
    magFresh:true,pressurePa:101325,temperatureC:22,surfacePa:101325,simulated:false,
  });
  const staticBurst=Array.from({length:20},(_,i)=>makeSnap([(i%2?0.05:-0.05),0,0],[0,0,(i%2?0.002:-0.002)]));
  const cal=calibrateStaticSnapshots(staticBurst,{imuMap:[1,2,3],magMap:[-1,2,3],calibration:null,useMagnetometer:true,zeroYaw:true});
  assert.equal(cal.samples,20);
  near(cal.gyroBias[0],1.25,1e-3);
  near(cal.gyroBias[1],-0.8,1e-3);
  near(cal.gyroBias[2],0.45,1e-3);
  const tracker=new LiveAttitudeTracker();
  const rawPose=tracker.update(staticBurst[0],1000,{imuMap:[1,2,3],magMap:[-1,2,3],calibration:null,gyroBias:cal.gyroBias,density:997,useMagnetometer:true});
  const aligned=applyCalibrationToPose(rawPose,cal);
  near(aligned.rollDeg,0,0.2);
  near(aligned.pitchDeg,0,0.2);
  angularNear(aligned.yawDeg,0,0.2);
  // Shaking burst must be rejected instead of producing bad bias.
  const movingBurst=Array.from({length:20},(_,i)=>makeSnap([i%2?15:-15,0,0]));
  assert.throws(()=>calibrateStaticSnapshots(movingBurst,{imuMap:[1,2,3],magMap:[-1,2,3],calibration:null,useMagnetometer:true,zeroYaw:true}),/晃动/);
});
