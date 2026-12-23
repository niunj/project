import './manager.css';
import { BrowserSession, element } from './client';
import { runUrl, stateLabels } from './run-data';

import { watchMonitor,type Snapshot,type Instance,type Task } from './monitor';

const client = new BrowserSession(), call = client.call;
const feedback = element('feedback');
const actions = Array.from(document.querySelectorAll<HTMLButtonElement>('[data-op]'));
let selected = new URLSearchParams(location.search).get('run') || '';
let current:Instance|undefined;
let busy=false, connected=false, focus='', generation='', lastSample=0;
const search=element<HTMLInputElement>('task-search');
let latest:Snapshot|undefined;
let wakeCommand:(()=>void)|undefined;
const historyMs:number[]=[];
function diagnostics(data:Snapshot){
  const s=data.scheduler, c=s.cluster, res=s.resources;
  const pct=(v?:number)=>typeof v==='number'&&v>=0?v.toFixed(0)+'%':'—';
  const gib=(v?:number)=>typeof v==='number'&&v>=0&&v<1e10?(v/1024).toFixed(1)+' GiB':'—';
  const stats=[['世界节点 CPU',pct(res.cpu_busy_pct)],['可用内存',gib(res.ram_available_mib)],
      ['世界节点 GPU',pct(res.gpu_busy_pct)],['可用显存',gib(res.gpu_free_mib)],['我的排队实例',String(s.waiting.length)]];
  element('resources').replaceChildren(...stats.map(([name,value])=>{
    const item=document.createElement('div'),n=document.createElement('b');item.textContent=name;n.textContent=value;item.append(n);return item;
  }));
  const fleet=element('fleet');
  fleet.replaceChildren(...(c?.nodes||[]).map(n=>{
    const row=document.createElement('div'),label=document.createElement('b'),desc=document.createElement('small');
    label.textContent=n.id+'   '+n.active+'/'+n.slots+' 槽'+(n.draining?' · 维护中':'');
    desc.textContent=n.backends.join(' · ')+' · 累计 '+(n.assigned??0)+' 项 • '+n.heartbeat_ms+' ms 心跳\n可用内存 '+gib(n.available_mib)+'\nCPU '+pct(n.cpu_pct)+' · GPU '+pct(n.gpu_pct)+'\n可用显存 '+gib(n.gpu_free_mib);
    row.append(label,desc);return row;
  }));
  if(!fleet.childElementCount)fleet.textContent=!c?.enabled?'本机计算':c.online?'等待节点注册':'调度器离线';
  const r=current,tasks=r?.tasks||[];
  if(generation!==r?.generation_id){
    generation=r?.generation_id||'';focus='';historyMs.length=0;lastSample=0;search.value='';
  }
  const alerts=element('alerts');alerts.replaceChildren();
  if(r?.error)alerts.textContent=r.error;
  if(c?.enabled&&!c.online)alerts.append('计算调度器已离线');
  for(const t of tasks.filter(t=>!t.equipment_id&&(t.failures||t.state==='fault'||t.state==='recovering'))){
    const b=document.createElement('button');
    b.textContent=(t.name||t.id)+' · '+(names[t.state]||t.state)+' · 累计故障 '+(t.failures||0)+' · 跳过 '+(t.skipped_steps||0)+' 步';
    b.onclick=()=>inspect(t.id);alerts.append(b);
  }
  if(!alerts.textContent)alerts.textContent='暂无故障记录';
  const time=data.server_ms;
  if(typeof r?.simulation_cycle_p95_ms==='number'&&time-lastSample>=900&&r.state==='running'){
    historyMs.push(r.simulation_cycle_p95_ms);lastSample=time;if(historyMs.length>60)historyMs.shift();
  }
  const canvas=element<HTMLCanvasElement>('trend'),ctx=canvas.getContext('2d')!;
  ctx.clearRect(0,0,canvas.width,canvas.height);
  const peak=Math.max(...historyMs,0);
  element('range').textContent=historyMs.length?'最近 '+historyMs.length+' 次 · 峰值 '+peak.toFixed(2)+' ms':'等待运行样本';
  ctx.fillStyle='#61d7c6';
  historyMs.forEach((v,i)=>{const h=52*v/Math.max(.01,peak);ctx.fillRect(600-(historyMs.length-i)*10,56-h,7,h);});
  const graph=element('topology');
  const steps=tasks.filter(t=>t.id.startsWith('stage.')||t.id==='world.time'||t.id.startsWith('worker.'));
  const key=JSON.stringify(steps.map(t=>[t.id,t.node,t.state,t.name,focus===t.id]));
  if(graph.dataset.key!==key){
    graph.dataset.key=key;
    graph.replaceChildren(...steps.map(t=>{
      const b=document.createElement('button');b.dataset.state=t.state;
      b.setAttribute('aria-pressed',String(t.id===focus));
      b.textContent=(t.name||(t.id==='world.time'?'世界时钟':t.id))+(t.node?' · '+t.node:'');
      b.onclick=()=>inspect(t.id);return b;
    }));
  }
  const t=tasks.find(item=>item.id===focus);
  const parent=t?.worker_slot===undefined?t:tasks.find(item=>item.id==='worker.'+t.worker_slot);
  const deps=t?.depends_on||(t?.type==='measurement_worker'?['stage.publication']:[]);
  const links=deps.map(id=>tasks.find(other=>other.id===id)?.name||id);
  const children=tasks.filter(v=>(focus==='stage.publication'&&v.type==='measurement_worker')||v.depends_on?.includes(focus)||(v.worker_slot!==undefined&&'worker.'+v.worker_slot===focus));
  const waiting=s.waiting.find(w=>w.run_id===r?.run_id);
  element('inspection').textContent=t?[
    t.name||t.id,names[t.state]||t.state,links.length?'依赖 '+links.join('、'):'',
    children.length?'下游 '+children.map(v=>v.name||v.id).join('、'):'',
    parent?.node?'节点 '+parent.node:'',parent?.initialization_ms?'初始化 '+parent.initialization_ms.toFixed(1)+' ms':'',
    parent?.snapshot_bytes?'快照 '+(parent.snapshot_bytes/1048576).toFixed(2)+' MiB':'',
    parent?.result_bytes?'回传 '+(parent.result_bytes/1048576).toFixed(2)+' MiB':'',parent?.last_error
  ].filter(Boolean).join('  ·  '):waiting?'已排队 '+(waiting.queue_ms/1000).toFixed(1)+' 秒 · '+(res.last_limit||'等待可用世界进程'):
    (r?.single_step_complete_ms===undefined?'':`最近单步（含测量等待） ${r.single_step_complete_ms.toFixed(1)} ms · 最近检查点写入 ${r.checkpoint_ms?.toFixed(1)??'—'} ms。 `)+
    '选择计算阶段或任务行，查看依赖、节点和最近异常。';
}
function inspect(id:string){
  focus=id;search.value='';
  if(latest)show(latest);
  element('inspection').scrollIntoView({block:'nearest'});
}
search.oninput=()=>{if(latest)show(latest);};
const names:Record<string,string> = {...stateLabels, standby:'装备待机',held:'单帧保持',recovering:'恢复中',warming:'等待新采样', busy:'计算中',ready:'就绪',idle:'待启动',queued:'排队中', enabled:'运行中', waiting_lease:'待订阅', off:'断电', preview:'预览'};
const types:Record<string,string> = {measurement_worker:'装备进程',cpu_stage:'计算阶段',cloud_field:'云场版本',time_advance:'时间推进',platform_motion:'平台运动',radar:'脉冲雷达',
  infrared:'红外',optical:'光学',navigation_truth:'导航',sonar_depth:'测深',equipment_visual:'装备预览'};
