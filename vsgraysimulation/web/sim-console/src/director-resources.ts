import {element} from './client';

type Resource = {
  kind:string; node:string; name?:string; state:string; pid?:number; local?:boolean;
  cpu_pct?:number; gpu_pct?:number; heartbeat_ms?:number; rss_mib?:number;
  gpu_free_mib?:number; available_mib?:number; processes?:number;
  rate?:number; unit?:string; p95_ms?:number; rpc_p95_ms?:number; shared_batches?:number;
};
export type ResourceDetails = {
  nodes:Resource[]; processes:Resource[]; devices:Resource[]; cluster_enabled:boolean; cluster_online:boolean;
};
const roles:Record<string,string>={world:'世界推演',measurement:'装备计算',render:'三维渲染',encoder:'画面编码',view:'渲染及编码'};
const phases:Record<string,string>={ready:'就绪',running:'运行中',paused:'已暂停',idle:'空闲',busy:'计算中',online:'在线',
  offline:'离线',draining:'排空中',waiting_lease:'等待订阅',waiting_leases:'等待订阅',enabled:'工作中',off:'关机',
  parked:'挂起',loading:'加载中',warming:'预热中',queued:'排队中',fault:'异常',recovering:'恢复中',stopped:'已停止',standby:'待机',held:'保持'};
const panel=element<HTMLDialogElement>('compute-detail');
const button=element<HTMLButtonElement>('compute-open');
const body=element('compute-rows');
let details:ResourceDetails|undefined, previous='';
function draw(){
  if(!details||!panel.open)return;
  const key=JSON.stringify(details);
  if(previous===key)return;
  previous=key;
  const rows:HTMLTableRowElement[]=[];
  const fmt=(n?:number,unit='',digits=1)=>typeof n==='number'?n.toFixed(digits)+unit:'—';
  for(const [title,items] of [['计算节点',details.nodes],['后台进程',details.processes],['装备通道',details.devices]] as const){
    const section=document.createElement('tr');
    section.className='compute-section';
    const cell=section.insertCell();cell.colSpan=6;cell.textContent=title+'  ·  '+items.length;
    rows.push(section);
    for(const r of items){
      const node=r.kind==='node';
      const row=document.createElement('tr');
      row.dataset.kind=r.kind;
      const usage=node?'CPU '+fmt(r.cpu_pct,'%')+' · GPU '+fmt(r.gpu_pct,'%'):
        r.kind==='equipment'?(r.shared_batches?'含共享批次':r.p95_ms===undefined?'尚无样本':'独立批次'):
        r.rpc_p95_ms!==undefined?'往返 '+fmt(r.rpc_p95_ms,' ms',2):'内存 '+fmt(r.rss_mib,' MiB',0);
      const unit=r.unit==='step'?' 步/s':r.unit==='frame'?' 帧/s':' 份/s';
      const name=node?r.node:r.kind==='equipment'?r.name:roles[r.kind];
      const info=node?(r.local?'本机':('心跳 '+fmt(r.heartbeat_ms,' ms',0))):((r.node||'未分配')+(r.pid?' · '+r.pid:''));
      for(const value of [name??r.kind,info,phases[r.state]??r.state,fmt(r.p95_ms,'',2),fmt(r.rate,unit,2),usage])
        row.insertCell().textContent=value;
      rows.push(row);
    }
  }
  body.replaceChildren(...rows);
  element('compute-cluster').textContent=!details.cluster_enabled?'本机运行':details.cluster_online?'集群在线':'集群心跳超时';
}
button.onclick=()=>{panel.showModal();draw();};
element('compute-close').onclick=()=>panel.close();
export function showResources(data?:ResourceDetails){
  details=data;
  button.hidden=!data;
  if(!details){panel.close();body.replaceChildren();previous='';return;}
  draw();
}
