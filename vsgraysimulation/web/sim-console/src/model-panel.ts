import { type Api } from './earth-view';

type Entry = {
  id: string; name: string; category: string; description: string; format: string;
  has_voxel: boolean; terrain?: boolean; rotation_deg: [number, number, number]; revision: number;
  library_path: string; thumbnail_url?: string; mesh_terrain?: boolean; large_asset?: boolean;
  sensor_properties?: Properties;
  sensor_regions?: Region[];
};
type Representation = 'original' | 'voxel';
type Properties = Partial<Record<keyof typeof sensorInputs, number>>;
type Triple = [number,number,number];
type Region = {name:string; properties:Properties} & ({min_m:Triple; max_m:Triple} | {cell:Triple});
export type PickedCell = {seq:number; cell:Triple|null; size_m?:number};
const assignmentLimit=1024;
type Draft = {sensor_properties:Properties; sensor_regions:Region[]; rotation_deg:number[]};
type Product = 'echo' | 'rcs' | 'infrared' | 'optical';
export type SensorPreview = Omit<Draft,'rotation_deg'> & {band:string; product:Product};
export type ModelExperiment = {mode:'electromagnetic'; chamber:boolean} |
  {mode:'dynamics'; azimuth_deg:number; wind_mps:number; jet:boolean} |
  {mode:'optical'; lamps: {enabled:boolean; azimuth_deg:number; elevation_deg:number; irradiance_w_m2:number}[]} |
  {mode:'infrared'};
const child = <T extends HTMLElement>(selector: string) => document.querySelector<T>(selector)!;
const sensorInputs = {
  temperature_k: '#model-temperature', rho_tv: '#model-visible',
  rho_swir: '#model-swir', eps_mwir: '#model-mwir', eps_lwir: '#model-lwir', rcs_scale: '#model-rcs',
  dielectric_model: '#model-dielectric-mode', dielectric_real: '#model-dielectric-real',
  dielectric_imag: '#model-dielectric-imag', sigma0_db: '#model-sigma', surface_rough: '#model-roughness'
} as const;
const sensorEntries = Object.entries(sensorInputs) as [keyof Properties,string][];

export class ModelPanel {
  private entries: Entry[] = [];
  private current?: Entry;
  private terrainLibrary=false;
  private representation: Representation = 'voxel';
  private busy = false;
  private properties: Properties = {};
  private regions: Region[] = [];
  private activeRegion = -1;
  private refresh?: number;
  private readonly search = child<HTMLInputElement>('#model-search');
  private readonly file = child<HTMLInputElement>('#model-file');
  private readonly form = child<HTMLFormElement>('#model-profile');
  private readonly angles = ['#model-pitch','#model-yaw','#model-roll'].map(child<HTMLInputElement>);
  private readonly band = child<HTMLSelectElement>('#model-band');
  private readonly product = child<HTMLSelectElement>('#model-product');
  private readonly experiment = child<HTMLSelectElement>('#model-experiment');
  private readonly lamps = [[125,50,260],[215,28,105],[325,57,175]].map(([azimuth,elevation,irradiance],index) => {
    const row=document.createElement('div');
    row.className='model-lamp';
    const check=document.createElement('label');
    check.className='model-rays';
    const enabled=document.createElement('input');
    enabled.type='checkbox'; enabled.checked=true;
    check.append(enabled,' 灯 '+(index+1)); row.append(check);
    const input=(name:string,value:number,min:number,max:number) => {
      const label=document.createElement('label'), field=document.createElement('input');
      field.type='number'; field.value=String(value); field.min=String(min); field.max=String(max); field.step='any';
      label.append(name,field); row.append(label);
      return field;
    };
    const fields={enabled,azimuth:input('方位 (°)',azimuth,0,360),elevation:input('仰角 (°)',elevation,-85,85),
      irradiance:input('辐照度 (W/m²)',irradiance,0,1500)};
    child('#model-lamp-controls').append(row);
    return fields;
  });
  private readonly saveButton = child<HTMLButtonElement>('#model-save');
  private readonly scope = child<HTMLSelectElement>('#model-scope');
  private readonly regionName = child<HTMLInputElement>('#model-region-name');
  private readonly lower = ['x','y','z'].map(axis => child<HTMLInputElement>('#model-' + axis + '-min'));
  private readonly upper = ['x','y','z'].map(axis => child<HTMLInputElement>('#model-' + axis + '-max'));

