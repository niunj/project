import './style.css';
import { EarthViewport } from './earth-view';
import { DesignPanel, type Project } from './design-panel';
import { ModelPanel } from './model-panel';
import { ModelMeasurement } from './model-measurement';
import { ApiError, BrowserSession, element, installPanelToggle } from './client';

const client = new BrowserSession();
const call = client.call;
const earth = new EarthViewport(call, () => client.id);
const measurement = new ModelMeasurement(call, () => client.id, () => earth.modelCamera());
const studioElements = ['earth','earth-message','view-tools'].map(id => {
  const node=element(id);
  const anchor=document.createComment(id);
  node.before(anchor);
  return {node,anchor};
});
type Page = 'gallery' | 'design' | 'models';
let mode: Page = 'gallery';
let preferredModel: string | undefined;
let active: Project | undefined;
let projects: Project[] = [];
let connecting = false;
let nextCatalogCheck = 0;
const connection = element('connection');
const sweepButton=element<HTMLButtonElement>('model-sweep');
const sweepStatus=element('model-sweep-status');
const sweepDurationMs=12000;
let sweepTimer: number | undefined;

function stopSweep(completed = false) {
  if (sweepTimer===undefined) return;
  window.clearInterval(sweepTimer);
  sweepTimer=undefined;
  sweepButton.textContent='自动扫一圈';
  sweepButton.setAttribute('aria-pressed','false');
  sweepStatus.textContent=completed ? '已完成 360°' : '扫描已停止';
}

sweepButton.addEventListener('click',()=>{
  if (sweepTimer!==undefined) { stopSweep(); return; }
  const camera=earth.modelCamera();
  if (!camera || element('earth').dataset.renderer!=='vsg' || element('model-result-image').hidden) {
    sweepStatus.textContent='等待模型和传感图加载';
    return;
  }
  const began=performance.now(), yaw=camera.yaw_deg;
  sweepButton.textContent='停止扫描';
  sweepButton.setAttribute('aria-pressed','true');
  sweepStatus.textContent='0° / 360°';
  sweepTimer=window.setInterval(()=>{
    const angle=360*Math.min(1,(performance.now()-began)/sweepDurationMs);
    earth.setModelSweepYaw(yaw+angle);
    sweepStatus.textContent=Math.floor(angle)+'° / 360°';
    if (angle>=360) stopSweep(true);
  },80);
});
earth.onModelManualCamera=()=>stopSweep();
document.addEventListener('visibilitychange',()=>{ if (document.hidden) stopSweep(); });

const design = new DesignPanel(call, (project,layout) => {
  if (mode !== 'design') return;
  const {lat,lon,alt,heading_deg}=layout.geo_anchor;
  earth.show(`design/${project.project_id}/${project.published_revision_id}`+(project.owner?'/'+project.owner+'/'+layout.revision:''), {
    draft_owner:project.owner,
    project_id: project.project_id, published_revision_id: project.published_revision_id
  }, 'tb', true,lat!==undefined && lon!==undefined ? {lat,lon,alt,heading_deg} : undefined);
  earth.setMarkers(layout.objects.filter(object=>object.role==='target').map(object=>({
    name:object.label??object.id,select:()=>design.selectMarker(object.id),position:layout.positions[object.id]??object.position_m
  })));
}, id => location.assign('/simulation?run=' + encodeURIComponent(id)), position => earth.focus(position));
earth.onGroundPick=position=>{if (mode==='design') design.pickGround(position);};
const radarRays=element<HTMLInputElement>('model-rays');
const pickButton=element<HTMLButtonElement>('model-pick');
let picking=false;
function armCellPick(armed:boolean) {
  picking=armed;
  pickButton.setAttribute('aria-pressed',String(armed));
  pickButton.textContent=armed?'点击体素表面':'拾取体素';
}
pickButton.addEventListener('click',()=>{
  stopSweep();
  armCellPick(!picking);
});
element('earth').addEventListener('click',event=>{
  if (!picking || mode!=='models' || !(event instanceof MouseEvent)) return;
  if (earth.pickModelCell(event.clientX,event.clientY)) armCellPick(false);
});
const updateRadarRays=()=>{
  const product=element<HTMLSelectElement>('model-product').value;
  const radar=product==='rcs' || product==='echo';
  element('model-rays-toggle').hidden=!radar;
  earth.setModelRadarRays(radar && radarRays.checked);
};
radarRays.addEventListener('change',updateRadarRays);
element('model-product').addEventListener('change',updateRadarRays);

const models = new ModelPanel(call, async file => {
  const response = await fetch('/api/v1/models', {method: 'POST',
    headers: {'X-Client-Id': client.id, 'Content-Type': 'model/gltf-binary'},
    body: file, signal: AbortSignal.timeout(30000)});
  const result = await response.json();
  if (!response.ok) throw new Error(result.message ?? '无法导入 GLB');
  return result;
}, (entry, representation, rotation) => {
  if (mode === 'models') {
    earth.setModelPose(rotation);
    updateRadarRays();
    earth.show(`model/${entry.id}/${representation}`,{model_id: entry.id, representation}, 'tb');
    if (representation!=='voxel') armCellPick(false);
  }
}, (entry, sensor, status) => {
  if (mode !== 'models') return;
  if (sensor) measurement.show(entry.id,sensor);
  else {
    measurement.clear();
    element('model-result-status').textContent=status??'切换体素表面后计算传感图';
  }
}, experiment => {
  earth.setModelExperiment(experiment);
  if (experiment.mode!=='electromagnetic') stopSweep();
  sweepButton.closest<HTMLElement>('.model-sweep')!.hidden=experiment.mode!=='electromagnetic';
});
earth.onModelPoseDrag=(yaw,pitch)=>{ if (mode==='models') models.adjustPose(yaw,pitch); };
earth.onModelCell=hit=>{ if (mode==='models') models.pickCell(hit); };

