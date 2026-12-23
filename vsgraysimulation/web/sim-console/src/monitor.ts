import { BrowserSession, element } from './client';
import type { Run } from './run-data';

export type Task = {id:string; name?:string; type:string; state:string; pid?:number; published:number; published_per_s?:number;
  equipment_id?:number; policy?:string; subscribed?:boolean; consumers?:string[]; failures?:number; last_error?:string; skipped_steps?:number;
  remote?:boolean; node?:string; worker_slot?:number; mode?:string; bandwidth_hz?:number; period_seconds?:number; peak_lanes?:number;
  p95_ms?:number; backend?:string; depends_on?:string[]; completed_tick?:number; initialization_ms?:number; result_bytes?:number; snapshot_bytes?:number};
export type Instance = Run & {role?:'owner'|'observer'|'pilot'|'operator';single_step_complete_ms?:number;checkpoint_ms?:number;last_ack?:{job_id:string;state:string;error?:string}; published_revision_id:string; layout_snapshot_id:string; tasks?:Task[]; recoverable:boolean; wall_interval_p95_ms?:number;
  simulation_cycle_p95_ms?:number; measurement_pipeline?:{active_workers?:number; worker_count?:number; pending?:number; staged_ticks?:number; rpc_batches?:number; truth_ticks?:number}};
export type Snapshot = {account:string; sequence:number; server_ms:number; runs:Instance[]; scheduler:{node:string;
  resources:{cpu_busy_pct:number;ram_available_mib:number;gpu_busy_pct?:number;gpu_free_mib?:number;last_limit?:string};
  waiting:{run_id:string;queue_ms:number}[]; cluster?:{enabled:boolean; online:boolean; queued:number;
    nodes:Array<{id:string;draining?:boolean;assigned?:number;active:number;slots:number;heartbeat_ms:number;available_mib:number;backends:string[];cpu_pct?:number;gpu_pct?:number;gpu_free_mib?:number}>}}};

export function watchMonitor(client:BrowserSession, show:(frame:Snapshot)=>void, state:(online:boolean)=>void, brief:boolean|'control'=false, peer=false) {
  let suspended=false, controller:AbortController|undefined, failures=0, active=false;
  const label=element('connection');
  const update=(ok:boolean,message:string)=>{
    if(!peer){label.textContent=message;label.dataset.online=String(ok);}
    state(ok);
  };
  async function consume(){
    if (active) return;
    active=true;
    while(!suspended){
      let timeout=0;
      try{
        if(!client.id)await client.open();
        if(suspended)break;
        const stream=controller=new AbortController();
        const arm=()=>{window.clearTimeout(timeout);timeout=window.setTimeout(()=>stream.abort(),5500);};
        arm();
        // Use fetch rather than a session identifier in the event URL.
        const res=await fetch('/api/v1/monitor/stream'+(brief==='control'?'?view=control':brief?'?view=workspace':''),{headers:{'X-Client-Id':client.id},
          redirect:'error',cache:'no-store',signal:stream.signal});
        if(res.status===401)client.id='';
        if(!res.ok||!res.body||!res.headers.get('Content-Type')?.startsWith('text/event-stream'))throw Error('stream unavailable');
        const reader=res.body.pipeThrough(new TextDecoderStream()).getReader();
        let buffer='',received=false;
        while(!suspended){
          const {value,done}=await reader.read();
          if(done)break;
          buffer+=value;
          let end;
          while((end=buffer.indexOf('\n\n'))>=0){
            const packet=buffer.slice(0,end);
            buffer=buffer.slice(end+2);
            const data=packet.split('\n').find(s=>s.startsWith('data: '));
            if(!data)continue;
            const frame=JSON.parse(data.slice(6)) as Snapshot;
            if(frame.account!==client.account)throw Error('wrong monitor account');
            received=true;failures=0;arm();
            update(true,'实时同步');show(frame);
          }
        }
        if(!received)throw Error('empty stream');
      }catch{
        controller?.abort();
        if(suspended)break;
        update(false,'连接中断 · 正在重连');
        await new Promise(resolve=>setTimeout(resolve,Math.min(5000,350*2**Math.min(failures++,4))));
      }finally{window.clearTimeout(timeout);}
    }
    active=false;
  }
  window.addEventListener('pagehide',()=>{suspended=true;controller?.abort();});
  window.addEventListener('pageshow',e=>{if(e.persisted){suspended=false;void consume();}});
  const logout=document.getElementById('logout');
  if(logout&&!peer)logout.onclick=()=>{
    sessionStorage.removeItem('vsim.account');
    location.replace(location.pathname);
  };
  update(false,'正在连接');void consume();
}