  constructor(private readonly api: Api, private readonly upload: (file: File) => Promise<Entry>,
              private readonly preview: (entry: Entry, representation: Representation, rotation: number[]) => void,
              private readonly measure: (entry: Entry, sensor?: SensorPreview, status?: string) => void,
              private readonly setExperiment: (experiment: ModelExperiment) => void) {
    this.search.addEventListener('input', () => this.showList());
    for (const tab of document.querySelectorAll<HTMLButtonElement>('[data-library]')) {
      tab.addEventListener('click',()=>{
        const terrain=tab.dataset.library==='terrain';
        if (terrain===this.terrainLibrary) return;
        this.terrainLibrary=terrain;
        this.search.value='';
        this.select(this.entries.find(item=>!!item.terrain===terrain));
      });
    }
    child('#model-import').addEventListener('click', () => this.file.click());
    this.file.addEventListener('change', () => void this.import());
    this.form.addEventListener('submit', event => { event.preventDefault(); void this.save(); });
    this.form.addEventListener('input', event => {
      if (child('#model-experiment-controls').contains(event.target as Node)) return;
      if (this.angles.some(angle=>angle===event.target)) this.updateGeometry();
      else this.queuePreview();
    });
    this.band.addEventListener('change', () => this.updateMeasurement());
    this.product.addEventListener('change', () => this.updateProduct());
    this.experiment.addEventListener('change',() => this.updateExperiment());
    child('#model-experiment-controls').addEventListener('change',event=>{
      if (event.target===this.experiment) return;
      this.sendExperiment();
      if (this.experiment.value==='dynamics') this.updateMeasurement();
    });
    this.updateExperiment();
    this.scope.addEventListener('change', () => {
      const selection = Number(this.scope.value);
      try {
        this.collectFields();
        this.activeRegion = selection;
        this.showScope();
      } catch (error) {
        this.scope.value = String(this.activeRegion);
        this.report(error);
      }
    });
    child('#model-region-add').addEventListener('click', () => {
      try {
        this.collectFields();
        if (this.regions.length >= assignmentLimit) return;
        this.regions.push({name:'区域 ' + (this.regions.length + 1), min_m:[-1,-1,-1], max_m:[1,1,1], properties:{}});
        this.activeRegion=this.regions.length-1;
        this.showScope();
        this.regionName.focus();
      } catch (error) { this.report(error); }
    });
    child('#model-region-remove').addEventListener('click', () => {
      if (this.activeRegion < 0) return;
      this.regions.splice(this.activeRegion,1);
      this.activeRegion=-1;
      this.showScope();
      this.queuePreview();
    });
    for (const button of document.querySelectorAll<HTMLButtonElement>('[data-representation]')) {
      button.addEventListener('click', () => {
        this.representation = button.dataset.representation as Representation;
        this.updateGeometry();
        if (this.current?.large_asset) this.updateMeasurement();
      });
    }
  }

  async show(preferred?:string) {
    try {
      this.entries = (await this.api<{ models: Entry[] }>('/models')).models;
      this.select(this.entries.find(item => item.id === (preferred??this.current?.id)) ??
        this.entries.find(item=>!!item.terrain===this.terrainLibrary));
    } catch (error) { this.report(error); }
  }

  pickCell(hit: PickedCell) {
    if (!hit.cell) { this.report('未命中有几何的体素，请点击目标或地形表面'); return; }
    const cell=hit.cell;
    try {
      this.collectFields();
      let index=this.regions.findIndex(region=>'cell' in region && region.cell.every((part,i)=>part===cell[i]));
      if (index<0) {
        if (this.regions.length>=assignmentLimit) throw new Error('档案赋值条目已达上限');
        index=this.regions.length;
        this.regions.push({name:'体素 '+cell.join(', '),cell,properties:{}});
      }
      this.activeRegion=index;
      this.showScope();
      this.report('已选中单体素'+(hit.size_m===undefined?'':' · 边长 '+Number(hit.size_m.toPrecision(4))+' m')+'。填写要覆盖的参数。');
      child('#model-cell-info').scrollIntoView({block:'start'});
    } catch (error) { this.report(error); }
  }

