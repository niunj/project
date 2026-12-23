import {listPublication} from './listing';
import './manager.css';
import {worldLobby} from './world-lobby';
import {experiments} from './experiments';
import {BrowserSession,element} from './client';
import {watchMonitor,type Snapshot} from './monitor';
import {runUrl,stateLabels} from './run-data';
import type {Project} from './design-panel';

const client=new BrowserSession();
const lobby=worldLobby(client);
const refreshArchives=experiments(client);
const versions=element<HTMLSelectElement>('version'), start=element<HTMLButtonElement>('start');
const filter=element<HTMLSelectElement>('filter'), search=element<HTMLInputElement>('search');
const feedback=element('feedback');
let projects:Project[]=[], selected:Project|undefined, latest:Snapshot|undefined, loaded='', online=false, busy=false, epoch=0;
const key=(p:Project)=>new URLSearchParams({project:p.project_id,revision:p.published_revision_id}).toString();
const share=element<HTMLButtonElement>('online-version');
function enable(){
  start.disabled=!online||busy||!selected||!versions.value;
  share.disabled=start.disabled||versions.value.startsWith('draft:');
}
versions.onchange=enable;
share.onclick=async()=>{
  if(!selected||share.disabled)return;
  busy=true;enable();list();versions.disabled=true;
  try{
    const result=await listPublication(client.call,selected,versions.value,versions.selectedOptions[0].text);
    if(result)feedback.textContent=result;
  }catch(e){feedback.textContent=String(e);}
  finally{busy=false;versions.disabled=false;list();enable();}
};
function list(){
  const visible=projects.filter(p=>[p.name,p.area,p.project_id].join(' ').toLowerCase().includes(search.value.toLowerCase()));
  element('projects').replaceChildren(...visible.map(p=>{
    const button=document.createElement('button');
    button.textContent=p.name;button.setAttribute('aria-current',String(p===selected));
    button.disabled=busy;button.onclick=()=>void choose(p);return button;
  }));
  if(!visible.length)element('projects').textContent='没有匹配的工程';
}
async function choose(p:Project){
  const current=++epoch;
  selected=p;list();versions.replaceChildren();enable();
  element('detail').hidden=false;
  element('project').textContent=p.name;
  element('area').textContent=[p.area,p.published_revision_id].filter(Boolean).join('  /  ');
  element('description').textContent=p.description||'';
  element<HTMLAnchorElement>('edit').href='/design?'+key(p)+'&node='+encodeURIComponent(client.node);
  const cover=element<HTMLImageElement>('cover');cover.hidden=true;
  cover.onload=()=>{if(current===epoch)cover.hidden=false;};
  if(p.thumbnail)cover.src=p.thumbnail;else cover.removeAttribute('src');
  const pinned=new URLSearchParams(location.search).has('node');
  history.replaceState(null,'','/workspace?'+key(p)+(pinned?'&node='+encodeURIComponent(client.node):''));
  feedback.textContent='读取版本…';
  const url='/projects/'+encodeURIComponent(p.project_id), q='?revision='+encodeURIComponent(p.published_revision_id);
  try{
    const [layout,publications]=await Promise.all([client.call<{revision:number}>(url+'/layout'+q),
      client.call<{entries:{snapshot_id:string;layout_revision:number}[]}>(url+'/layout-publications'+q)]);
    if(current!==epoch)return;
    versions.add(new Option('当前草稿 · v'+layout.revision,'draft:'+layout.revision));
    for(const item of publications.entries)versions.add(new Option('发布版 v'+item.layout_revision+' · '+item.snapshot_id.slice(0,8),item.snapshot_id));
    feedback.textContent='创建后从暂停状态开始，可在主控中运行。';
  }catch(e){
    if(current!==epoch)return;
    feedback.textContent=String(e)+' ';
    const retry=document.createElement('button');retry.textContent='重新读取';retry.onclick=()=>void choose(p);feedback.append(retry);
  }
  enable();
}
start.onclick=async()=>{
  if(!selected||start.disabled)return;
  const p=selected,v=versions.value;
  busy=true;enable();list();versions.disabled=true;
  feedback.textContent='正在提交…';
  try{
    const job=await client.call<{run_id:string}>('/runs','POST',{project_id:p.project_id,published_revision_id:p.published_revision_id,
      ...(v.startsWith('draft:')?{layout_revision:Number(v.slice(6))}:{layout_snapshot_id:v})});
    feedback.textContent='已提交 '+job.run_id+'，在下方查看进度。';filter.value='';
  }catch(e){feedback.textContent=String(e)+'，请核对实例列表及版本。';}
  finally{busy=false;versions.disabled=false;list();enable();}
};
function render(data:Snapshot){
  const {runs,scheduler}=data;
  const cluster=scheduler.cluster;
  const values=[['场景工程',projects.length],['本节点运行中',runs.filter(r=>r.state==='running').length],
    ['本节点待启动 / 异常',scheduler.waiting.length+' / '+runs.filter(r=>r.state==='fault').length],
    ['装备计算节点',cluster?.enabled?(cluster.online?cluster.nodes.length:'离线'):'本机']];
  element('summary').replaceChildren(...values.map(([name,value])=>{
    const div=document.createElement('div'),b=document.createElement('b');div.textContent=String(name);b.textContent=String(value);div.append(b);return div;
  }));
  const root=element('instances');
  const shown=runs.filter(r=>!filter.value||r.state===filter.value).sort((a,b)=>Number(b.run_id.slice(1))-Number(a.run_id.slice(1)));
  // Keep links and keyboard focus intact between tick updates.
  const signature=JSON.stringify(shown.map(r=>[r.run_id,r.generation_id,r.state,r.role,r.recoverable,r.error,projects.length]));
  if(root.dataset.key!==signature){
    root.dataset.key=signature;
    root.replaceChildren(...shown.map(r=>{
      const row=document.createElement('div');row.className='instance';
      const text=document.createElement('div'),title=document.createElement('b'),detail=document.createElement('small');
      title.textContent=(r.scenario_name||projects.find(p=>p.project_id===r.project_id&&p.published_revision_id===r.published_revision_id)?.name||r.project_id)+' · '+r.run_id;
      detail.textContent=(r.role==='operator'?'装备席 · ':r.role==='pilot'?'操纵席 · ':r.role==='observer'?'观察席 · ':'')+(stateLabels[r.state]||r.state)+(r.recoverable?' · 可恢复':'')+(r.error?' · '+r.error:'');
      text.append(title,detail);row.append(text,document.createElement('time'));
      for(const [label,path] of [['任务','/manager'],['主控','/simulation'],['显控','/display']]){
        if(path==='/manager'&&r.role&&r.role!=='owner')continue;
        const link=document.createElement('a');link.textContent=label;link.href=runUrl(path,r.run_id,client.node);row.append(link);
      }
      return row;
    }));
    if(!shown.length)root.textContent=filter.value?'没有匹配的实例':'暂无实例，请先选择工程并创建仿真。';
  }
  root.querySelectorAll('time').forEach((t,i)=>{
    const r=shown[i];
    if(t.dataset.tick!==r.clock.tick){
      t.textContent=r.clock.sim_time_s.toFixed(2)+' s';
      t.dataset.tick=r.clock.tick;
      t.dataset.serverMs=String(data.server_ms);
      t.dataset.arrivalMs=String(Date.now());
      t.dataset.stepMs=String(r.single_step_complete_ms??'');
      t.dataset.writeMs=String(r.checkpoint_ms??'');
    }
    t.title=r.single_step_complete_ms===undefined?'仿真时间':
      `最近单步（含测量等待） ${r.single_step_complete_ms.toFixed(1)} ms · 最近检查点写入 ${r.checkpoint_ms?.toFixed(1)??'—'} ms`;
  });
}
let nextCheck=0;
async function invitations(){
  if(!client.account||Date.now()<nextCheck)return;
  nextCheck=Date.now()+5000;
  const session=client.id;
  try{
    const {invitations}=await client.call<{invitations:{owner:string;project:string;revision:string}[]}>('/collaborations');
    if(session!==client.id)return;
    const root=element('invitations'),signature=JSON.stringify(invitations);
    if(root.dataset.key===signature)return;
    root.dataset.key=signature;
    root.replaceChildren(...invitations.map(entry=>{
      const a=document.createElement('a');
      a.href='/design?'+new URLSearchParams(entry);
      a.textContent=entry.owner+' · '+entry.project+' · 协作编辑 ↗';
      return a;
    }));
  }catch(e){if(session===client.id){
    const root=element('invitations');delete root.dataset.key;root.textContent='暂时无法同步协作邀请';
  }}
}
async function catalog(id:string){
  loaded=id;void refreshArchives();
  try{
    const result=await client.call<{projects:Project[]}>('/projects');
    if(id!==client.id)return;
    projects=result.projects;
    if(latest)render(latest);
    list();
    const q=new URLSearchParams(location.search);const p=projects.find(item=>item.project_id===q.get('project')&&item.published_revision_id===q.get('revision'))||projects[0];
    if(p)await choose(p);
  }catch(e){loaded='';element('projects').textContent=String(e);}
}
search.oninput=list;filter.onchange=()=>{if(latest)render(latest);};
watchMonitor(client,data=>{
  lobby.frame(data);latest=data;void invitations();element('identity').textContent=(data.account||'本地单用户')+'  /  '+data.scheduler.node;
  element('logout').hidden=!data.account;
  if(loaded!==client.id)void catalog(client.id);
  render(data);
}, ok=>{online=ok;lobby.online(ok);enable();},true);
