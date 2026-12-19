import './style.css';
import { ApiError, BrowserSession, element, installPanelToggle } from './client';
import { geographic } from './earth-geo';
import { EarthViewport } from './earth-view';
import type { Project } from './design-panel';
import { equipmentLabels, row, runUrl, stateLabels, updateChoices, type Equipment, type Run } from './run-data';

type Product = {
  generation_id: string; run_id: string; equipment_id: number; platform_id: number;
  frame_id: string; sim_time_s: number; through_tick: string; content_revision: string; kind: string; stage?: number;
  bottom?: number; water_depth_m?: number; two_way_ms?: number;
  navigation?: { latitude_deg: number; longitude_deg: number; ellipsoid_height_m: number };
  image?: { width: number; height: number; source_width: number; source_height: number; pixels_base64: string;
    pixel_format?: 'gray8' | 'rgb8' };
  camera?: { profile_id: string; profile_revision: number; exposure_start_ns: string; exposure_end_ns: string;
    exposure_samples: number; adc_bits: number; analog_gain: number };
};

const client = new BrowserSession();
const call = client.call;
const earth = new EarthViewport(call, () => client.id);
const runSelect = element<HTMLSelectElement>('display-run');
const platformSelect = element<HTMLSelectElement>('display-platform');
const equipmentSelect = element<HTMLSelectElement>('display-equipment');
const connection = element('connection');
const productName = element('product-name'), productStatus = element('product-status');
const canvas = element<HTMLCanvasElement>('product'), readings = element('readings');
const earthCanvas = element<HTMLCanvasElement>('earth');
const radioPanel=element('radio-validation'),radioReading=element('radio-reading');
const radioTitle=element('radio-title');
const radioIq=element<HTMLCanvasElement>('radio-iq');
type RadioValidation = { version: number; label: string; tick: string; loss_db: number | null;
  selection_revision: string; voltage_ratio: number | null; iq: [number,number][]; signal_kind: string;
  excess_db?: number | null; stage_legend?: string };
earthCanvas.addEventListener('radio-validation-frame',event=>{
  const frame=(event as CustomEvent<RadioValidation | null>).detail;
  const geometry=frame?.signal_kind==='geometry_reference';
  radioPanel.hidden=!frame || (!geometry && frame.signal_kind!=='synthetic_iq_check') || selectedRun==='';
  if (radioPanel.hidden || !frame) return;
  radioTitle.textContent=geometry?'传播校验 · 参考几何':'传播校验 · 合成 I/Q';
  radioPanel.dataset.revision=frame.selection_revision;
  radioPanel.dataset.tick=frame.tick;
  const value=geometry?'平面平均海面':frame.loss_db===null?'直达信号无有效样本':frame.loss_db.toFixed(2)+' dB';
  const excess=typeof frame.excess_db==='number' && Math.abs(frame.excess_db)>.005?
    '（附加 '+frame.excess_db.toFixed(2)+' dB）':'';
  radioReading.textContent=frame.label+' · '+value+excess+' · 第 '+frame.tick+' 步 / 版本 '+frame.selection_revision+
    (frame.stage_legend?' · '+frame.stage_legend:'');
  const ctx=radioIq.getContext('2d')!;
  const {width,height}=radioIq,left=46,right=width-8,top=16,bottom=height-18,center=(top+bottom)/2;
  ctx.clearRect(0,0,width,height);
  if (frame.iq.length<2) {radioIq.hidden=true;return;}
  radioIq.hidden=false;
  const scale=10**Math.ceil(Math.log10(Math.max(frame.voltage_ratio ?? 1,1e-12)));
  const scaleLabel=Number(scale.toPrecision(1)).toString();
  ctx.strokeStyle='#385668';ctx.strokeRect(left,top,right-left,bottom-top);
  ctx.beginPath();ctx.moveTo(left,center);ctx.lineTo(right,center);ctx.stroke();
  ctx.fillStyle='#a4bdcb';ctx.font='11px system-ui';ctx.fillText('+'+scaleLabel,4,top+7);ctx.fillText('−'+scaleLabel,4,bottom);
  (['#64e8df','#ffba65']).forEach((ink,component)=>{
    ctx.strokeStyle=ctx.fillStyle=ink;ctx.lineWidth=1.6;ctx.beginPath();
    frame.iq.forEach((pair,i)=>{
      const x=left+(right-left)*i/(frame.iq.length-1), y=center-(bottom-top)*.5*pair[component]/scale;
      if (i===0)ctx.moveTo(x,y);else ctx.lineTo(x,y);
    });
    ctx.stroke();ctx.fillText(component?'Q':'I',right-32+16*component,top-4);
  });
});
const leases = new Map<number, { id: string; renewAt: number }>();
let selectedRun = new URLSearchParams(location.search).get('run') ?? '';
let current: Run | undefined;
let projects: Project[] = [];
let scope = 0, polling = false, lastFrame = '';
let productRevision = '';
const waitingForGeometry = '等待同一几何版本的装备帧';

