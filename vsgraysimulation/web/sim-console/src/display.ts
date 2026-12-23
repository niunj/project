import './style.css';
import {acquisitionControls} from './display-acquisition';
import './display.css';
import {platformStation} from './display-platform';
import {drawPulse} from './display-iq';
import { ApiError, BrowserSession, element, installPanelToggle } from './client';
import { geographic } from './earth-geo';
import { EarthViewport } from './earth-view';
import type { Project } from './design-panel';
import { equipmentLabels, row, runUrl, stateLabels, updateChoices, type Equipment, type Run } from './run-data';

type Product = {
  generation_id: string; run_id: string; equipment_id: number; platform_id: number;
  frame_id: string; sim_time_s: number; through_tick: string; content_revision: string; kind: string; stage?: number;
  range_track?:{state:string;slant_range_m?:number;frame_id:string};
  settings?:Record<string,string|number>;settings_tick?:number;
  measurement_model?:string; band_um?:[number,number]; horizontal_fov_rad?:number; fov_rad?:number; exposure_s?:number;
  radar?: {waveform?:string; prf_hz?:number; pulse_width_s?:number; first_transmit_s?:number; noise_iq_rms?:number; range_min_m?:number; range_max_m?:number; bandwidth_hz?:number; range_bins:number; pulses:number; sample_rate_hz:number; beam_az_deg:number; first_pulse?:[number,number][]};
  clearance_m?:number; bottom?: number; water_depth_m?: number; two_way_ms?: number;
  navigation?: { latitude_deg: number; longitude_deg: number; ellipsoid_height_m: number };
  image?: { width: number; height: number; source_width: number; source_height: number; pixels_base64: string;
    mapping?:string; pixel_format?: 'gray8' | 'rgb8' };
  camera?: { profile_id: string; profile_revision: number; exposure_start_ns: string; exposure_end_ns: string;
    exposure_samples: number; adc_bits: number; analog_gain: number };
};