function workspaceUrl(project: Project) {
  return '/design?' + new URLSearchParams({project:project.project_id,revision:project.published_revision_id});
}

function openProject(project: Project) {
  history.pushState(null,'',workspaceUrl(project));
  showPage('design',project);
}

function showPage(next: Page, project?: Project) {
  const previous = mode;
  const current = active;
  mode = next;
  for (const page of ['gallery','design','models'] as const) element(page).hidden = next !== page;
  document.body.dataset.mode = next;
  document.body.classList.toggle('model-mode',next === 'models');
  if (previous!==next) {
    for (const {node,anchor} of studioElements) {
      if (next==='models') element('model-viewport').append(node);
      else anchor.after(node);
    }
    element('earth').setAttribute('aria-label', next==='models'
      ? '三维模型。拖动观察，Shift 拖动调整模型姿态，滚轮缩放，双击复位'
      : '体素三维地球。拖动旋转，Shift 拖动平移，滚轮缩放，Alt 单击拾取，双击复位');
    if (next!=='models') measurement.clear();
    armCellPick(false);
    stopSweep();
    sweepStatus.textContent='';
  }
  element('view-tools').hidden = element('earth').hidden = element('render-status').hidden = next === 'gallery';
  element('toggle-panels').hidden = next !== 'design';
  element('data-source').textContent = next === 'models' ? '独立模型视口' : (project?.area||'工程地形')+' · WGS84';
  element('view-interaction-hint').textContent = next === 'models'
    ? '拖动观察 · Shift 拖动改姿态 · 滚轮缩放' : '拖动旋转 · Shift 拖动平移 · 滚轮缩放';
  if (next === 'gallery') {
    active = undefined;
    design.close();
    earth.clear();
    element('earth-message').hidden = true;
  } else if (next === 'models') {
    if (client.id) void models.show(preferredModel);
  } else if (project) {
    active = project;
    if (current !== project) void design.selectProject(project);
    else if (previous !== next) design.showPreview();
  }
}

function showRoute() {
  if (location.pathname === '/models') { showPage('models'); return; }
  const params = new URLSearchParams(location.search);
  const project = projects.find(item => item.project_id === params.get('project') &&
    (!params.get('revision') || item.published_revision_id === params.get('revision')));
  const owner=params.get('owner');
  showPage(project?'design':'gallery',project&&owner?{...project,owner}:project);
}

function renderCatalog() {
  element('project-cards').replaceChildren(...projects.map(project => {
    const link = document.createElement('a');
    link.href = workspaceUrl(project);
    link.className = 'project-card';
    if (project.thumbnail) {
      const img = document.createElement('img');
      img.src = project.thumbnail;
      img.alt = (project.area ?? project.name) + '场景截图';
      link.append(img);
    }
    const info = document.createElement('div');
    const title = document.createElement('h2');
    title.textContent = project.name;
    const area = document.createElement('small');
    area.textContent = project.area ?? '';
    const description = document.createElement('p');
    description.textContent = project.description ?? '';
    info.append(title,area,description);
    link.append(info);
    link.addEventListener('click',event => {
      if (event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return;
      event.preventDefault();
      openProject(project);
    });
    return link;
  }));
  element('gallery-status').textContent = projects.length ? '' : '目录中暂无场景工程';
}

function bindLink(id: string, action: () => void) {
  element(id).addEventListener('click',event => {
    if (event instanceof MouseEvent && (event.ctrlKey || event.metaKey || event.shiftKey || event.altKey)) return;
    event.preventDefault();
    action();
  });
}
const gallery = () => { history.pushState(null,'','/design'); showPage('gallery'); };
bindLink('tab-design',gallery);
bindLink('back-to-gallery',gallery);
bindLink('open-models',() => { preferredModel=design.selectedModel(); history.pushState(null,'','/models'); showPage('models'); });
bindLink('back-to-design',() => { if (active) openProject(active); else gallery(); });
addEventListener('popstate',showRoute);
installPanelToggle();
showRoute();

async function connect() {
  if (connecting) return;
  connecting = true;
  try {
    const opening = !client.id;
    if (opening) await client.open();
    if (opening || Date.now() > nextCatalogCheck) {
      const snapshot = (await call<{projects:Project[]}>('/projects')).projects;
      if (opening || JSON.stringify(projects) !== JSON.stringify(snapshot)) {
        projects = snapshot;
        renderCatalog();
        if (opening) active = undefined;
        showRoute();
      }
      nextCatalogCheck = Date.now() + 5000;
    }
    if (mode === 'design' && !document.hidden) await design.refresh();
    connection.textContent = '服务在线';
    connection.dataset.online = 'true';
  } catch (error) {
    if(error instanceof ApiError&&error.status===403&&active?.owner){
      gallery();element('gallery-status').textContent='位置编辑权限已收回';return;
    }
    if (error instanceof ApiError && error.status === 401) {
      client.id = '';
      earth.resetConnection();
    }
    connection.textContent = '服务连接中断，正在重试';
    connection.dataset.online = 'false';
    if (mode === 'gallery') element('gallery-status').textContent = '正在重新连接场景服务';
  } finally { connecting = false; }
}
void connect();
setInterval(() => void connect(),1250);
