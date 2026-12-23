import {BrowserSession,element} from './client';
import type {Snapshot,Task} from './monitor';
import {stateLabels} from './run-data';

type Person={operator?:boolean;account:string;online:boolean;platform_id:number;request?:number};
type Station={devices?:{id:number;name:string;owner:string;assigned:boolean}[];id:number;name:string;equipment:string[];operable:boolean;pilot:string};
type Roster={owner:string;revision:number;successor:string;people:Person[];stations:Station[]};
export type SharedWorld={
  name:string;run_id?:string;generation_id?:string;roster?:Roster;state:string;
  compute?:Task[];task_count?:number;simulation_cycle_p95_ms?:number;
  recoverable?:boolean;recovery_tick?:number;error?:string;
};
export type Scheduler=Snapshot['scheduler'] & {gpu_busy_pct?:number;gpu_free_mib?:number};
const names:Record<string,string>={...stateLabels,idle:'空闲',ready:'就绪',enabled:'工作中',waiting_lease:'等待订阅',
  queued:'排队中',warming:'准备中',standby:'待机',off:'断电',recovering:'恢复中'};
const value=(n:number|undefined,unit:string)=>n==null?'—':n.toFixed(1)+unit;
function label(tag:string,content:string){
  const e=document.createElement(tag);e.textContent=content;return e;
}

