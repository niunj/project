import {showResources} from './director-resources';
import './style.css';
import {watchMonitor} from './monitor';
import {operationPanel} from './operations';
import { motionText } from './run-data';
import { EarthViewport } from './earth-view';
import { ApiError, BrowserSession, element, installPanelToggle } from './client';
import type { Project } from './design-panel';
import { geographic } from './earth-geo';
import { equipmentLabels, row, runUrl, stateLabels, updateChoices, type Run, type Surface } from './run-data';

type LeaseKind = 'world' | 'run_control' | 'platform_control';

const projectList = element('projects'), runList = element('runs');
const connection = element('connection'), feedback = element('feedback');
const title = element('run-title'), status = element('run-status');
const playback = element('playback'), detail = element('detail');
const course = element<HTMLFormElement>('course'), platform = element<HTMLSelectElement>('platform');
const heading = element<HTMLInputElement>('heading'), speed = element<HTMLInputElement>('speed');
const openDisplay = element<HTMLAnchorElement>('open-display'), tabDisplay = element<HTMLAnchorElement>('tab-display');
const weatherForm=element<HTMLFormElement>('weather-edit');
const preset=element<HTMLSelectElement>('weather-preset');
const temp=element<HTMLInputElement>('air-temp');
const utcTime=element<HTMLSelectElement>('utc-time');
const utcMinute=element<HTMLSelectElement>('utc-minute'),utcSecond=element<HTMLSelectElement>('utc-second');
for(const picker of [utcTime,utcMinute,utcSecond]){
  const limit=picker===utcTime?24:60;
  for(let i=0;i<limit;i++)picker.add(new Option(String(i).padStart(2,'0'),String(i)));
}
const syncUtc=()=>{utcMinute.disabled=utcSecond.disabled=utcTime.value==='';};
utcTime.onchange=syncUtc;
const duration=element<HTMLInputElement>('weather-duration');
const applyWeather=element<HTMLButtonElement>('apply-weather');
const weatherName=(key?:string)=>Array.from(preset.options).find(o=>o.value===key)?.text??'—';
let weatherDraft='';
function updateDirector(current:Run,host:boolean){
  showResources(host?current.resource_details:undefined);
  const w=current.world_weather,r=current.resource_summary;
  const key=current.run_id+'/'+current.generation_id+'/'+w?.revision+'/'+current.access?.role;
  if(weatherDraft!==key){weatherForm.reset();syncUtc();weatherDraft=key;}
  element('director-role').textContent=host?'主控席':'只读观察';
  const sample=element('weather-sample');
  sample.textContent=w?weatherName(w.preset)+'　'+(w.temperature_k-273.15).toFixed(1)+' °C　风速 '+w.wind_speed_mps.toFixed(1)+' m/s'+
    (w.remaining_s>0?'\n→ '+weatherName(w.target_preset)+' · '+(w.target_temperature_k!-273.15).toFixed(1)+' °C · 剩余 '+w.remaining_s.toFixed(1)+' s':''):'等待世界采样';
  if(w?.utc_seconds!=null)sample.textContent+='\nUTC  '+new Date(1000*w.utc_seconds).toISOString().slice(11,19);
  sample.dataset.revision=w?.revision??'';
  weatherForm.hidden=!host||!w;
  const metric=(v?:number,unit='%')=>v===undefined?'—':v.toFixed(1)+unit;
  element('director-resources').textContent=r?
    r.node+' · '+r.tasks+' 项任务　待处理 '+(r.pending??'—')+(r.remote_nodes?.length?'\n计算节点 '+r.remote_nodes.join(' / '):'')+'\n节点 CPU '+metric(r.cpu_busy_pct)+'　GPU '+metric(r.gpu_busy_pct)+'\n仿真周期 P95　'+metric(r.cycle_p95_ms,' ms'):'等待资源采样';
  const manager=element<HTMLAnchorElement>('director-manager');
  manager.hidden=!host;manager.href=runUrl('/manager',current.run_id);
}
weatherForm.onsubmit=e=>{
  e.preventDefault();
  if(!run?.world_weather||run.access?.role!=='owner')return;
  if(!preset.value&&!temp.value&&!utcTime.value){feedback.textContent='请选择天气、气温或 UTC 时刻';return;}
  void runCommand('/commands','run_control',{command:'set_weather',expected_weather_revision:run.world_weather.revision,
    arguments:{...(utcTime.value?{utc_seconds:Number(utcTime.value)*3600+Number(utcMinute.value)*60+Number(utcSecond.value)}:{}),...(preset.value?{preset:preset.value}:{}),...(temp.value?{temperature_c:temp.valueAsNumber}:{}),duration_s:duration.valueAsNumber}});
};
const closeRun = element<HTMLButtonElement>('close-run');
const radioMode=element<HTMLSelectElement>('radio-validation-mode');
const radioControls=element('radio-validation-controls');
element('radio-validation-apply').addEventListener('click',()=>void runCommand('/commands','run_control',{
  command:'radio_validation',mode:radioMode.value
}));