function release(key: number) {
  const lease = leases.get(key)?.id;
  if (!lease) return;
  leases.delete(key);
  void call('/leases/' + lease, 'DELETE').catch(() => {});
}

function resetProduct(message: string) {
  lastFrame = '';
  productRevision = '';
  canvas.hidden = true;
  readings.replaceChildren();
  productStatus.textContent = message;
}

earthCanvas.addEventListener('voxel-content-revision', () => {
  const rendered = earthCanvas.dataset.contentRevision;
  if (rendered && productRevision && rendered !== productRevision) resetProduct(waitingForGeometry);
});

function setViewVisible(visible: boolean) {
  element('earth').hidden = element('view-tools').hidden = !visible;
  if (!visible) {
    earth.clear();
    element('earth-message').hidden = true;
    element('render-status').textContent = '等待运行会话';
  }
}

function clearBinding(message: string) {
  for (const key of leases.keys()) release(key);
  ++scope;
  element('display-binding').hidden = true;
  radioPanel.hidden=true;
  productName.textContent = '装备产品';
  resetProduct(message);
}

function selectRun(id: string) {
  selectedRun = id;
  current = undefined;
  platformSelect.value = equipmentSelect.value = '';
  element('run-title').textContent = id || '未连接运行会话';
  element('run-status').textContent = '';
  clearBinding('选择运行会话和装备后查看数据');
  setViewVisible(false);
  const url = runUrl('/simulation', id);
  element<HTMLAnchorElement>('open-simulation').href = element<HTMLAnchorElement>('tab-simulation').href = url;
}

function selectEquipment(unit: Equipment | undefined) {
  for (const key of leases.keys()) if (key && key !== unit?.id) release(key);
  productName.textContent = unit?.name ?? '装备产品';
  resetProduct(unit ? '等待装备帧' : '请选择装备');
  ++scope;
}

function updateBinding(run: Run) {
  const platforms = run.platforms ?? [];
  updateChoices(platformSelect, [['', '所有在线平台'], ...platforms.map<[string, string]>(platform =>
    [String(platform.platform_id), platform.name])]);
  const selected = platforms.find(platform => String(platform.platform_id) === platformSelect.value);
  const detail = element('display-platform-status');
  detail.replaceChildren();
  if (selected) {
    const values = [];
    if (typeof selected.yaw === 'number') values.push('航向 ' + selected.yaw.toFixed(1) + '°');
    if (typeof selected.speed === 'number') values.push(selected.speed.toFixed(2) + ' m/s');
    if (typeof selected.altitude_m === 'number') values.push('高程 ' + selected.altitude_m.toFixed(1) + ' m');
    detail.append(row(selected.name, values.join(' · ')));
  }
  const units = (run.equipment ?? []).filter(unit => !selected || unit.platform_id === selected.platform_id);
  const previous = equipmentSelect.value;
  updateChoices(equipmentSelect, [['', units.length ? '请选择装备' : '该平台暂无装备'],
    ...units.map<[string, string]>(unit => [String(unit.id),
      unit.name + ' · ' + (equipmentLabels[unit.kind] ?? unit.kind ?? '装备') + (unit.powered ? '' : '（断电）')])]);
  const unit = units.find(item => String(item.id) === equipmentSelect.value);
  if (equipmentSelect.value !== previous) selectEquipment(unit);
  return unit;
}

