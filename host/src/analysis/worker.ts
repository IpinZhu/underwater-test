import { decodePacket, demoPacket } from './packet.ts';
import { fitMagnetometer } from './calibration.ts';
import { analyze, estimateGyroBias, mapVector } from './engine.ts';
import type { AnalysisOptions, Calibration } from './types.ts';
interface Request { id:number; action:'analyze'|'fit'|'bias'; buffer?:ArrayBuffer; demo:boolean; simulated:boolean; options:AnalysisOptions; calibration:Calibration|null; from:number;to:number }
const scope=self as unknown as { onmessage:((event:MessageEvent<Request>)=>void)|null; postMessage(message:unknown,transfer?:Transferable[]):void };
scope.onmessage=({data})=>{
  const send=(value:object,transfer?:Transferable[])=>scope.postMessage({id:data.id,...value},transfer);
  try {
    const input=decodePacket(data.demo?demoPacket():data.buffer!);input.meta.simulated=data.demo||data.simulated;
    if(data.action==='fit')send({type:'fit',calibration:fitMagnetometer(input,data.from,data.to)});
    else if(data.action==='bias')send({type:'bias',bias:mapVector(estimateGyroBias(input,data.from,data.to),data.options.gyroMap)});
    else {
      const result=analyze(input,data.options,data.calibration,ratio=>send({type:'progress',ratio}));
      send({type:'result',result},[result.rows.buffer as ArrayBuffer]);
    }
  } catch(error){send({type:'error',message:String(error instanceof Error?error.message:error)});}
};