  adjustPose(yawDelta: number, pitchDelta: number) {
    if (!this.current) return;
    const yaw=(this.angles[1].valueAsNumber || 0)+yawDelta;
    const pitch=(this.angles[0].valueAsNumber || 0)+pitchDelta;
    this.angles[1].value=(yaw-Math.round(yaw/360)*360).toFixed(2);
    this.angles[0].value=Math.max(-180,Math.min(180,pitch)).toFixed(2);
    this.updateGeometry();
  }

  private showList() {
    const term = this.search.value.trim().toLowerCase();
    for (const tab of document.querySelectorAll<HTMLButtonElement>('[data-library]'))
      tab.setAttribute('aria-pressed',String((tab.dataset.library==='terrain')===this.terrainLibrary));
    child('#model-import').hidden=this.terrainLibrary;
    const visible = this.entries.filter(item => !!item.terrain===this.terrainLibrary &&
      (item.name + ' ' + item.category + ' ' + item.format + ' ' + item.library_path).toLowerCase().includes(term));
    child('#model-count').textContent = visible.length + ' 个';
    child('#model-list').replaceChildren(...visible.map(item => {
      const card = document.createElement('button');
      card.type = 'button'; card.className = 'model-card'; card.dataset.model = item.id;
      card.title=item.library_path;
      card.setAttribute('aria-pressed', String(item.id === this.current?.id));
      const image = document.createElement('span'); image.className = 'model-thumb';
      if (item.thumbnail_url) {
        const preview = document.createElement('img');
        preview.src = item.thumbnail_url;
        preview.alt = ''; preview.loading = 'lazy';
        image.append(preview);
      } else { image.textContent = item.format; }
      const info = document.createElement('span');
      const name = document.createElement('strong'), spec = document.createElement('small');
      name.textContent = item.name;
      spec.textContent = item.category + ' · ' + item.format + (item.has_voxel ? ' · 含体素' : '');
      info.append(name,spec); card.append(image,info);
      card.addEventListener('click', () => this.select(item));
      return card;
    }));
  }

  private select(entry?: Entry) {
    window.clearTimeout(this.refresh);
    if (entry) this.terrainLibrary=!!entry.terrain;
    if (entry?.id!==this.current?.id)
      this.representation=entry?.large_asset?'original':'voxel';
    this.current = entry;
    if (entry?.terrain && !entry.mesh_terrain) this.representation='voxel';
    this.showList();
    child('#model-description').textContent = entry?.description ?? '';
    this.form.hidden = child('#model-modes').hidden = this.product.disabled = !entry;
    this.saveButton.disabled = !entry || this.busy;
    if (!entry) return;
    child('.sensor-fields').hidden = entry.sensor_properties === undefined;
    child<HTMLInputElement>('#model-label').value = entry.name;
    this.angles.forEach((angle,i) => angle.value = String(entry.rotation_deg[i]));
    this.properties={...entry.sensor_properties};
    this.regions=structuredClone(entry.sensor_regions??[]);
    this.activeRegion=-1;
    this.showScope();
    child('#studio-title').textContent = entry.name;
    this.updateGeometry();
    this.updateMeasurement();
  }

  private updateGeometry() {
    if (!this.current) return;
    for (const button of document.querySelectorAll<HTMLButtonElement>('[data-representation]')) {
      button.hidden=!!this.current.terrain && !this.current.mesh_terrain && button.dataset.representation==='original';
      if (button.dataset.representation === 'voxel') button.textContent = this.current.has_voxel ? '体素表面' : '临时体素';
      button.setAttribute('aria-pressed',String(button.dataset.representation === this.representation));
    }
    child<HTMLButtonElement>('#model-pick').disabled=this.representation!=='voxel';
    if (this.angles.some(angle=>!angle.checkValidity())) return;
    this.preview(this.current,this.representation,this.angles.map(angle=>angle.valueAsNumber));
  }

  private updateProduct() {
    const product=this.product.value as Product;
    const radar=product==='echo' || product==='rcs';
    const bands=radar ? [['X · 9.6 GHz','X'],['S · 3.0 GHz','S'],['C · 5.6 GHz','C'],['Ku · 15 GHz','Ku']]
      : product==='infrared' ? [['中波 · MWIR','MWIR'],['长波 · LWIR','LWIR'],['短波 · SWIR','SWIR'],['可见光 · TV','TV']]
      : [['可见光 · TV','TV']];
    const previous=this.band.value;
    this.band.replaceChildren(...bands.map(([label,code])=>new Option(label,code)));
    if (bands.some(([,code])=>code===previous)) this.band.value=previous;
    this.band.disabled=bands.length===1;
    this.updateMeasurement();
  }

