import './style.css';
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
  for (const id of leases.values()) void call('/leases/' + id, 'DELETE').catch(() => {});
  leases.clear();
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

async function runCommand(path: string, kind: LeaseKind, args: object, id?: number) {
  const current = run;
  if (!current || working) return;
  working = true;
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
  finally { working = false; }
}

function updatePlatforms(surface: Surface) {
  const rows = surface.platforms.map(p => {
    const lines = ['#' + p.platform_id];
    if (typeof p.yaw === 'number' && typeof p.speed === 'number')
      lines[0] += ` · 姿态航向 ${p.yaw.toFixed(1)}° · ${p.speed.toFixed(2)} m/s`;
    if (typeof p.latitude === 'number' && typeof p.longitude === 'number')
      lines.push(`${p.latitude.toFixed(6)}°, ${p.longitude.toFixed(6)}°`);
    return row(p.name, lines.join('\n'));
  });
  element('platforms').replaceChildren(...rows);
  controls = surface.prescribed_controls;
  const options = surface.platforms.filter(p => controls[p.platform_id]).map<[string, string]>(p => [String(p.platform_id), p.name]);
  updateChoices(platform, options);
  course.hidden = !options.length;
  speed.max = String(controls[platform.value]?.max_speed_mps ?? 0);
}

async function poll() {
  if (polling) return;
  polling = true;
  try {
    if (!client.id) {
      await client.open();
      projects = (await call<{ projects: Project[] }>('/projects')).projects;
      if (projects[0]) earth.show('simulation/' + projects[0].project_id, {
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
    const { runs } = await call<{ runs: Run[] }>('/runs');
    if (connection.dataset.online === 'false') feedback.textContent = '';
    connection.textContent = '服务在线'; connection.dataset.online = 'true';
    const expected = selectedRun;
    runList.replaceChildren(...runs.map(item => {
      const node = button(item.run_id + ' · ' + (stateLabels[item.state] ?? item.state), () => selectRun(item.run_id));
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
    run = current;
    title.textContent = projects.find(project => project.project_id === current.project_id)?.name ?? expected;
    const cloud=current.local_cloud;
    status.textContent = `${expected} · ${stateLabels[current.state] ?? current.state} · 第 ${current.clock.tick} 步 · ${current.clock.sim_time_s.toFixed(2)} s` + (cloud ? ` · 局部云场 v${cloud.revision} · 场步 ${cloud.field_tick} · 中心液水 ${(1000*cloud.centre_liquid_kg_m3).toPrecision(4)} g/m³` : '');
    closeRun.hidden = current.state !== 'stopped' && current.state !== 'fault';
    for (const node of playback.querySelectorAll<HTMLButtonElement>('[data-clock]')) {
      node.hidden = node.dataset.clock === 'recover' ? current.state !== 'fault' : current.state === 'fault';
      node.disabled = (!current.initialized && current.state !== 'fault') || (node.dataset.clock === 'step' && current.state !== 'paused') ||
        (node.dataset.clock === 'stop' && current.state === 'stopped');
    }
    detail.hidden = !current.initialized;
    if (current.error) feedback.textContent = current.error;
    if (!current.initialized) return;
    earth.show('run/' + current.run_id + '/' + current.generation_id, {
      run_id: current.run_id, expected_generation_id: current.generation_id
    }, 'tb',true,current.geo_anchor,!!current.radio_validation,!!current.local_cloud);
    radioControls.hidden=!current.radio_validation;
    if (current.radio_validation) {
      const empty=radioMode.options.length===0;
      updateChoices(radioMode,current.radio_validation.options.map(option=>[option.id,option.label]));
      if (empty || appliedRadioMode!==current.radio_validation.mode) radioMode.value=current.radio_validation.mode;
      appliedRadioMode=current.radio_validation.mode;
    } else {radioMode.replaceChildren();appliedRadioMode='';}
    earth.setMarkers((current.platforms??[]).flatMap(platform=>platform.latitude!==undefined && platform.longitude!==undefined
      ? [{name:platform.name,position:geographic(platform.latitude,platform.longitude,platform.altitude_m??0),world:true}] : []));

    const marker = scope;
    updatePlatforms({ platforms: current.platforms ?? [], prescribed_controls: current.prescribed_controls ?? {} });
    openDisplay.href = tabDisplay.href = runUrl('/display', current.run_id);
    const units = current.equipment ?? [];
    element('equipment-status').replaceChildren(...(units.length ? units.map(unit =>
      row(unit.name, (equipmentLabels[unit.kind] ?? unit.kind ?? '装备') + (unit.powered ? ' · 在役' : ' · 断电')))
      : [row('暂无装备', '')]));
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
  finally { working = false; }
});
course.addEventListener('submit', event => {
  event.preventDefault();
  const id = Number(platform.value);
  void runCommand('/platforms/' + id + '/commands', 'platform_control', {
    command_id: 'set_prescribed_course', arguments: { heading_deg: heading.valueAsNumber, speed_mps: speed.valueAsNumber }
  }, id);
});
platform.addEventListener('change', () => { speed.max = String(controls[platform.value]?.max_speed_mps ?? 0); });
void poll();
setInterval(() => void poll(), 450);
