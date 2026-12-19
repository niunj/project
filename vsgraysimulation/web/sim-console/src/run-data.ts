import type { Anchor } from './earth-geo';

export type Platform = {
  platform_id: number; name: string;
  yaw?: number; speed?: number; latitude?: number; longitude?: number; altitude_m?: number;
};
export type Equipment = { id: number; name: string; platform_id: number; kind: string; powered: boolean; preview_supported: boolean };
export type Surface = {
  platforms: Platform[];
  prescribed_controls: Record<string, { max_speed_mps: number }>;
};
export type Run = {
  run_id: string; generation_id: string; project_id: string; state: string;
  clock: { tick: string; sim_time_s: number; content_revision: string }; initialized: boolean; error?: string;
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
export function runUrl(path: string, run: string) {
  return run ? path + '?' + new URLSearchParams({run}) : path;
}