  private updateExperiment() {
    const mode=this.experiment.value as ModelExperiment['mode'];
    child('#model-chamber-control').hidden=mode!=='electromagnetic';
    child('#model-flow-controls').hidden=mode!=='dynamics';
    child('#model-lamp-controls').hidden=mode!=='optical';
    for (const [selector,visible] of [['#model-flow-controls',mode==='dynamics'],
      ['#model-lamp-controls',mode==='optical']] as const)
      for (const field of child(selector).querySelectorAll('input')) field.disabled=!visible;
    child('#model-flow-detail').hidden=mode!=='dynamics';
    child('#model-result-title').textContent=mode==='dynamics'?'动力学观察':'传感测量';
    this.product.hidden=mode!=='electromagnetic';
    this.band.hidden=mode==='dynamics';
    child('#model-experiment-hint').textContent={
      electromagnetic:'吸波锥用于暗室布景。右侧显示目标的 GPU 单站相干回波和 RCS。',
      dynamics:'改变模型姿态或来流，观察外包络流线和下游喷气的动态变化。',
      optical:'三盏灯独立调节。右侧在固定曝光下显示各灯的线性 GPU 辐亮度之和。',
      infrared:'按模型材质和温度，独立计算 TV、SWIR、MWIR、LWIR。'
    }[mode];
    const products=mode==='electromagnetic' ? [['RCS 圆环图','rcs'],['雷达回波 I/Q','echo']]
      : mode==='optical' ? [['可见光图','optical']] : [['多波段成像','infrared']];
    this.product.replaceChildren(...products.map(([title,value])=>new Option(title,value)));
    this.sendExperiment();
    this.product.dispatchEvent(new Event('change'));
  }

  private sendExperiment() {
    const mode=this.experiment.value as ModelExperiment['mode'];
    if (mode==='electromagnetic') this.setExperiment({mode,chamber:child<HTMLInputElement>('#model-chamber').checked});
    if (mode==='infrared') this.setExperiment({mode});
    const values=(...fields:HTMLInputElement[])=>fields.map(field=>{
      if (!field.checkValidity() || !Number.isFinite(field.valueAsNumber)) {
        field.reportValidity();
        throw new Error('请填写有效的实验数值');
      }
      return field.valueAsNumber;
    });
    try {
      if (mode==='dynamics') {
        const [azimuth_deg,wind_mps]=values(child<HTMLInputElement>('#model-wind-azimuth'),child<HTMLInputElement>('#model-wind-speed'));
        this.setExperiment({mode,azimuth_deg,wind_mps,jet:child<HTMLInputElement>('#model-jet').checked});
      }
      if (mode==='optical') {
        const lamps=this.lamps.map(lamp=>{
          const [azimuth_deg,elevation_deg,irradiance_w_m2]=values(lamp.azimuth,lamp.elevation,lamp.irradiance);
          return {enabled:lamp.enabled.checked,azimuth_deg,elevation_deg,irradiance_w_m2};
        });
        this.setExperiment({mode,lamps});
      }
    } catch (error) { this.report(error); }
  }

  private updateMeasurement() {
    if (!this.current) return;
    if (this.experiment.value==='dynamics') {
      this.measure(this.current,undefined,'运动学示意 · 来流速度为输入值 · CFD 压力、载荷和湍流数据待接入');
      return;
    }
    if (this.current.large_asset && this.representation==='original') {
      this.measure(this.current);
      return;
    }
    window.clearTimeout(this.refresh);
    try {
      const {sensor_properties,sensor_regions}=this.draft();
      this.measure(this.current,{sensor_properties,sensor_regions,band:this.band.value,
        product:this.band.value==='TV'?'optical':this.product.value as Product});
      child('#model-feedback').hidden=true;
    } catch (error) { this.report(error); }
  }

  private queuePreview() {
    window.clearTimeout(this.refresh);
    this.refresh=window.setTimeout(()=>this.updateMeasurement(),420);
  }