async function requireLease(run: Run, key: number, expected: number) {
  const saved = leases.get(key);
  if (saved && Date.now() < saved.renewAt) return saved.id;
  let id: string;
  if (saved) {
    try {
      await call('/leases/' + saved.id + '/renew', 'POST', {});
      id = saved.id;
    } catch (error) {
      if (!(error instanceof ApiError) || error.code !== 'lease_not_found') throw error;
      leases.delete(key);
      if (scope !== expected) return;
      return requireLease(run, key, expected);
    }
  } else {
    const lease = await call<{ lease_id: string }>('/runs/' + run.run_id + '/leases', 'POST', {
      expected_generation_id: run.generation_id, kind: key ? 'equipment_data' : 'world',
      equipment_id: key || undefined
    });
    id = lease.lease_id;
  }
  if (scope !== expected) {
    if (!saved) void call('/leases/' + id, 'DELETE').catch(() => {});
    return;
  }
  leases.set(key, { id, renewAt: Date.now() + 4000 });
  return id;
}

function displayProduct(product: Product) {
  const signature = [product.generation_id, product.equipment_id, product.frame_id, product.sim_time_s].join('/');
  if (signature === lastFrame) return;
  lastFrame = signature;
  productRevision = product.content_revision;
  productStatus.textContent = '已接收 · 仿真时间 ' + product.sim_time_s.toFixed(2) + ' s';
  const rows = [row('数据来源', '平台 #' + product.platform_id + ' · 装备 #' + product.equipment_id + ' · 帧 ' + product.frame_id)];
  if (product.camera) {
    const c = product.camera;
    const ms = Number(BigInt(c.exposure_end_ns) - BigInt(c.exposure_start_ns)) / 1e6;
    rows.push(row('曝光与读出', ms.toPrecision(3) + ' ms · ' + c.analog_gain + '× · ' + c.adc_bits +
      ' 位 · ' + c.exposure_samples + ' 点采样'));
  }
  const nav = product.navigation;
  if (nav) rows.push(row('定位真值', nav.latitude_deg.toFixed(6) + '°, ' + nav.longitude_deg.toFixed(6) +
    '° · 椭球高 ' + nav.ellipsoid_height_m.toFixed(2) + ' m'));
  if (product.kind === 'depth_sounder')
    rows.push(row('船载测深', product.bottom === 0
      ? '水深 ' + product.water_depth_m?.toFixed(2) + ' m · 双程 ' + product.two_way_ms?.toFixed(2) + ' ms'
      : product.bottom === 1 ? '换能器离水' : '未收到海底回波'));
  canvas.hidden = true;
  if (product.image) {
    const { width, height, source_width, source_height, pixels_base64, pixel_format } = product.image;
    const pixels = atob(pixels_base64);
    const channels = pixel_format === 'rgb8' ? 3 : 1;
    const context = canvas.getContext('2d');
    if (width > 0 && height > 0 && width <= 512 && height <= 512 && pixels.length === width * height * channels && context) {
      const frame = context.createImageData(width, height);
      for (let i = 0; i < width * height; ++i) {
        const offset = i * 4, sample = i * channels, value = pixels.charCodeAt(sample);
        frame.data[offset] = value;
        frame.data[offset + 1] = channels === 3 ? pixels.charCodeAt(sample + 1) : value;
        frame.data[offset + 2] = channels === 3 ? pixels.charCodeAt(sample + 2) : value;
        frame.data[offset + 3] = 255;
      }
      canvas.width = width; canvas.height = height;
      context.putImageData(frame, 0, 0);
      canvas.hidden = false;
      rows.push(row('采集图像', 'P' + product.stage + ' · ' + source_width + ' × ' + source_height));
    }
  }
  readings.replaceChildren(...rows);
}

function projectName(run: Run) {
  return projects.find(project => project.project_id === run.project_id)?.name ?? run.project_id;
}