const client = new BrowserSession();
const call = client.call;
const earth = new EarthViewport(call, () => client.id);
let projects: Project[] = [];
let run: Run | undefined;
let selectedRun = new URLSearchParams(location.search).get('run') ?? '';
const leases = new Map<string, string>();
let scope = 0, lastRenew = 0, working = false, polling = false;
let controls: Surface['prescribed_controls'] = {};
const operations=operationPanel(client,()=>run,notify);
const follow=element<HTMLButtonElement>('follow');
let observing=0,tracking=false,loaded='';
function track(on:boolean){
  tracking=on;follow.setAttribute('aria-pressed',String(on));follow.textContent=on?'停止跟随':'跟随平台';
}
function locate(id:number){
  const p=run?.platforms?.find(item=>item.platform_id===id);
  if(!p?.position)return;
  observing=id;
  if(controls[id])platform.value=String(id);
  speed.max=String(controls[platform.value]?.max_speed_mps??0);
  earth.focus(p.position);
}
element('locate').onclick=()=>locate(observing);
follow.onclick=()=>{track(!tracking);if(tracking)locate(observing);};
let appliedRadioMode='';
installPanelToggle();

function button(label: string, action: () => void) {
  const node = document.createElement('button'); node.textContent = label; node.addEventListener('click', action);
  return node;
}

function notify(error: unknown) {
  feedback.textContent = error instanceof Error ? error.message : String(error);
}

function resetScope() {
  showResources();
  for (const id of leases.values()) void call('/leases/' + id, 'DELETE').catch(() => {});
  leases.clear();
  observing=0;track(false);
  earth.clear();
  element('session-tools').hidden=true;
  ++scope;
}

function selectRun(id: string) {
  if (id === selectedRun) return;
  selectedRun = id;
  history.replaceState(null, '', runUrl('/simulation', id));
  openDisplay.href = tabDisplay.href = runUrl('/display', id);
  run = undefined;
  resetScope();
  platform.replaceChildren();
  detail.hidden = true;
  radioControls.hidden=true;
  appliedRadioMode='';
  closeRun.hidden = true;
  for (const button of playback.querySelectorAll<HTMLButtonElement>('[data-clock]')) {
    button.disabled = true;
    button.hidden = button.dataset.clock === 'recover';
  }
  feedback.textContent = '';
  element('platforms').replaceChildren();
  title.textContent = id ? '正在读取运行 ' + id : '请选择场景或运行会话';
  status.textContent = '';
}

async function acquire(current: Run, kind: LeaseKind, id?: number) {
  const key = kind + (id ?? '');
  const saved = leases.get(key);
  if (saved) return saved;
  const expected = scope;
  const options = { kind, expected_generation_id: current.generation_id,
    platform_id: kind === 'platform_control' ? id : undefined };
  const { lease_id } = await call<{ lease_id: string }>('/runs/' + current.run_id + '/leases', 'POST', options);
  if (scope !== expected) {
    void call('/leases/' + lease_id, 'DELETE').catch(() => {});
    throw new Error('运行会话已切换');
  }
  leases.set(key, lease_id);
  return lease_id;
}