  private showScope() {
    this.scope.replaceChildren(new Option('整模','-1'),
      ...this.regions.map((region,index)=>new Option(region.name,String(index))));
    this.scope.value=String(this.activeRegion);
    const region=this.regions[this.activeRegion];
    const box=region && 'min_m' in region ? region : undefined;
    child('#model-region').hidden=!region;
    child('#model-region-bounds').hidden=!box;
    const cell=region && 'cell' in region ? region.cell : undefined;
    child('#model-cell-info').hidden=!cell;
    child('#model-cell-info').textContent=cell?'单体素 XYZ 索引 '+cell.join(', '):'';
    child<HTMLButtonElement>('#model-region-add').disabled=this.regions.length>=assignmentLimit;
    child<HTMLButtonElement>('#model-region-remove').disabled=!region;
    this.regionName.value=region?.name??'';
    this.lower.forEach((field,i)=>field.value=box?String(box.min_m[i]):'');
    this.upper.forEach((field,i)=>field.value=box?String(box.max_m[i]):'');
    const values=region?.properties??this.properties;
    for (const [key,selector] of sensorEntries)
      child<HTMLInputElement|HTMLSelectElement>(selector).value=values[key]===undefined?'':String(values[key]);
  }

  private collectFields() {
    const properties: Properties={};
    for (const [key,selector] of sensorEntries) {
      const field=child<HTMLInputElement|HTMLSelectElement>(selector);
      if (!field.checkValidity()) throw new Error('请检查传感材质的取值范围');
      if (field.value!=='') properties[key]=Number(field.value);
    }
    if (this.activeRegion<0) { this.properties=properties; return; }
    const name=this.regionName.value.trim();
    const current=this.regions[this.activeRegion];
    if ('cell' in current) {
      if (!name) throw new Error('请填写体素赋值名称');
      this.regions[this.activeRegion]={...current,name,properties};
      this.scope.options[this.activeRegion+1].text=name;
      return;
    }
    const minimum=this.lower.map(field=>field.valueAsNumber) as Triple;
    const maximum=this.upper.map(field=>field.valueAsNumber) as Triple;
    if (!name || [...this.lower,...this.upper].some(field=>!field.checkValidity()) ||
        minimum.some((low,i)=>!Number.isFinite(low) || !Number.isFinite(maximum[i]) || low>=maximum[i]))
      throw new Error('填写区域名称，并检查各坐标轴的最小值和最大值');
    this.regions[this.activeRegion]={name,min_m:minimum,max_m:maximum,properties};
    this.scope.options[this.activeRegion+1].text=name;
  }

  private draft(): Draft {
    this.collectFields();
    const rotation_deg=this.angles.map(angle=>angle.valueAsNumber);
    if (this.angles.some(angle=>!angle.checkValidity())) throw new Error('请检查档案姿态范围');
    return {sensor_properties:this.properties,
      sensor_regions:this.regions.filter(region=>Object.keys(region.properties).length>0),rotation_deg};
  }

  private async save() {
    const entry = this.current;
    if (!entry || this.busy) return;
    this.setBusy(true);
    try {
      const saved = await this.api<Entry>('/models/' + entry.id,'PUT',{
        expected_revision: entry.revision, name: child<HTMLInputElement>('#model-label').value,
        ...this.draft()
      });
      this.entries = this.entries.map(item => item.id === saved.id ? saved : item);
      if (this.current?.id === saved.id) this.select(saved);
      this.report('模型档案已保存');
    } catch (error) { this.report(error); }
    finally { this.setBusy(false); }
  }

  private async import() {
    const selection = this.file.files?.[0];
    this.file.value = '';
    if (!selection || this.busy) return;
    if (!selection.name.toLowerCase().endsWith('.glb') || selection.size > 24*1024*1024) {
      this.report('请选择不超过 24 MiB 的自包含 GLB'); return;
    }
    this.setBusy(true);
    this.report('正在导入模型');
    try {
      const item = await this.upload(selection);
      this.entries.push(item);
      this.select(item);
      this.report('模型已入库');
    } catch (error) { this.report(error); }
    finally { this.setBusy(false); }
  }

  private report(value: unknown) {
    const node = child('#model-feedback');
    node.hidden = false;
    node.textContent = value instanceof Error ? value.message : String(value);
  }

  private setBusy(busy: boolean) {
    this.busy = busy;
    child<HTMLButtonElement>('#model-import').disabled = busy;
    this.saveButton.disabled = busy || !this.current;
  }
}