export function coordination(){
  const panel=element('coordination'), seats=element('seat-board'), report=element('workload');
  const feedback=element('lobby-message');
  let busy=false;
  function hide(){panel.hidden=true;delete seats.dataset.key;seats.replaceChildren();report.replaceChildren();}
  function show(session:BrowserSession,w:SharedWorld,resources:Scheduler){
    if(!w.roster||!w.run_id)return hide();
    const roster=w.roster, host=session.account===roster.owner;
    const path='/runs/'+w.run_id, expected_generation_id=w.generation_id;
    const key=JSON.stringify([session.node,session.account,w.run_id,w.generation_id,roster,w.state,w.recoverable,busy]);
    panel.hidden=false;
    function action(row:HTMLElement,title:string,op:string,who?:string,id?:number){
      const button=document.createElement('button');button.textContent=title;button.dataset.action=op;
      button.disabled=busy;
      button.onclick=async()=>{
        if(busy||seats.dataset.key!==key)return;
        if(op==='accept'&&!confirm('接任主控后，原主控将转为观察席。确认交接？'))return;
        if(op==='approve'){
          const station=roster.stations.find(s=>s.id===id);
          if(station&&station.pilot!==roster.owner&&!confirm('该平台当前由 '+station.pilot+' 操纵，确认交接给 '+who+'？'))return;
        }
        busy=true;button.disabled=true;
        try{
          if(op==='recover'){
            const lease=await session.call<{lease_id:string}>(path+'/leases','POST',{kind:'run_control',expected_generation_id});
            try{
              await session.call(path+'/commands','POST',{command:'recover',expected_generation_id,control_lease_id:lease.lease_id});
            }finally{await session.call('/leases/'+lease.lease_id,'DELETE').catch(()=>{});}
          }else{
            await session.call(path+'/coordination','POST',{action:op,expected_generation_id,expected_revision:roster.revision,
              account:who,...(op.endsWith("_equipment")?{equipment_id:id}:{platform_id:id})});
          }
          feedback.textContent=w.name+' · '+title+(op==='recover'?'已提交，请等待恢复到暂停状态':'已确认');
        }catch(error){feedback.textContent=String(error);}
        finally{busy=false;button.disabled=false;}
      };
      row.append(button);
    }
    if(seats.dataset.key!==key){
      seats.dataset.key=key;seats.replaceChildren();
      const heading=label('h3',w.name+'　/　'+session.node+' · '+w.run_id);
      seats.append(heading);
      const mine=roster.people.find(p=>p.account===session.account);
      for(const s of roster.stations){
        const row=document.createElement('div'), info=document.createElement('div');
        info.append(label('b',s.name),label('small',(s.operable?'操纵 · '+(s.pilot||'本机'):'自动运行')+'　'+s.equipment.join(' / ')));
        row.append(info);
        if(!host&&s.operable&&w.state!=='fault'){
          if(mine?.platform_id===s.id)action(row,'释放席位','release');
          else if(mine?.request===s.id)action(row,'撤回申请','cancel');
          else if(!mine?.request)action(row,'申请接管','request',undefined,s.id);
        }
        seats.append(row);
        for(const device of s.devices||[]){
          const line=document.createElement('div'),summary=document.createElement('div');
          summary.append(label('b',device.name),label('small',(device.assigned?'独立装备席 · ':'随平台 · ')+(device.owner||'本机')));
          line.append(summary);
          if(host){
            const select=document.createElement('select');
            select.setAttribute('aria-label',device.name+' 操作员');
            select.add(new Option('选择操作员',''));
            for(const person of roster.people)if(person.online&&person.account!==roster.owner&&person.account!==device.owner)
              select.add(new Option(person.account,person.account));
            const assign=document.createElement('span');
            select.onchange=()=>{
              assign.replaceChildren();
              if(select.value)action(assign,'分配','assign_equipment',select.value,device.id);
            };
            line.append(select,assign);
          }
          if(device.assigned&&(host||session.account===device.owner))
            action(line,host?'收回':'交还','return_equipment',undefined,device.id);
          seats.append(line);
        }
      }
      for(const p of roster.people){
        const row=document.createElement('div'),info=document.createElement('div');
        const role=p.account===roster.owner?'主控席':p.platform_id?'操纵席':p.operator?'装备席':'观察席';
        info.append(label('b',(p.account||'本机')+' · '+role),label('small',(p.online?'在线':'离线')+
          (p.request?'　申请 '+roster.stations.find(s=>s.id===p.request)?.name:'')));
        row.append(info);
        if(host&&p.account!==session.account){
          if(p.request){
            if(p.online)action(row,'批准','approve',p.account,p.request);
            action(row,'驳回','deny',p.account);
          }else if(p.platform_id)action(row,'收回','recall',p.account);
          if(!roster.successor&&p.online)action(row,'移交主控','offer',p.account);
        }
        if(roster.successor&&roster.successor===p.account){
          if(host)action(row,'撤回交接','withdraw');
          if(p.account===session.account){action(row,'接受主控','accept');action(row,'谢绝','withdraw');}
        }
        seats.append(row);
      }
      if(w.state==='fault'){
        const alert=label('div',w.error||'世界异常，等待主控恢复');
        if(host&&w.recoverable)action(alert,'恢复检查点','recover');
        seats.append(alert);
      }
    }
    report.hidden=!host;
    if(!host){report.replaceChildren();return;}
    const gpu=(busy?:number,free?:number)=>'GPU '+value(busy,'%')+' · 可用显存 '+(free==null?'—':free+' MiB');
    const summary=label('p',session.node+' 整机　'+gpu(resources.gpu_busy_pct,resources.gpu_free_mib)+
      '　仿真周期 P95 '+value(w.simulation_cycle_p95_ms,' ms')+'　检查点 '+(w.recovery_tick==null?'—':'第 '+w.recovery_tick+' 步'));
    const nodes=resources.cluster?.nodes||[];
    const fleet=nodes.map(n=>label('small',n.id+'　槽位 '+n.active+'/'+n.slots+'　'+gpu(n.gpu_pct,n.gpu_free_mib)+'　心跳 '+n.heartbeat_ms+' ms'));
    if(resources.cluster?.enabled&&!resources.cluster.online)fleet.push(label('small','装备调度服务离线'));
    const table=document.createElement('table');
    const head=table.createTHead().insertRow();
    for(const h of ['任务','节点 / 后端','状态','发布量','每秒发布'])head.append(label('th',h));
    const body=table.createTBody();
    for(const task of w.compute||[]){
      const row=body.insertRow();
      const backend=task.backend||'—';
      const node=task.remote?(task.node||'待分配'):session.node;
      for(const item of [task.name||'世界时钟',node+' / '+backend.split(' / ')[0],names[task.state]||task.state,
        String(task.published??'—'),value(task.published_per_s,'')])row.insertCell().textContent=item;
      row.title=backend;
    }
    const detail=label('small',(w.task_count||0)>16?'显示前 16 项，完整列表见任务管理':'');
    const signature=JSON.stringify([summary.textContent,fleet.map(n=>n.textContent),w.compute,detail.textContent]);
    if(!report.childElementCount||report.dataset.key!==signature){
      report.dataset.key=signature;report.replaceChildren(summary,...fleet,table,detail);
    }
  }
  return {show,hide};
}