function updateClockButtons() {
  applyWeather.disabled=working||!run?.initialized||run.access?.role!=='owner'||!['paused','running','waiting_for_leases'].includes(run.state);
  for (const node of playback.querySelectorAll<HTMLButtonElement>('[data-clock]')) {
    node.hidden = node.dataset.clock === 'recover' ? run?.state !== 'fault' : run?.state === 'fault';
    node.disabled = working || !run || run.state === 'stopped' || (!run.initialized && run.state !== 'fault') ||
      (node.dataset.clock === 'step' && run.state !== 'paused');
  }
}

async function runCommand(path: string, kind: LeaseKind, args: object, id?: number) {
  const current = run;
  if (!current || working) return;
  working = true;
  updateClockButtons();
  try {
    const lease = await acquire(current, kind, id);
    const { job_id } = await call<{ job_id: string }>('/runs/' + current.run_id + path, 'POST', {
      expected_generation_id: current.generation_id, control_lease_id: lease, ...args
    });
    feedback.textContent = '命令已提交，等待仿真确认';
    const deadline = Date.now() + 95000;
    while (Date.now() < deadline && selectedRun === current.run_id) {
      const job = await call<{ state: string; error?: string; applied_at?: { tick: string } }>('/jobs/' + job_id);
      if (job.state === 'succeeded') {
        if (selectedRun !== current.run_id) return;
        feedback.textContent = '仿真已确认 · 第 ' + (job.applied_at?.tick ?? '–') + ' 步'; return;
      }
      if (job.state === 'failed') throw new Error(job.error || '命令失败');
      await new Promise(resolve => setTimeout(resolve, 250));
    }
    if (selectedRun !== current.run_id) return;
    throw new Error('等待后台确认超时');
  } catch (error) { notify(error); }
  finally {
    if (client.account && kind === 'run_control' && current.run_id === selectedRun) {
      const lease = leases.get(kind);
      leases.delete(kind);
      if (lease) await call('/leases/' + lease, 'DELETE').catch(() => {});
    }
    working = false;
    updateClockButtons();
  }
}

function updatePlatforms(surface: Surface) {
  const rows = surface.platforms.map(p => {
    const lines = ['#' + p.platform_id];
    lines[0] += ' · '+motionText(p);
    if (typeof p.latitude === 'number' && typeof p.longitude === 'number')
      lines.push(`${p.latitude.toFixed(6)}°, ${p.longitude.toFixed(6)}°`);
    const entry=row(p.name, lines.join('\n'));
    entry.tabIndex=0;entry.setAttribute('role','button');entry.dataset.platform=String(p.platform_id);
    entry.setAttribute('aria-pressed',String(observing===p.platform_id));
    entry.onclick=()=>locate(p.platform_id);
    entry.onkeydown=e=>{if(e.key==='Enter'||e.key===' '){e.preventDefault();locate(p.platform_id);}};
    return entry;
  });
  const parent=element('platforms');
  if(rows.length!==parent.childElementCount||rows.some((r,i)=>r.dataset.platform!==(parent.children[i] as HTMLElement).dataset.platform))
    parent.replaceChildren(...rows);
  else rows.forEach((r,i)=>{
    const old=parent.children[i];
    old.setAttribute('aria-pressed',r.getAttribute('aria-pressed')!);
    if(old.textContent!==r.textContent)old.replaceChildren(...Array.from(r.childNodes));
  });
  controls = surface.prescribed_controls;
  const options = surface.platforms.filter(p => controls[p.platform_id]).map<[string, string]>(p => [String(p.platform_id), p.name]);
  updateChoices(platform, options);
  course.hidden = !!run?.scenario_id || !options.length;
  speed.max = String(controls[platform.value]?.max_speed_mps ?? 0);
}

