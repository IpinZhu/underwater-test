import type { AnalysisInput, Calibration, Matrix, Vec3 } from './types.ts';
import { eigenSymmetric, inverse, median, mul, mv, norm, transpose, zeros } from './math.ts';
import { vectorAt } from './packet.ts';
export function validateCalibration(value:unknown):Calibration{
  const c=value as Calibration;
  if(!c||c.schema!=='zjc-mag-calibration-v1'||!['ellipsoid-irls','manual'].includes(c.method)||!Array.isArray(c.bias)||c.bias.length!==3||!c.bias.every(Number.isFinite)||!Array.isArray(c.matrix)||c.matrix.length!==3||!c.matrix.every(r=>Array.isArray(r)&&r.length===3&&r.every(Number.isFinite))||!Number.isFinite(c.radius)||c.radius<=0)throw new Error('地磁校准文件格式、偏置或矩阵无效');
  for(let i=0;i<3;i++)for(let j=0;j<3;j++)if(Math.abs(c.matrix[i][j]-c.matrix[j][i])>1e-6)throw new Error('软铁校正矩阵必须对称正定；安装轴旋转请在轴映射中设置');
  const eig=eigenSymmetric(c.matrix).values;if(Math.min(...eig)<=0||Math.max(...eig)/Math.min(...eig)>20||Math.max(...eig)>100||Math.min(...eig)<0.01)throw new Error('校准矩阵非正定或畸变过大');
  if(typeof c.source!=='string'||!c.source.trim()||c.source.length>128||!(c.session===null||Number.isInteger(c.session)&&c.session>0)||!Number.isFinite(c.from)||!Number.isFinite(c.to)||c.from<0||c.to<c.from||c.to>600||!Number.isInteger(c.samples)||c.samples<0||!Number.isInteger(c.rejected)||c.rejected<0||c.rejected>c.samples||!Number.isFinite(c.condition)||c.condition<1||![c.residual,c.coverage].every(v=>v===null||Number.isFinite(v)&&v>=0))throw new Error('校准来源、区间或质量统计无效');
  return c;
}
export const correctMag=(v:number[],c:Calibration|null):Vec3=>c?mv(c.matrix,v.map((x,i)=>x-c.bias[i])) as Vec3:[...v] as Vec3;
export function fitMagnetometer(input:AnalysisInput,from:number,to:number):Calibration{
  if(!Number.isFinite(from)||!Number.isFinite(to)||from<0||to<=from||to>600)throw new Error('校准区间必须位于 0–600 秒内');
  const points:Vec3[]=[];for(let i=0;i<input.magnetic.t.length;i++){const t=input.magnetic.t[i],v=vectorAt(input.magnetic,i);if(t>=from&&t<=to&&!(input.magnetic.flags[i]&2)&&v.every(Number.isFinite)&&norm(v)>1e-6&&v.every(x=>Math.abs(x)<4800))points.push(v);}
  if(points.length<300)throw new Error('地磁校准至少需要 300 条有效三维旋转样本；单次下落通常不具备足够覆盖');
  const center=[0,1,2].map(j=>median(points.map(v=>v[j]))),scale=median(points.map(v=>norm(v.map((x,j)=>x-center[j]))));
  if(scale<1e-6)throw new Error('地磁数据缺少变化，不能拟合椭球');
  const p=points.map(v=>v.map((x,j)=>(x-center[j])/scale)),weights=new Float64Array(p.length).fill(1);let bias:number[]=[0,0,0],shape:Matrix=zeros(3,3),residuals:number[]=[];
  for(let iteration=0;iteration<5;iteration++){
    const normal=zeros(9,9),rhs=Array(9).fill(0);
    p.forEach(([x,y,z],i)=>{const d=[x*x,y*y,z*z,2*x*y,2*x*z,2*y*z,x,y,z],w=weights[i];for(let j=0;j<9;j++){rhs[j]+=w*d[j];for(let k=0;k<9;k++)normal[j][k]+=w*d[j]*d[k];}});
    const b=mv(inverse(normal),rhs),q=[[b[0],b[3],b[4]],[b[3],b[1],b[5]],[b[4],b[5],b[2]]];
    bias=mv(inverse(q),b.slice(6)).map(x=>-x/2);const k=1+bias.reduce((sum,x,i)=>sum+x*mv(q,bias)[i],0);shape=q.map(r=>r.map(x=>x/k));
    const eig=eigenSymmetric(shape).values;if(Math.min(...eig)<=1e-8)throw new Error('拟合结果不是正定椭球，请采集覆盖全部方向的独立校准记录');
    residuals=p.map(v=>{const d=v.map((x,j)=>x-bias[j]);return Math.sqrt(Math.max(0,d.reduce((sum,x,j)=>sum+x*mv(shape,d)[j],0)))-1;});
    const mid=median(residuals),sigma=Math.max(0.003,1.4826*median(residuals.map(v=>Math.abs(v-mid))));
    residuals.forEach((r,i)=>{const u=Math.abs(r-mid)/(4.685*sigma);weights[i]=u<1?(1-u*u)**2:0;});
  }
  const {values,vectors}=eigenSymmetric(shape),root=mul(mul(vectors,values.map((v,i)=>values.map((_,j)=>i===j?Math.sqrt(v):0))),transpose(vectors));
  const factor=(values.reduce((a,b)=>a*b,1))**(1/6),matrix=root.map(r=>r.map(x=>x/factor)),physicalBias=bias.map((v,j)=>center[j]+v*scale) as Vec3;
  const inliers=p.filter((_,i)=>weights[i]>0.1),octants=new Set(inliers.map(v=>v.reduce((mask,x,j)=>mask|(x>=bias[j]?1<<j:0),0)));
  const covariance=zeros(3,3);inliers.forEach(v=>{const d=v.map((x,j)=>x-bias[j]);for(let i=0;i<3;i++)for(let j=0;j<3;j++)covariance[i][j]+=d[i]*d[j]/inliers.length;});
  const coverageEig=eigenSymmetric(covariance).values,coverage=Math.min(...coverageEig)/Math.max(...coverageEig),condition=Math.sqrt(Math.max(...values)/Math.min(...values));
  const radius=scale/factor,rms=Math.sqrt(residuals.reduce((sum,r,i)=>sum+(weights[i]>0.1?r*r:0),0)/Math.max(1,inliers.length));
  if(inliers.length<300||inliers.length<points.length*0.7||octants.size<6||coverage<0.05||condition>10||rms>0.15||!Number.isFinite(radius))throw new Error('校准质量不合格：需覆盖至少 6 个八分区、充分三维翻转，且畸变和残差在合理范围内');
  return validateCalibration({schema:'zjc-mag-calibration-v1',method:'ellipsoid-irls',bias:physicalBias,matrix,radius,residual:rms,coverage,samples:points.length,rejected:points.length-inliers.length,condition,source:input.meta.sourceCrc32,session:input.meta.session,from,to});
}