const query=new URLSearchParams(location.search);
const pin=query.get('station')==='instrument'?{
  run_id:query.get('run')||'', generation_id:query.get('generation')||'',
  platform_id:Number(query.get('platform')), equipment_id:Number(query.get('equipment'))
}:undefined;
const client = new BrowserSession(undefined,false,pin);
const instrumentHost=element('instrument-host');
if(pin){
  document.body.classList.add('instrument-window');
  instrumentHost.hidden=false;
  instrumentHost.textContent='连接装备 #'+pin.equipment_id;
}
const call = client.call;
const earth = new EarthViewport(call, () => client.id);
const runSelect = element<HTMLSelectElement>('display-run');
const platformSelect = element<HTMLSelectElement>('display-platform');
const equipmentSelect = element<HTMLSelectElement>('display-equipment');
const connection = element('connection');
const productName = element('product-name'), productStatus = element('product-status');
const canvas = element<HTMLCanvasElement>('product'), readings = element('readings');
// Inspect the delivered bytes directly. Neither the CSS palette nor the
// reticle changes a reading. Letterboxing has no corresponding sample.
const probe=element('pixel-probe');
let imageSample:{frame:string;pixels:string;channels:number;preview:boolean}|undefined;
let cursor:{x:number;y:number}|undefined;
function showPixel(){
  probe.hidden=true;
  if(!cursor||!imageSample||canvas.hidden)return;
  const rect=canvas.getBoundingClientRect();
  const scale=Math.min(rect.width/canvas.width,rect.height/canvas.height);
  if(!(scale>0))return;
  const x=Math.floor((cursor.x-rect.left-(rect.width-scale*canvas.width)/2)/scale);
  const y=Math.floor((cursor.y-rect.top-(rect.height-scale*canvas.height)/2)/scale);
  if(x<0||x>=canvas.width||y<0||y>=canvas.height)return;
  const {frame,pixels,channels,preview}=imageSample;
  const offset=(y*canvas.width+x)*channels;
  const value=channels===1?'灰度 '+pixels.charCodeAt(offset):'RGB '+[0,1,2].map(i=>pixels.charCodeAt(offset+i)).join(' / ');
  probe.textContent='帧 '+frame+' · '+(preview?'预览':'像素')+' ('+x+', '+y+') · '+value+' · 8 位显示值';
  probe.hidden=false;
}
canvas.addEventListener('pointermove',e=>{cursor={x:e.clientX,y:e.clientY};showPixel();});
canvas.addEventListener('pointerleave',()=>{cursor=undefined;probe.hidden=true;});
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
let selectedRun = query.get('run') ?? '';
let requestedUnit=query.get('equipment');
let current: Run | undefined;
let projects: Project[] = [];
let scope = 0, polling = false, lastFrame = '';
let productRevision = '';
const station=platformStation(client,earth);
const acquisition=acquisitionControls(client);
const instrument=element('instrument'), empty=element('station-empty');
const platformMode=element('station-platform'), deviceMode=element('station-device');
let dedicated=!!pin||requestedUnit!==null, lastList=0;
let operatorOnly=false;
const channel=element<HTMLSelectElement>('iq-channel');
let pulse:Product['radar'];
channel.onchange=()=>{
  if(pulse?.first_pulse)drawPulse(canvas,pulse.first_pulse,pulse.sample_rate_hz,channel.value);
};
const reticle=element('reticle'), invert=element('invert');
function applyImageOptions() {
  canvas.parentElement!.classList.toggle('cross',reticle.ariaPressed==='true');
  canvas.style.filter=!invert.hidden&&invert.ariaPressed==='true'?'invert(1)':'';
}
for(const control of [reticle,invert])control.onclick=()=>{
  control.ariaPressed=String(control.ariaPressed!=='true');
  applyImageOptions();
};
function stationUrl(){
  if(pin)return;
  const url=new URL(runUrl('/display',selectedRun),location.origin);
  if(dedicated)url.searchParams.set('equipment',equipmentSelect.value||requestedUnit||'');
  history.replaceState(null,'',url);
}
function switchMode(device:boolean) {
  if((pin||operatorOnly)&&!device)return;
  deviceMode.textContent=device?'装备':'打开装备 ↗';
  dedicated=device;
  document.body.classList.toggle('device-mode',device);
  platformMode.ariaPressed=String(!device);
  deviceMode.ariaPressed=String(device);
  ++scope;
  presented=undefined;
  station.update();
  if(device){
    release(0);
    setViewVisible(false);
  }
  resetProduct('等待装备帧');
  stationUrl();
  void poll();
}
platformMode.onclick=()=>switchMode(false);
const windows=new Map<string,Window>();
function openInstrument(){
  if(dedicated||!current)return;
  const unit=current.equipment?.find(e=>String(e.id)===equipmentSelect.value);
  if(!unit){
    if(!equipmentSelect.offsetWidth)return;
    equipmentSelect.focus();
    try{equipmentSelect.showPicker?.();}catch{/* Native selection still works with the keyboard. */}
    return;
  }
  const url=new URL(runUrl('/display',current.run_id),location.origin);
  url.searchParams.set('station','instrument');
  url.searchParams.set('generation',current.generation_id);
  url.searchParams.set('platform',String(unit.platform_id));
  url.searchParams.set('equipment',String(unit.id));
  for(const [key,child] of windows)if(child.closed)windows.delete(key);
  const previous=windows.get(url.href);
  if(previous&&!previous.closed){previous.focus();return;}
  const child=window.open(url.href,'_blank','popup,width=1024,height=760');
  if(!child){productStatus.textContent='请允许此站点打开装备窗口';return;}
  child.opener=null;
  windows.set(url.href,child);
}
deviceMode.onclick=element('enlarge').onclick=openInstrument;
const waitingForGeometry = '等待同一几何版本的装备帧';

function release(key: number) {
  const lease = leases.get(key)?.id;
  if (!lease) return;
  leases.delete(key);
  void call('/leases/' + lease, 'DELETE').catch(() => {});
}

function resetProduct(message: string) {
  imageSample=undefined;cursor=undefined;probe.hidden=true;
  delete canvas.dataset.sampleTime;
  delete canvas.dataset.tick;
  lastFrame = '';
  productRevision = '';
  canvas.hidden = true;
  element('image-tools').hidden=true;
  pulse=undefined;channel.hidden=true;
  readings.replaceChildren();
  productStatus.title = "";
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
  presented=undefined;
  ++scope;
  station.update();
  acquisition();
  instrument.hidden=true;
  empty.hidden=false;
  empty.textContent=selectedRun?message:'请选择运行会话';
  element('display-binding').hidden = true;
  radioPanel.hidden=true;
  productName.textContent = '装备产品';
  resetProduct(message);
}