const picker=element<HTMLSelectElement>('equipment-task');
const controls=Array.from(document.querySelectorAll<HTMLButtonElement>('[data-task]'));
const policies:Record<string,string>={auto:'按需', continuous:'持续运行', stopped:'停用'};
function selectTask(){
  const t=current?.tasks?.find(item=>item.equipment_id===Number(picker.value));
  const text=t?.consumers?.join('、')||'无';
  element('task-detail').textContent=t ?
    '显控订阅 '+(t.subscribed?'有':'无')+' · 后台需求 '+text+' · 分组故障 '+(t.failures??0)+
    (t.last_error?' · 最近异常 '+t.last_error:'') : '';
  for(const b of controls){
    const mode=({start:'continuous',stop:'stopped',auto:'auto'} as Record<string,string>)[b.dataset.task!];
    b.setAttribute('aria-pressed',String(!!mode&&t?.policy===mode));
    b.disabled=!connected||busy||!t||!current?.initialized||['fault','stopped'].includes(current.state);
  }
}
picker.onchange=selectTask;
function show(data:Snapshot) {
  const cluster=data.scheduler.cluster;
  const fleet=cluster?.enabled ? cluster.online ?
    ' · 装备节点 '+cluster.nodes.length+' · 使用 '+cluster.nodes.reduce((n,v)=>n+v.active,0)+'/'+
    cluster.nodes.reduce((n,v)=>n+v.slots,0)+' · 排队 '+cluster.queued : ' · 装备调度离线' : '';
  element('node').textContent = (data.account || '本地单用户') + '  /  世界节点 ' + data.scheduler.node + fleet;
  element('node').title=cluster?.nodes?.map(v=>v.id+' · '+v.active+'/'+v.slots+' · 心跳 '+v.heartbeat_ms+' ms').join('\n') || '';
  element('logout').hidden = !data.account;
  // Losing a host seat must never retarget the next clock command to a private run.
  current = selected ? data.runs.find(r => r.run_id === selected) : data.runs[0];
  if(current)selected=current.run_id;
  diagnostics(data);
  history.replaceState(null, '', runUrl('/manager', selected));
  element<HTMLAnchorElement>('display').href = runUrl('/display', selected);
  element<HTMLAnchorElement>('sim').href = runUrl('/simulation', selected);
  const runs = element('runs');
  const signature=JSON.stringify([selected,busy,data.runs.map(r=>[r.run_id,r.state,r.generation_id])]);
  if(runs.dataset.key!==signature){
  runs.dataset.key=signature;
  runs.replaceChildren(...data.runs.map(r => {
    const b = document.createElement('button');
    b.textContent = (r.scenario_name||r.project_id) + ' · ' + r.run_id + ' / ' + (names[r.state] || r.state);
    b.setAttribute('aria-current',String(r.run_id === selected));
    b.onclick = () => { selected = r.run_id; feedback.textContent=''; if(latest)show(latest); };
    b.disabled = busy;
    return b;
  }));
  if (!data.runs.length) runs.textContent = '请先在场景设计或仿真主控中启动场景。';
  }
  const r = current;
  element('title').textContent = r ? (r.scenario_name||r.project_id) + ' / ' + r.run_id + ' · ' + (names[r.state] || r.state) : selected ? '实例已关闭或主控已交接，请重新选择' : '暂无仿真实例';
  const devices=r?.tasks?.filter(t=>t.policy&&t.equipment_id)||[];
  element('equipment-actions').hidden=!data.account||!devices.length;
  const options=devices.map(t=>[String(t.equipment_id),t.name||t.id]);
  const key=JSON.stringify([r?.generation_id,options]);
  if(picker.dataset.key!==key){
    picker.replaceChildren(...options.map(([id,name])=>new Option(name,id)));
    picker.dataset.key=key;
  }
  selectTask();
  const metrics = element('metrics');
  metrics.replaceChildren();
  if (r) for (const [label,value] of [
    ['仿真时间 (s)', r.clock.sim_time_s.toFixed(3)], ['已推进步数',r.clock.tick],
    ['推进间隔 P95 (ms)', r.wall_interval_p95_ms?.toFixed(2)],
    ['计算周期 P95 (ms)', r.simulation_cycle_p95_ms?.toFixed(2)],
    ['测量排队',r.measurement_pipeline?.pending?.toString()],
    ['在用进程 / 分组',r.measurement_pipeline?.worker_count ?
      r.measurement_pipeline.active_workers+' / '+r.measurement_pipeline.worker_count : undefined],
    ['累计处理步 / 批次',r.measurement_pipeline ? r.measurement_pipeline.truth_ticks + ' / ' + r.measurement_pipeline.rpc_batches : undefined],
    ['待合批步数',r.measurement_pipeline?.staged_ticks?.toString()]]) {
    if (!r.measurement_pipeline && !value && (label === '在用进程 / 分组' || label === '待合批步数' || label === '累计处理步 / 批次')) continue;
    const item = document.createElement('div'), number = document.createElement('b');
    item.textContent = label || ''; number.textContent = value ?? '—'; item.append(number); metrics.append(item);
  }
  for (const b of actions) {
    const op = b.dataset.op;
    b.disabled = !connected || busy || !data.account || !r || (op === 'recover' ? !r.recoverable :
      !r.initialized || ['stopped','fault'].includes(r.state) || (op === 'step' && r.state !== 'paused') ||
      (op === 'play' && r.state === 'running') || (op === 'pause' && r.state !== 'running'));
  }
  if (!data.account) feedback.textContent = '单用户模式请使用仿真主控操作。';
  element('tasks').replaceChildren(...(r?.tasks || []).filter(t=>
    [t.name,t.id,t.node,t.type,types[t.type]].join(' ').toLowerCase().includes(search.value.trim().toLowerCase())).map(task => {
    const row = document.createElement('tr');
    row.dataset.state=task.state;row.setAttribute('aria-selected',String(task.id===focus));
    row.onclick=()=>{if(task.policy&&task.equipment_id)picker.value=String(task.equipment_id);inspect(task.id);};
    const modes:Record<string,string> = {impulse:'等效脉冲',lfm:'线性调频',phase_code:'二相编码'};
    const detail = task.peak_lanes !== undefined ? (task.peak_lanes ? '峰值 ' + task.peak_lanes + ' 路' : '暂无工作项') :
      (modes[task.mode || ''] || task.mode || '—') + (task.bandwidth_hz ? ' · ' + task.bandwidth_hz/1e6 + ' MHz' : '');
    row.title = [task.backend,task.last_error].filter(Boolean).join(' · ');
    const policy=task.policy?' · '+policies[task.policy]:task.failures?' · 故障 '+task.failures+' · 跳过 '+(task.skipped_steps||0)+' 步':'';
    const process = task.worker_slot === undefined ? task.pid : (task.remote && task.node ? task.node+' · ' : '')+'组 '+(task.worker_slot+1)+' · '+(task.pid || '待启动');
    for (const value of [task.name || (task.id === 'world.time' ? '场景时钟' : task.id),types[task.type] || task.type,
      detail+policy,names[task.state] || task.state,process,task.period_seconds ? +(1000*task.period_seconds).toFixed(3) : '—',
      task.p95_ms?.toFixed(3),task.published,task.published_per_s?.toFixed(2)])
      row.insertCell().textContent = String(value ?? '—');
    return row;
  }));
}
async function execute(command:string, action?:string) {
  const r = current;
  if (!connected || !r || busy || (command === 'stop' && !confirm('保存检查点并停止实例 ' + r.run_id + '？'))) return;
  const equipment_id=Number(picker.value);
  if(action==='stop'&&!confirm('停用所选装备的全部采样？其他任务将继续运行。'))return;
  busy = true;
  element('runs').dataset.key='';
  selectTask();
  document.querySelectorAll<HTMLButtonElement>('[data-op], #runs button').forEach(b => b.disabled = true);
  const path = '/runs/' + r.run_id, expected_generation_id = r.generation_id;
  let lease = '';
  feedback.textContent = '等待后台确认…';
  try {
    lease = (await call<{lease_id:string}>(path + '/leases','POST',{kind:'run_control',expected_generation_id})).lease_id;
    const job = await call<{job_id:string}>(path + '/commands','POST',{
      expected_generation_id, command, control_lease_id:lease, expected_tick:r.clock.tick,
      ...(action?{equipment_id,action}:{})});
    const deadline = Date.now() + 95000;
    while (Date.now() < deadline) {
      const result=()=>latest?.runs.find(item=>item.last_ack?.job_id===job.job_id)?.last_ack;
      if(!result())await new Promise<void>(resolve=>{
        const timer=setTimeout(resolve,1200);
        wakeCommand=()=>{if(result()){clearTimeout(timer);resolve();}};
      });
      wakeCommand=undefined;
      const j = result()??await call<{state:string;error?:string}>('/jobs/' + job.job_id);
      if (j.state === 'succeeded') { feedback.textContent = '后台已确认'; return; }
      if (j.state === 'failed') throw new Error(j.error || '任务执行失败');

    }
    throw new Error('确认超时，请核对运行状态');
  } catch (error) { feedback.textContent = String(error); }
  finally {
    if (lease) await call('/leases/' + lease,'DELETE').catch(() => {});
    busy = false; if(latest)show(latest);
  }
}
controls.forEach(b=>{b.onclick=()=>void execute('equipment_task',b.dataset.task);});
actions.forEach(b => { b.disabled = true; b.onclick = () => void execute(b.dataset.op!); });
watchMonitor(client,data=>{
  latest=data;wakeCommand?.();
  if(!busy)show(data);
},online=>{
  connected=online;
  if(!online){actions.forEach(b=>b.disabled=true);controls.forEach(b=>b.disabled=true);}
});
