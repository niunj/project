import type { Anchor } from './earth-geo';

export type Platform = {
  time?:{tick:number};
  flight_control?:{actual?:Station['actual'];input?:Station['actual'];mode?:string;dynamics?:string;sample_tick?:number;command_tick?:number};
  platform_id: number; name: string; position?:[number,number,number];
  kind?:string; category?:string; model_id?:string; console?:string; model_state?:string;
  sim_time?:number; velocity?:[number,number,number]; roll?:number; pitch?:number;
  surface_motion?:{roll_deg:number;pitch_deg:number;speed_mps:number};
  submersible_motion?:{depth_m:number;horizontal_speed_mps:number;vertical_speed_mps:number};
  heading_deg?: number; course_deg?: number; route_state?: 'waiting'|'tracking'|'loiter'|'hold';
  yaw?: number; speed?: number; latitude?: number; longitude?: number; altitude_m?: number;
};
export function motionText(p: Platform) {
  const fields: string[] = [];
  const angle = (v:number) => ((Math.round(v*10)/10+360)%360).toFixed(1)+'°';
  if (typeof p.heading_deg==='number') fields.push('航向 '+angle(p.heading_deg));
  else if (typeof p.yaw==='number') fields.push('局部偏航 '+angle(p.yaw));
  if (typeof p.course_deg==='number') fields.push('航迹角 '+angle(p.course_deg));
  if (typeof p.speed==='number') fields.push(p.speed.toFixed(2)+' m/s');
  if (p.route_state) fields.push(({waiting:'待出发',tracking:'沿航迹',loiter:'盘旋',hold:'已到达'})[p.route_state]);
  return fields.join(' · ');
}
export type Station={
  type:'wing'|'rotor'|'car'|'bridge'|'camera'|'radar'; active?:boolean; tick?:number; actual?:Record<string,number|string>;
  fields:{key:string;label:string;value:string|number;min?:number;max?:number;options?:Record<string,string>}[];
};
export type Equipment = { station?:Station; id: number; name: string; platform_id: number; kind: string; powered: boolean;
  acquisition?:'standby'|'single'|'continuous'|'held'; mode_tick?:string; mode_revision?:number; can_operate?:boolean;
  task_policy?:string; sample_available?:boolean; preview_supported: boolean };
export type Surface = {
  platforms: Platform[];
  prescribed_controls: Record<string, { station?:Station; max_speed_mps: number; max_climb_mps?:number; model?:string }>;
};
export type Run = {
  resource_details?:import('./director-resources').ResourceDetails;
  world_weather?:{utc_seconds?:number;revision:string;preset:string;temperature_k:number;wind_speed_mps:number;remaining_s:number;target_preset?:string;target_temperature_k?:number};
  resource_summary?:{node:string;remote_nodes?:string[];active_workers?:number;tasks:number;cpu_busy_pct?:number;gpu_busy_pct?:number;cycle_p95_ms?:number;pending?:number};
  scenario_id?:string; scenario_name?:string;
  access?:{owner:string; role:'owner'|'pilot'|'operator'|'observer';revision:number;members?:Record<string,number>;available?:string[]};
  events?:{seq:number;tick:string;seconds:number;actor:string;kind:string;text:string}[];
  run_id: string; generation_id: string; project_id: string; state: string;
  clock: { tick: string; sim_time_s: number; content_revision: string; state_revision?: string }; initialized: boolean; error?: string;
  platforms?: Platform[]; equipment?: Equipment[]; geo_anchor?: Anchor;
  prescribed_controls?: Surface['prescribed_controls'];
  local_cloud?: {revision: string; field_tick: string; centre_liquid_kg_m3: number; sha256: string};
  radio_validation?: { mode: string; options: {id: string; label: string}[] };
};
export const stateLabels: Record<string, string> = {
  loading: '加载中', paused: '暂停', running: '运行中', waiting_for_leases: '等待数据订阅',
  stopped: '已停止', fault: '后台异常'
};
export const equipmentLabels: Record<string, string> = {
  vis: '光学', visible: '光学', ir: '红外', infrared: '红外',
  radar: '雷达', sar: 'SAR', sonar: '船载测深', depth_sounder: '船载测深',
  navigation: '定位真值'
};
export function row(label: string, description: string) {
  const container = document.createElement('div'); container.className = 'row';
  const name = document.createElement('strong'), text = document.createElement('div');
  name.textContent = label; text.textContent = description;
  container.append(name, text); return container;
}
export function updateChoices(select: HTMLSelectElement, options: [string, string][]) {
  if (select.options.length === options.length &&
      options.every(([value, text], index) => select.options[index].value === value && select.options[index].text === text)) return;
  const previous = select.value;
  select.replaceChildren(...options.map(([key, label]) => new Option(label, key)));
  if (options.some(([key]) => key === previous)) select.value = previous;
}
export function runUrl(path: string, run: string, node = new URLSearchParams(location.search).get('node')) {
  const query=new URLSearchParams();
  if(run)query.set('run',run);
  if(node)query.set('node',node);
  return query.size ? path + '?' + query : path;
}