function selectRun(id: string) {
  if(selectedRun!==id)requestedUnit=null;
  selectedRun = id;
  current = undefined;
  platformSelect.value = equipmentSelect.value = '';
  element('run-title').textContent = id || '未连接运行会话';
  element('run-status').textContent = '';
  clearBinding('选择运行会话和装备后查看数据');
  setViewVisible(false);
  const url = runUrl('/simulation', id);
  element<HTMLAnchorElement>('open-simulation').href = url;
}

function selectEquipment(unit: Equipment | undefined) {
  acquisition();
  for (const key of leases.keys()) if (key && key !== unit?.id) release(key);
  instrument.hidden=!unit;
  channel.value='both';
  reticle.ariaPressed=invert.ariaPressed='false';
  applyImageOptions();
  productName.textContent = unit?.name ?? '装备产品';
  resetProduct(unit ? '等待装备帧' : '请选择装备');
  ++scope;
}

function updateBinding(run: Run) {
  const platforms = run.platforms ?? [];
  updateChoices(platformSelect, [['', '所有在线平台'], ...platforms.map<[string, string]>(platform =>
    [String(platform.platform_id), platform.name])]);
  const requested=requestedUnit?run.equipment?.find(unit=>String(unit.id)===requestedUnit):undefined;
  if(requested)platformSelect.value=String(requested.platform_id);
  if(!platformSelect.value&&platforms.length===1)platformSelect.value=String(platforms[0].platform_id);
  const selected = platforms.find(platform => String(platform.platform_id) === platformSelect.value);
  if(!dedicated)station.update(run,selected);
  const units = (run.equipment ?? []).filter(unit => !selected || unit.platform_id === selected.platform_id);
  const previous = equipmentSelect.value;
  updateChoices(equipmentSelect, [['', units.length ? '请选择装备' : '该平台暂无装备'],
    ...units.map<[string, string]>(unit => [String(unit.id),
      unit.name + ' · ' + (equipmentLabels[unit.kind] ?? unit.kind ?? '装备') + (unit.powered ? '' : '（断电）')])]);
  if(requested){equipmentSelect.value=String(requested.id);requestedUnit=null;stationUrl();}
  const unit = units.find(item => String(item.id) === equipmentSelect.value);
  if (equipmentSelect.value !== previous) selectEquipment(unit);
  if(pin&&unit){
    document.title=unit.name+' · 装备 #'+unit.id;
    instrumentHost.textContent=(selected?.name||'平台 #'+unit.platform_id)+' / '+unit.name+' #'+unit.id+
      (unit.can_operate?' · 本装备操作':' · 只读');
  }
  acquisition(dedicated?run:undefined,unit);
  instrument.hidden=!unit;
  empty.hidden=!dedicated||!!unit;
  if(!empty.hidden)empty.textContent=requestedUnit?'指定装备不在线，请重新选择':'请选择要观测的装备';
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
  const signature = [product.generation_id, product.equipment_id, product.frame_id, product.sim_time_s,
    product.range_track?.state,product.range_track?.slant_range_m].join('/');
  canvas.dataset.tick=product.through_tick;
  canvas.dataset.sampleTime=String(product.sim_time_s);
  const reference=presented??current?.clock;
  const age=reference ? Math.round((reference.sim_time_s-product.sim_time_s)*1000) : undefined;
  productStatus.textContent = '已接收 · 采样时间 ' + product.sim_time_s.toFixed(3) + ' s' +
    (age===undefined ? '' : ' · 采样时差 ' + age + ' ms');
  productStatus.title=product.run_id+' / '+product.generation_id+' · 第 '+product.through_tick+' 步 · 地表版本 '+product.content_revision+
    ' · 平台 #'+product.platform_id+' / 装备 #'+product.equipment_id+' · 帧 '+product.frame_id;
  if (signature === lastFrame) return;
  imageSample=undefined;probe.hidden=true;
  lastFrame = signature;
  productRevision = product.content_revision;
  const rows = [row('采样来源', '平台 #' + product.platform_id + ' · 装备 #' + product.equipment_id + ' · 帧 ' + product.frame_id)];
  if(product.image&&!product.radar)
    rows.push(row('成像输出',product.kind==='infrared'?'红外图像':'可见光图像'));
  if(product.image&&!product.radar&&product.measurement_model==='coastal_surface_preview')
    rows.push(row('海岸成像预览','CPU · 表面视线采样 · 相对灰度，未经标定'));
  if (product.camera) {
    const c = product.camera;
    const ms = Number(BigInt(c.exposure_end_ns) - BigInt(c.exposure_start_ns)) / 1e6;
    rows.push(row('曝光与读出', ms.toPrecision(3) + ' ms · ' + c.analog_gain + '× · ' + c.adc_bits +
      ' 位 · ' + c.exposure_samples + ' 点采样'));
  }
  const optics:string[]=[];
  const fov=product.horizontal_fov_rad??product.fov_rad;
  if(fov!=null&&fov>0)optics.push((product.horizontal_fov_rad?'水平视场 ':'视场 ')+(fov*180/Math.PI).toFixed(1)+'°');
  if(!product.camera&&product.exposure_s!=null&&product.exposure_s>0)
    optics.push((product.kind==='infrared'?'积分 ':'曝光 ')+(product.exposure_s*1000).toPrecision(3)+' ms');
  if(product.band_um)optics.push(product.band_um.map(v=>Number(v.toPrecision(4))).join('–')+' μm');
  if(optics.length)rows.push(row(product.kind==='infrared'?'红外观测':'光学观测',optics.join(' · ')));
  const nav = product.navigation;
  if (nav) rows.push(row('定位真值', nav.latitude_deg.toFixed(6) + '°, ' + nav.longitude_deg.toFixed(6) +
    '° · 椭球高 ' + nav.ellipsoid_height_m.toFixed(2) + ' m'));
  if (product.kind === 'depth_sounder')
    rows.push(row('测深结果', product.bottom === 0
      ? '水深 ' + (product.water_depth_m?.toFixed(2)??'—') + ' m · 双程 ' + (product.two_way_ms?.toFixed(2)??'—') + ' ms'
        + (product.clearance_m!=null?' · 换能器离底 '+product.clearance_m.toFixed(2)+' m':'')
      : product.bottom === 1 ? '换能器离水' : '未收到海底回波'));
  canvas.hidden = true;
  element('image-tools').hidden=true;
  pulse=undefined;channel.hidden=true;
  if (product.radar) {
    if (product.measurement_model === 'coastal_surface_preview') rows.push(row('海岸回波预览', 'CPU · 海面与体素首交点 · 相对幅度，未经标定'));
    const radar = product.radar, iq = radar.first_pulse;
    const modes:Record<string,string> = {impulse:'等效脉冲',lfm:'线性调频',phase_code:'二相编码'};
    if(product.range_track?.frame_id===product.frame_id){
      const track=product.range_track;
      rows.push(row('探测结果 · 固定波束斜距',track.slant_range_m!=null?track.slant_range_m.toFixed(1)+' m':
        track.state==='candidate'?'候选回波':'无稳定回波'));
    }else rows.push(row('探测结果',product.settings?.scan==='echo_range'?'等待同帧距离判定':'当前帧未提供距离判定'));
    const settings:string[]=[];
    if(radar.waveform)settings.push(modes[radar.waveform]||radar.waveform);
    if(radar.bandwidth_hz&&radar.bandwidth_hz>0)settings.push('带宽 '+Number((radar.bandwidth_hz/1e6).toPrecision(4))+' MHz');
    if(radar.prf_hz&&radar.prf_hz>0)settings.push('PRF '+Number(radar.prf_hz.toPrecision(5))+' Hz');
    if(radar.pulse_width_s&&radar.pulse_width_s>0)settings.push('脉宽 '+Number((radar.pulse_width_s*1e9).toPrecision(4))+' ns');
    if(settings.length)rows.push(row('发射参数',settings.join(' · ')));
    rows.push(row(product.stage===2?'距离–多普勒图':'脉冲回波', '波束方位 ' + (((Math.round(radar.beam_az_deg*10)%3600+3600)%3600)/10).toFixed(1) + '° · ' +
      radar.range_bins + ' × ' + radar.pulses));
    if (iq?.length) {
      const samples=iq.length<radar.range_bins?'前 '+iq.length+' / '+radar.range_bins:String(iq.length);
      rows.push(row('仿真输入 · 首脉冲 I/Q',samples+' 点'+(radar.sample_rate_hz>0?' · '+(radar.sample_rate_hz/1e6).toFixed(2)+' MS/s':'')
        +(radar.noise_iq_rms!=null?' · 噪声 RMS '+Number(radar.noise_iq_rms.toPrecision(3)):'')));
      const gate:string[]=[];
      if(radar.range_min_m!=null&&radar.range_max_m!=null)
        gate.push('距离门 '+radar.range_min_m.toFixed(1)+'–'+radar.range_max_m.toFixed(1)+' m');
      if(radar.first_transmit_s!=null)gate.push('首发 '+radar.first_transmit_s.toFixed(6)+' s');
      if(gate.length)rows.push(row('收发时序',gate.join(' · ')));
      pulse=radar;
      channel.hidden=false;
      drawPulse(canvas,iq,radar.sample_rate_hz,channel.value);
      canvas.hidden = false;
    }
  }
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
      element('image-tools').hidden=false;
      invert.hidden=channels!==1;
      applyImageOptions();
      canvas.hidden = false;
      imageSample={frame:product.frame_id,pixels,channels,preview:width!==source_width||height!==source_height};
      showPixel();
      const mapping:Record<string,string>={display_normalized:'归一化灰度',display_minmax:'线性拉伸',display_adc_scale:'ADC 映射',
        camera_srgb:'相机 sRGB',display_rgb_srgb_p99:'RGB 预览'};
      const preview=width!==source_width||height!==source_height?' · 预览 '+width+' × '+height:'';
      rows.push(row(mapping[product.image.mapping??'']??'图像预览',source_width+' × '+source_height+preview));
    }
  }
  readings.title=product.settings?'采样参数 · 生效步 '+product.settings_tick+' · '+JSON.stringify(product.settings):'';
  readings.replaceChildren(...rows);
}