async function sync(runs:Run[]) {
  if (polling) return;
  polling = true;
  try {
    if(loaded!==client.id){
      const clientId=client.id;
      if(loaded){resetScope();run=undefined;}
      projects = (await call<{ projects: Project[] }>('/projects')).projects;
      if(client.id!==clientId)return;
      loaded=clientId;
      if (!selectedRun && projects[0]) earth.show('simulation/' + projects[0].project_id, {
        project_id: projects[0].project_id, published_revision_id: projects[0].published_revision_id
      }, 'tb');
      projectList.replaceChildren(...projects.map(project => {
        const node = button(project.name, async () => {
          try {
            const path = '/projects/' + encodeURIComponent(project.project_id) + '/layout?revision=' +
              encodeURIComponent(project.published_revision_id);
            const {revision} = await call<{revision: number}>(path);
            const started = await call<{ run_id: string }>('/runs', 'POST', {
              project_id: project.project_id, published_revision_id: project.published_revision_id, layout_revision: revision
            });
            selectRun(started.run_id);
          } catch (error) { notify(error); }
        });
        node.dataset.kind = 'project';
        return node;
      }));
    }

    if (connection.dataset.online === 'false') feedback.textContent = '';
    connection.textContent = '服务在线'; connection.dataset.online = 'true';
    const expected = selectedRun;
    runList.replaceChildren(...runs.map(item => {
      const node = button((item.scenario_name?item.scenario_name+" · ":"")+item.run_id + ' · ' + (stateLabels[item.state] ?? item.state), () => selectRun(item.run_id));
      node.dataset.run = item.run_id;
      node.dataset.kind = item.state;
      node.setAttribute('aria-pressed', String(item.run_id === expected));
      return node;
    }));
    const current = runs.find(item => item.run_id === expected);
    if (!current) {
      if (expected) selectRun('');
      return;
    }
    if (run && run.generation_id !== current.generation_id) resetScope();
    const host=current.access?.role==='owner';
    if(run?.access?.revision!==current.access?.revision){
      for(const key of leases.keys())if(key.startsWith('platform_control')&&!current.prescribed_controls?.[key.slice(16)])leases.delete(key);
    }
    run = current;
    operations(current);
    playback.hidden=!host;
    updateDirector(current,host);
    if(!current.platforms?.some(p=>p.platform_id===observing)){
      observing=current.platforms?.[0]?.platform_id??0;
      track(false);
    }
    title.textContent = current.scenario_name ?? projects.find(project => project.project_id === current.project_id)?.name ?? expected;
    document.title=title.textContent+' · '+client.node+' / '+expected+' · 仿真主控';
    status.dataset.tick=current.clock.tick;status.dataset.state=current.state;status.dataset.revision=current.clock.state_revision??'';
    const cloud=current.local_cloud;
    status.textContent = `${expected} · ${stateLabels[current.state] ?? current.state} · 第 ${current.clock.tick} 步 · ${current.clock.sim_time_s.toFixed(2)} s` + (cloud ? ` · 局部云场 v${cloud.revision} · 场步 ${cloud.field_tick} · 中心液水 ${(1000*cloud.centre_liquid_kg_m3).toPrecision(4)} g/m³` : '');
    closeRun.hidden = !host || current.state !== 'stopped' && current.state !== 'fault';
    updateClockButtons();
    detail.hidden = !current.initialized;
    if (current.error) feedback.textContent = current.error;
    if(!current.initialized||current.state==='stopped'){
      if(!detail.hidden||element('earth').dataset.renderer)earth.clear();
      detail.hidden=true;return;
    }
    earth.show('run/' + current.run_id + '/' + current.generation_id, {
      run_id: current.run_id, expected_generation_id: current.generation_id
    }, 'tb',true,current.geo_anchor,!!current.radio_validation,!!current.local_cloud||!!current.scenario_id);
    radioControls.hidden=!current.radio_validation;
    if (current.radio_validation) {
      const empty=radioMode.options.length===0;
      updateChoices(radioMode,current.radio_validation.options.map(option=>[option.id,option.label]));
      if (empty || appliedRadioMode!==current.radio_validation.mode) radioMode.value=current.radio_validation.mode;
      appliedRadioMode=current.radio_validation.mode;
    } else {radioMode.replaceChildren();appliedRadioMode='';}
    const target=current.platforms?.find(p=>p.platform_id===observing)?.position;
    follow.disabled=element<HTMLButtonElement>('locate').disabled=!target;
    if(tracking&&(!target||!earth.follow(target)))track(false);
    earth.setMarkers((current.platforms??[]).flatMap(platform=>platform.latitude!==undefined && platform.longitude!==undefined
      ? [{name:platform.name,position:geographic(platform.latitude,platform.longitude,platform.altitude_m??0),world:true,select:()=>locate(platform.platform_id)}] : []));

    const marker = scope;
    updatePlatforms({ platforms: current.platforms ?? [], prescribed_controls: current.prescribed_controls ?? {} });
    openDisplay.href = tabDisplay.href = runUrl('/display', current.run_id);
    const units = current.equipment ?? [];
    const list=element('equipment-status'),key=JSON.stringify([current.run_id,units.map(u=>[u.id,u.name,u.kind,u.powered])]);
    if(list.dataset.key!==key){
      list.dataset.key=key;
      list.replaceChildren(...(units.length?units.map(unit=>{
        const entry=row(unit.name,(equipmentLabels[unit.kind]??unit.kind??'装备')+(unit.powered?' · 在役':' · 断电'));
        const open=document.createElement('a');open.textContent='独立显控 ↗';
        open.href=runUrl('/display',current.run_id)+'&equipment='+unit.id;open.target='_blank';
        // Same-origin tab inherits sessionStorage so credentials never enter the URL.
        open.rel='opener';
        entry.append(open);return entry;
      }):[row('暂无装备','')]));
    }
    await acquire(current, 'world');
    if (marker !== scope) return;
    if (Date.now() - lastRenew > 4000) {
      lastRenew = Date.now();
      await Promise.all(Array.from(leases, async ([key, lease]) => {
        try { await call('/leases/' + lease + '/renew', 'POST', {}); }
        catch { if (leases.get(key) === lease) leases.delete(key); }
      }));
    }
  } catch (error) {
    if (error instanceof ApiError && error.status === 401) { client.id = ''; resetScope(); earth.resetConnection(); }
    connection.textContent = '服务连接中断，正在重试'; connection.dataset.online = 'false'; notify(error);
  } finally { polling = false; }
}

