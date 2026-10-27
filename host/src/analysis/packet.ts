import type { AnalysisInput, InputMeta, Stream, Vec3 } from './types.ts';
import { inverseRotate, qEuler } from './math.ts';
export function encodePacket(meta:InputMeta, samples:{kind:number;t:number;v:number[];flags:number}[]):ArrayBuffer{
  const json=new TextEncoder().encode(JSON.stringify(meta)),buffer=new ArrayBuffer(16+json.length+samples.length*20),view=new DataView(buffer);
  new Uint8Array(buffer,0,4).set([85,87,65,73]);view.setUint32(4,1,true);view.setUint32(8,json.length,true);view.setUint32(12,samples.length,true);new Uint8Array(buffer,16,json.length).set(json);
  samples.forEach((s,i)=>{const o=16+json.length+i*20;view.setUint8(o,s.kind);view.setUint8(o+1,s.flags);view.setUint32(o+4,Math.round(s.t*1e6),true);s.v.forEach((v,j)=>view.setFloat32(o+8+j*4,v,true));});return buffer;
}
export function decodePacket(buffer:ArrayBuffer):AnalysisInput{
  if(buffer.byteLength<16 || buffer.byteLength>64*1024*1024)throw new Error('分析输入长度无效');
  const view=new DataView(buffer),magic=new TextDecoder().decode(new Uint8Array(buffer,0,4)),len=view.getUint32(8,true),count=view.getUint32(12,true);
  if(magic!=='UWAI'||view.getUint32(4,true)!==1||len>65536||16+len+count*20!==buffer.byteLength)throw new Error('分析输入格式或记录长度不匹配');
  const meta=JSON.parse(new TextDecoder().decode(new Uint8Array(buffer,16,len))) as InputMeta;
  if(meta.schema!=='zjc-analysis-input-v1'||meta.counts.length!==3||meta.counts.some(n=>!Number.isInteger(n)||n<0)||meta.counts.reduce((a,b)=>a+b,0)!==count)throw new Error('分析输入计数无效');
  const streams:Stream[]=meta.counts.map(n=>({t:new Float64Array(n),v:new Float64Array(n*3),flags:new Uint8Array(n)})),used=[0,0,0];
  for(let i=0;i<count;i++){
    const o=16+len+i*20,k=view.getUint8(o)-1;if(k<0||k>2)throw new Error('未知的分析记录类型');
    const index=used[k]++,s=streams[k];if(index>=s.t.length)throw new Error('分析记录分类计数不符');
    s.t[index]=view.getUint32(o+4,true)/1e6;s.flags[index]=view.getUint8(o+1);
    for(let j=0;j<3;j++)s.v[index*3+j]=view.getFloat32(o+8+j*4,true);
  }
  let duplicates=0;
  const sorted=streams.map(s=>{
    let ordered=true;for(let i=1;i<s.t.length;i++)if(s.t[i]<=s.t[i-1]){ordered=false;break;}
    if(ordered)return s;
    const ids=new Uint32Array(s.t.length);for(let i=0;i<ids.length;i++)ids[i]=i;ids.sort((a,b)=>s.t[a]-s.t[b]);
    const out:Stream={t:new Float64Array(s.t.length),v:new Float64Array(s.v.length),flags:new Uint8Array(s.flags.length)};let n=0;
    for(const i of ids){if(n&&s.t[i]===out.t[n-1]){duplicates++;continue;}out.t[n]=s.t[i];out.flags[n]=s.flags[i];for(let j=0;j<3;j++)out.v[n*3+j]=s.v[i*3+j];n++;}
    return {t:out.t.subarray(0,n),v:out.v.subarray(0,n*3),flags:out.flags.subarray(0,n)};
  });
  return {meta,acceleration:sorted[0],gyro:sorted[1],magnetic:sorted[2],duplicates};
}
export const vectorAt=(s:Stream,i:number):Vec3=>[s.v[i*3],s.v[i*3+1],s.v[i*3+2]];
/** A distinct physical synthetic fixture; never substitutes for a loaded device log. */
export function demoPacket():ArrayBuffer{
  const samples:{kind:number;t:number;v:number[];flags:number}[]=[],bias=[8,-5,3],gains=[1.3,0.8,1.1];
  // Full-sphere calibration motion, followed by a level +30 deg/s yaw sweep.
  for(let i=0;i<=3000;i++){
    const t=i/100,phase=t<20,roll=phase?2.4*Math.sin(t*0.9):0,pitch=phase?1.3*Math.sin(t*1.37):0,yaw=phase?t*1.7:(t-20)*Math.PI/6;
    const rd=phase?2.16*Math.cos(t*0.9):0,pd=phase?1.781*Math.cos(t*1.37):0,yd=phase?1.7:Math.PI/6;
    const q=qEuler(roll,pitch,yaw),a=inverseRotate(q,[0,0,1]),m=inverseRotate(q,[24,0,-38]);
    const gyro=[rd-yd*Math.sin(pitch),pd*Math.cos(roll)+yd*Math.sin(roll)*Math.cos(pitch),-pd*Math.sin(roll)+yd*Math.cos(roll)*Math.cos(pitch)].map(v=>v*180/Math.PI);
    for(const [kind,v] of [[1,a],[2,gyro],[3,m.map((x,j)=>x*gains[j]+bias[j])]] as [number,number[]][])samples.push({kind,t,v,flags:1});
  }
  return encodePacket({schema:'zjc-analysis-input-v1',session:1,utcStartMs:null,sourceCrc32:'synthetic-v1',simulated:true,counts:[3001,3001,3001],invalidTime:0,unknownUnits:0,accelerationRange:24,gyroRange:2000,warnings:['合成验证数据：前 20 秒三维旋转供地磁校准，后 10 秒水平偏航；不代表设备实测。']},samples);
}