type DisplayState = Run['clock'] & {run_id:string; generation_id:string; platforms:Run['platforms']; product?:Product};
let presented: DisplayState|undefined;
function stateFor(run:Run) {
  return presented?.generation_id===run.generation_id && presented.run_id===run.run_id
    ? {...run,clock:presented,platforms:presented.platforms} : run;
}
function showClock(run:Run){
  element('run-status').textContent = run.run_id + ' · ' + (stateLabels[run.state] ?? run.state) +
    ' · 第 ' + run.clock.tick + ' 步 · ' + run.clock.sim_time_s.toFixed(2) + ' s';
  element('run-status').dataset.tick=run.clock.tick;
}
function presentStatus(run:Run) {
  showClock(run);
  if(!dedicated)earth.setMarkers((run.platforms ?? []).flatMap(platform => platform.latitude !== undefined && platform.longitude !== undefined
    ? [{ name: platform.name, position: geographic(platform.latitude, platform.longitude, platform.altitude_m ?? 0), world: true }] : []));
  return updateBinding(run);
}

earth.frameState=async (key,headers)=>{
  const run=current, expected=scope;
  if(dedicated||!run || key!=='run/'+run.run_id+'/'+run.generation_id)return;
  const tick=headers.get('X-Sim-Tick'), content=headers.get('X-Content-Revision')||'0';
  const selected=Number(equipmentSelect.value);
  const lease=leases.get(selected);
  const id=lease?selected:0;
  if(!tick)return;
  const matches=()=>scope===expected&&current?.generation_id===run.generation_id&&current?.run_id===run.run_id&&
    Number(equipmentSelect.value)===selected&&leases.get(selected)?.id===lease?.id;
  if(presented?.tick===tick&&presented.content_revision===content&&presented.product?.equipment_id===id&&
     presented.generation_id===run.generation_id&&run.state==='running')return matches;
  try {
    const snap=await call<DisplayState>('/runs/'+run.run_id+'/display/'+run.generation_id+'/'+tick+'/'+id,
      'GET',undefined,lease?.id);
    if(!matches()||snap.generation_id!==run.generation_id||snap.run_id!==run.run_id||
       snap.tick!==tick||snap.content_revision!==content)return;
    return ()=>{
      if(!matches())return false;
      presented=snap;
      const unit=presentStatus(stateFor(current!));
      if(!unit?.powered||!unit.preview_supported)return;
      if(unit.acquisition==='standby'||unit.sample_available===false){resetProduct(unit.acquisition==='standby'?'待机':'等待新采样');return;}
      if(unit.task_policy==='stopped'){resetProduct('此装备已在任务管理中停用');return;}
      const f=snap.product;
      if(f&&f.equipment_id===unit.id&&f.platform_id===unit.platform_id&&f.through_tick===tick&&
         f.content_revision===content&&f.sim_time_s<=snap.sim_time_s+1e-9)displayProduct(f);
      else resetProduct('等待当前快照的装备帧');
    };
  } catch(error) {
    if(matches() && error instanceof ApiError && error.code==='lease_not_found')leases.delete(id);
    return;
  }
};

