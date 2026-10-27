import type { Matrix, Vec3 } from './types.ts';
export const DEG = Math.PI / 180;
export const norm = (v: number[]) => Math.hypot(...v);
export const dot = (a: number[], b: number[]) => a.reduce((s,v,i)=>s+v*b[i],0);
export const unit = (v: number[]) => { const n=norm(v); if(n<1e-12 || !Number.isFinite(n)) throw new Error('零向量不能归一化'); return v.map(x=>x/n); };
export const median = (v: number[]) => { if(!v.length)return NaN; const a=[...v].sort((x,y)=>x-y),i=a.length>>1;return a.length%2?a[i]:(a[i-1]+a[i])/2; };
export const wrap = (a: number) => ((a+Math.PI)%(2*Math.PI)+2*Math.PI)%(2*Math.PI)-Math.PI;
export const eye = (n: number): Matrix => Array.from({length:n},(_,i)=>Array.from({length:n},(_,j)=>i===j?1:0));
export const zeros = (r:number,c:number):Matrix => Array.from({length:r},()=>Array(c).fill(0));
export const transpose = (a:Matrix):Matrix => a[0].map((_,i)=>a.map(r=>r[i]));
export const mul = (a:Matrix,b:Matrix):Matrix => a.map(r=>b[0].map((_,j)=>r.reduce((s,v,k)=>s+v*b[k][j],0)));
export const mv = (a:Matrix,v:number[]):number[] => a.map(r=>dot(r,v));
export const add = (a:Matrix,b:Matrix):Matrix => a.map((r,i)=>r.map((v,j)=>v+b[i][j]));
export const sub = (a:Matrix,b:Matrix):Matrix => a.map((r,i)=>r.map((v,j)=>v-b[i][j]));
export const scale = (a:Matrix,s:number):Matrix => a.map(r=>r.map(v=>v*s));
export function inverse(a:Matrix): Matrix {
  const n=a.length, m=a.map((r,i)=>[...r,...eye(n)[i]]); let min=Infinity,max=0;
  for(let j=0;j<n;j++){
    let p=j;for(let i=j+1;i<n;i++)if(Math.abs(m[i][j])>Math.abs(m[p][j]))p=i;
    [m[j],m[p]]=[m[p],m[j]];const d=m[j][j];min=Math.min(min,Math.abs(d));max=Math.max(max,Math.abs(d));
    if(Math.abs(d)<1e-14 || max/min>1e12)throw new Error('矩阵病态，数据覆盖不足或噪声参数无效');
    for(let k=0;k<2*n;k++)m[j][k]/=d;
    for(let i=0;i<n;i++)if(i!==j){const f=m[i][j];for(let k=0;k<2*n;k++)m[i][k]-=f*m[j][k];}
  }
  return m.map(r=>r.slice(n));
}
export function eigenSymmetric(a:Matrix):{values:number[];vectors:Matrix}{
  const m=a.map(r=>[...r]),v=eye(3);
  for(let iter=0;iter<60;iter++){
    let p=0,q=1;for(const [i,j] of [[0,1],[0,2],[1,2]])if(Math.abs(m[i][j])>Math.abs(m[p][q])){p=i;q=j;}
    if(Math.abs(m[p][q])<1e-13)break;
    const angle=0.5*Math.atan2(2*m[p][q],m[q][q]-m[p][p]),c=Math.cos(angle),s=Math.sin(angle);
    const rot=eye(3);rot[p][p]=rot[q][q]=c;rot[p][q]=s;rot[q][p]=-s;
    const next=mul(mul(transpose(rot),m),rot);for(let i=0;i<3;i++)for(let j=0;j<3;j++)m[i][j]=next[i][j];
    const nv=mul(v,rot);for(let i=0;i<3;i++)for(let j=0;j<3;j++)v[i][j]=nv[i][j];
  }
  return {values:[m[0][0],m[1][1],m[2][2]],vectors:v};
}
export function qmul(a:number[],b:number[]):number[]{return [a[0]*b[0]-a[1]*b[1]-a[2]*b[2]-a[3]*b[3],a[0]*b[1]+a[1]*b[0]+a[2]*b[3]-a[3]*b[2],a[0]*b[2]-a[1]*b[3]+a[2]*b[0]+a[3]*b[1],a[0]*b[3]+a[1]*b[2]-a[2]*b[1]+a[3]*b[0]];}
export const conjugate=(q:number[])=>[q[0],-q[1],-q[2],-q[3]];
export const rotate=(q:number[],v:number[]):number[]=>qmul(qmul(q,[0,...v]),conjugate(q)).slice(1);
export const inverseRotate=(q:number[],v:number[])=>rotate(conjugate(q),v);
export function qEuler(roll:number,pitch:number,yaw:number):number[]{
  const [cr,sr,cp,sp,cy,sy]=[Math.cos(roll/2),Math.sin(roll/2),Math.cos(pitch/2),Math.sin(pitch/2),Math.cos(yaw/2),Math.sin(yaw/2)];
  return [cr*cp*cy+sr*sp*sy,sr*cp*cy-cr*sp*sy,cr*sp*cy+sr*cp*sy,cr*cp*sy-sr*sp*cy];
}
export function euler(q:number[]):Vec3 {const [w,x,y,z]=q;return [Math.atan2(2*(w*x+y*z),1-2*(x*x+y*y)),Math.asin(Math.max(-1,Math.min(1,2*(w*y-z*x)))),Math.atan2(2*(w*z+x*y),1-2*(y*y+z*z))];}
export function gyroStep(w:number[],dt:number):number[]{const angle=norm(w)*dt;if(angle<1e-12)return [1,0,0,0];return [Math.cos(angle/2),...unit(w).map(v=>v*Math.sin(angle/2))];}
export function slerp(a:number[],b:number[],t:number):number[]{
  let bb=[...b],c=dot(a,bb);if(c<0){bb=bb.map(v=>-v);c=-c;}c=Math.min(1,c);
  if(c>0.9995)return unit(a.map((v,i)=>v+t*(bb[i]-v)));
  const angle=Math.acos(c),s=Math.sin(angle);return a.map((v,i)=>(Math.sin((1-t)*angle)*v+Math.sin(t*angle)*bb[i])/s);
}
export function compass(a:number[],m:number[],fallbackYaw=0):Vec3{
  const roll=Math.atan2(a[1],a[2]),pitch=Math.atan2(-a[0],Math.hypot(a[1],a[2]));
  const level=rotate(qEuler(roll,pitch,0),m);
  return [roll,pitch,Math.hypot(level[0],level[1])<1e-9?fallbackYaw:Math.atan2(-level[1],level[0])];
}