for (const node of playback.querySelectorAll<HTMLButtonElement>('[data-clock]')) node.addEventListener('click', () => {
  void runCommand('/commands', 'run_control', { command: node.dataset.clock, expected_tick: run?.clock.tick });
});
closeRun.addEventListener('click', async () => {
  const current = run;
  if (!current || working) return;
  working = true;
  updateClockButtons();
  try {
    for (let attempt = 0; attempt < 12; ++attempt) {
      try {
        await call('/runs/' + current.run_id, 'DELETE');
        if (selectedRun === current.run_id) selectRun('');
        return;
      } catch (error) {
        if (!(error instanceof ApiError) || error.status !== 409) throw error;
        await new Promise(resolve => setTimeout(resolve, 200));
      }
    }
    throw new Error('后台正在关闭，请稍后重试');
  } catch (error) { notify(error); }
  finally { working = false; updateClockButtons(); }
});
course.addEventListener('submit', event => {
  event.preventDefault();
  const id = Number(platform.value);
  void runCommand('/platforms/' + id + '/commands', 'platform_control', {
    command_id: 'set_prescribed_course', arguments: { heading_deg: heading.valueAsNumber, speed_mps: speed.valueAsNumber }
  }, id);
});
platform.addEventListener('change', () => { locate(Number(platform.value));speed.max = String(controls[platform.value]?.max_speed_mps ?? 0); });
watchMonitor(client,data=>void sync(data.runs),online=>{
  if(!online){
    for(const id of ['playback','session-tools','detail','runs','projects'])element(id).inert=true;
  }else for(const id of ['playback','session-tools','detail','runs','projects'])element(id).inert=false;
},'control');