function projectName(run: Run) {
  return run.scenario_name ?? projects.find(project => project.project_id === run.project_id)?.name ?? run.project_id;
}

async function poll() {
  if (polling) return;
  polling = true;
  try {
    if (!client.id) {
      await client.open();
      if(!pin)projects = (await call<{ projects: Project[] }>('/projects')).projects;
    }
    // Standalone instruments need no viewport worker or encoded Earth frames.
    const quick=dedicated&&current&&current.run_id===selectedRun&&Date.now()-lastList<1000;
    const runs=pin||quick?[await call<Run>('/runs/'+selectedRun)]:(await call<{runs:Run[]}>('/runs')).runs;
    if(!quick)lastList=Date.now();
    connection.textContent = '服务在线';
    connection.dataset.online = 'true';
    if(!quick)updateChoices(runSelect, [['', runs.length ? '选择在线会话' : '暂无运行会话'],
      ...runs.map<[string, string]>(run => [run.run_id,
        run.run_id + ' · ' + projectName(run) + ' · ' + (stateLabels[run.state] ?? run.state)])]);
    const run = runs.find(candidate => candidate.run_id === selectedRun);
    if (!run) {
      if (selectedRun) empty.textContent=element('run-status').textContent = '该会话尚未上线，或已经关闭';
      if (current) {
        current = undefined;
        clearBinding('会话已关闭');
        setViewVisible(false);
      }
      return;
    }
    runSelect.value = selectedRun;
    if (current && run.generation_id !== current.generation_id) {
      clearBinding('会话版本已更新');
      selectEquipment(run.equipment?.find(unit=>String(unit.id)===equipmentSelect.value));
    }
    current = run;
    // Resolve the authenticated role before earth.show can allocate a GPU
    // slot. An equipment lease alone keeps its measurements advancing.
    const wasOperator=operatorOnly;
    operatorOnly=!!pin||run.access?.role==='operator';
    platformMode.hidden=operatorOnly;
    if(operatorOnly){
      if(!dedicated)switchMode(true);
      if(!requestedUnit&&!equipmentSelect.value){
        const assigned=run.equipment?.filter(unit=>unit.can_operate).sort((a,b)=>a.id-b.id)[0];
        if(assigned)requestedUnit=String(assigned.id);
      }
    }else if(wasOperator&&run.access?.role==='pilot'){
      switchMode(false);
    }
    if (productRevision && productRevision !== run.clock.content_revision) resetProduct(waitingForGeometry);
    element('run-title').textContent = projectName(run);
    if(!dedicated)document.title=projectName(run)+' · '+client.node+' / '+run.run_id+' · 显控';

    if (!run.initialized || run.state === 'fault' || run.state === 'stopped') {
      if (leases.size || !element('display-binding').hidden) clearBinding(run.error || '等待仿真后台就绪');
      setViewVisible(false);
      element('run-status').textContent=empty.textContent=run.error || (stateLabels[run.state] ?? '等待仿真后台就绪');
      return;
    }
    element('display-binding').hidden = false;
    if(!dedicated){
      setViewVisible(true);
      earth.show('run/' + run.run_id + '/' + run.generation_id, {
      run_id: run.run_id, expected_generation_id: run.generation_id
    }, 'tb', true, run.geo_anchor,!!run.radio_validation,!!run.local_cloud);
      if (earthCanvas.dataset.renderer==='webgpu') presented=undefined;
    }
    const unit=dedicated?updateBinding(run):presentStatus(stateFor(run));
    if(dedicated&&!lastFrame)showClock(run);
    const expected = scope;
    if(!dedicated)await requireLease(run, 0, expected);
    if (scope !== expected || !unit) return;
    productName.textContent = unit.name;
    if(unit.task_policy==='stopped'){
      release(unit.id);resetProduct('此装备已在任务管理中停用');if(dedicated)showClock(run);return;
    }
    if(unit.acquisition==='standby'){
      resetProduct('待机 · 已停止采集');if(dedicated)showClock(run);
    }else if(unit.sample_available===false){
      resetProduct(unit.acquisition==='single'?'单次触发 · 等待完整采样':'等待当前任务的新采样');
      if(dedicated)showClock(run);
    }
    if (!unit.powered || !unit.preview_supported) {
      release(unit.id);
      resetProduct(unit.powered ? '该装备的专用数据请在 Qt 显控中查看' : '设备已断电');
      return;
    }
    try {
      const lease = await requireLease(run, unit.id, expected);
      if (!lease || scope !== expected || presented || unit.acquisition==='standby'||unit.sample_available===false) return;
      if(dedicated){
        // Publish clock and product together, even when the simulation advances during the HTTP request.
        if(canvas.dataset.tick===run.clock.tick && lastFrame && run.state==='running'){
          showClock(run);
          return;
        }
        const snap=await call<DisplayState>('/runs/'+run.run_id+'/display/'+run.generation_id+'/'+run.clock.tick+'/'+unit.id,
          'GET',undefined,lease);
        if(scope!==expected || snap.run_id!==run.run_id || snap.generation_id!==run.generation_id ||
           snap.tick!==run.clock.tick || snap.content_revision!==run.clock.content_revision)return;
        const frame=snap.product;
        showClock(run);
        if(frame && frame.generation_id===run.generation_id && frame.run_id===run.run_id &&
           frame.equipment_id===unit.id && frame.platform_id===unit.platform_id && frame.through_tick===snap.tick &&
           frame.content_revision===snap.content_revision && frame.sim_time_s<=snap.sim_time_s+1e-9)
          displayProduct(frame);
        else resetProduct(run.state==='paused'?'等待采样 · 可在仿真主控单步生成':'等待当前快照的装备帧');
        return;
      }
      const product = await call<Product>('/runs/' + run.run_id + '/equipment/' + unit.id + '/preview',
        'GET', undefined, lease, run.clock.tick);
      const rendered = earthCanvas.dataset.contentRevision;
      if (!presented && scope === expected && product.run_id === run.run_id && product.generation_id === run.generation_id &&
          product.equipment_id === unit.id && product.platform_id===unit.platform_id &&
          product.through_tick===run.clock.tick && product.sim_time_s<=run.clock.sim_time_s+1e-9) {
        if (product.content_revision === run.clock.content_revision && (!rendered || rendered === product.content_revision))
          displayProduct(product);
        else resetProduct(waitingForGeometry);
      }
    } catch (error) {
      if (scope !== expected) return;
      if(error instanceof ApiError && error.code==='lease_not_found'){
        leases.delete(unit.id);
        resetProduct('正在重新订阅装备');
        return;
      }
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
    if(pin&&error instanceof ApiError&&['instrument_changed','instrument_scope'].includes(error.code||'')){
      clearBinding(error.message);
      current=undefined;
      instrumentHost.textContent=error.message;
      connection.textContent='装备已断开';
      connection.dataset.online='false';
      return;
    }
    if(error instanceof ApiError && (error.status===403||error.status===404)){
      clearBinding('会话不可访问');setViewVisible(false);current=undefined;
    }
    lastList=0;
    connection.textContent = '服务连接中断，正在重试';
    connection.dataset.online = 'false';
  } finally { polling = false; }
}

runSelect.addEventListener('change', () => {
  selectRun(runSelect.value);
  stationUrl();
  void poll();
});
platformSelect.addEventListener('change', () => {
  requestedUnit=null;
  if(current)updateBinding(stateFor(current));
  stationUrl();
  void poll();
});
equipmentSelect.addEventListener('change', () => {
  requestedUnit=null;
  stationUrl();
  selectEquipment(current?.equipment?.find(item => String(item.id) === equipmentSelect.value));
  void poll();
});
installPanelToggle();
selectRun(selectedRun);
switchMode(dedicated);
function refresh(){
  void poll();
  setTimeout(refresh,dedicated&&equipmentSelect.value&&!document.hidden&&current?.state==='running'?125:800);
}
refresh();