async function poll() {
  if (polling) return;
  polling = true;
  try {
    if (!client.id) {
      await client.open();
      projects = (await call<{ projects: Project[] }>('/projects')).projects;
    }
    const { runs } = await call<{ runs: Run[] }>('/runs');
    connection.textContent = '服务在线';
    connection.dataset.online = 'true';
    updateChoices(runSelect, [['', runs.length ? '选择在线会话' : '暂无运行会话'],
      ...runs.map<[string, string]>(run => [run.run_id,
        run.run_id + ' · ' + projectName(run) + ' · ' + (stateLabels[run.state] ?? run.state)])]);
    const run = runs.find(candidate => candidate.run_id === selectedRun);
    if (!run) {
      if (selectedRun) element('run-status').textContent = '该会话尚未上线，或已经关闭';
      if (current) {
        current = undefined;
        clearBinding('会话已关闭');
        setViewVisible(false);
      }
      return;
    }
    runSelect.value = selectedRun;
    if (current && run.generation_id !== current.generation_id) clearBinding('会话版本已更新');
    current = run;
    if (productRevision && productRevision !== run.clock.content_revision) resetProduct(waitingForGeometry);
    element('run-title').textContent = projectName(run);
    element('run-status').textContent = run.run_id + ' · ' + (stateLabels[run.state] ?? run.state) +
      ' · 第 ' + run.clock.tick + ' 步 · ' + run.clock.sim_time_s.toFixed(2) + ' s';
    if (!run.initialized || run.state === 'fault' || run.state === 'stopped') {
      if (leases.size || !element('display-binding').hidden) clearBinding(run.error || '等待仿真后台就绪');
      productStatus.textContent = run.error || (stateLabels[run.state] ?? '等待仿真后台就绪');
      return;
    }
    element('display-binding').hidden = false;
    setViewVisible(true);
    earth.show('run/' + run.run_id + '/' + run.generation_id, {
      run_id: run.run_id, expected_generation_id: run.generation_id
    }, 'tb', true, run.geo_anchor,!!run.radio_validation,!!run.local_cloud);
    earth.setMarkers((run.platforms ?? []).flatMap(platform => platform.latitude !== undefined && platform.longitude !== undefined
      ? [{ name: platform.name, position: geographic(platform.latitude, platform.longitude, platform.altitude_m ?? 0), world: true }] : []));
    const unit = updateBinding(run);
    const expected = scope;
    await requireLease(run, 0, expected);
    if (scope !== expected || !unit) return;
    productName.textContent = unit.name;
    if (!unit.powered || !unit.preview_supported) {
      release(unit.id);
      resetProduct(unit.powered ? '该装备的专用数据请在 Qt 显控中查看' : '设备已断电');
      return;
    }
    try {
      const lease = await requireLease(run, unit.id, expected);
      if (!lease || scope !== expected) return;
      const product = await call<Product>('/runs/' + run.run_id + '/equipment/' + unit.id + '/preview',
        'GET', undefined, lease, run.clock.tick);
      const rendered = earthCanvas.dataset.contentRevision;
      if (scope === expected && product.run_id === run.run_id && product.generation_id === run.generation_id &&
          product.equipment_id === unit.id) {
        if (product.content_revision === run.clock.content_revision && (!rendered || rendered === product.content_revision))
          displayProduct(product);
        else resetProduct(waitingForGeometry);
      }
    } catch (error) {
      if (scope !== expected) return;
      if (error instanceof ApiError && error.code === 'product_pending') {
        if (!lastFrame) productStatus.textContent = '等待装备帧 · 暂停时可在仿真主控单步生成';
      } else {
        if (error instanceof ApiError && error.status === 401) throw error;
        productStatus.textContent = error instanceof Error ? error.message : '读取装备数据失败';
      }
    }
  } catch (error) {
    if (error instanceof ApiError && error.status === 401) {
      client.id = '';
      clearBinding('服务重连后将恢复会话选择');
      earth.resetConnection();
    }
    connection.textContent = '服务连接中断，正在重试';
    connection.dataset.online = 'false';
  } finally { polling = false; }
}

runSelect.addEventListener('change', () => {
  selectRun(runSelect.value);
  history.replaceState(null, '', runUrl('/display', selectedRun));
  void poll();
});
platformSelect.addEventListener('change', () => { if (current) updateBinding(current); });
equipmentSelect.addEventListener('change', () => {
  selectEquipment(current?.equipment?.find(item => String(item.id) === equipmentSelect.value));
  void poll();
});
installPanelToggle();
selectRun(selectedRun);
void poll();
setInterval(() => void poll(), 550);
