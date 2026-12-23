import {listPublication} from './listing';
import { type Api } from './earth-view';
import { type Anchor } from './earth-geo';

export type Project = { owner?:string;project_id: string; name: string; published_revision_id: string; description?: string; area?: string; thumbnail?: string };
type Coordinates = [number, number, number];
type SceneObject = { id: string; role: string; position_m: Coordinates; editable: boolean; model_id?: string; label?: string };
type Action = { op: 'place' | 'add_target' | 'route' | 'attach_sensor'; profile?:string; speed_mps?:number; points?:{local_m:Coordinates}[]; object?: string; id?: string; model?: string; position: {local_m: Coordinates} };
type Plan = { format: string; actions: Action[] };
export type Layout = {
  project_id: string; revision: number; positions: Record<string, Coordinates>; objects: SceneObject[];
  editable?: boolean;
  geo_anchor: Partial<Anchor>;
  model_bindings?: Record<string, { revision: number }>;
  environment?: {ocean: boolean};
  last_edit?: {author: string} | null;
};
type HistoryEntry = { revision: number; last_edit?: { author?: string } | null };
type Publication = { snapshot_id: string; layout_revision: number };

const child = <T extends HTMLElement>(selector: string) => document.querySelector<T>(selector)!;
const localNames: Record<string, string> = {
  'taipei-coast': '台北近海地形', 'taipei-terrain': '台北地形', 'assumed-bed': '演示海底',
  'survey-vessel': '近岸测量船', 'survey-wing': 'Skywalker X8', 'aircraft': 'F-16 体素平台'
};

export class DesignPanel {
  private project?: Project;
  private editorRevision=0;
  private layout?: Layout;
  private selected?: SceneObject;
  private busy = false;
  private refreshing = false;
  private readonly move=child<HTMLFormElement>('#move-object');
  private readonly coordinates=Array.from(this.move.querySelectorAll('input'));
  private dirty=false;
  private base=0;
  private undo?:{id:string;revision:number;value:Coordinates|null};
  private readonly form = child<HTMLFormElement>('#smart-layout');
  private readonly apply = child<HTMLButtonElement>('#smart-apply');
  private readonly planView = child('#smart-preview');
  private readonly instruction = child<HTMLTextAreaElement>('#smart-instruction');
  private prepared?: { expected_revision: number; plan: Plan };
  private readonly feedback = child('#design-feedback');
  private readonly deploymentFeedback = child('#deployment-feedback');
  private readonly launch = child<HTMLButtonElement>('#run-layout');
  private readonly publish = child<HTMLButtonElement>('#publish-layout');
  private readonly online = child<HTMLButtonElement>('#online-layout');
  private readonly launchPublication = child<HTMLButtonElement>('#run-published-layout');
  private readonly history = child<HTMLButtonElement>('#show-layout-history');
  private readonly revisions = child<HTMLSelectElement>('#layout-history-revisions');
  private readonly restore = child<HTMLButtonElement>('#restore-layout');
  private publication?: Publication;
  private historyBase?: number;
  private readonly bind = child<HTMLButtonElement>('#apply-model-profile');
  private readonly unbind = child<HTMLButtonElement>('#clear-model-profile');

  constructor(private readonly api: Api,
              private readonly preview: (project: Project, layout: Layout) => void,
              private readonly opened: (runId: string) => void,
              private readonly focus: (position: Coordinates) => void) {
    child('#invite-editor').onsubmit=e=>{
      e.preventDefault();
      void this.members(child<HTMLInputElement>('#editor-account').value.trim(),true);
    };
    this.move.oninput=()=>{this.dirty=true;};
    this.move.onsubmit=e=>{e.preventDefault();void this.moveObject(false);};
    this.move.onreset=e=>{e.preventDefault();this.dirty=false;this.selectObject(this.selected);};
    child('#revert-move').onclick=()=>void this.moveObject(true);
    this.form.addEventListener('submit', event => {
      event.preventDefault();
      void this.prepare();
    });
    this.instruction.addEventListener('input', () => this.clearPlan());
    this.apply.addEventListener('click', () => void this.persist());
    this.launch.addEventListener('click', () => void this.start());
    this.publish.addEventListener('click', () => void this.publishDraft());
    this.online.onclick=async()=>{
      const {publication,project}=this;
      if(!project||project.owner||!publication||this.busy)return;
      this.setBusy(true);
      try{
        const result=await listPublication(this.api,project,publication.snapshot_id,'发布版 r'+publication.layout_revision);
        if(result&&project===this.project)this.feedback.textContent=result;
      }catch(e){this.report(e);}finally{this.setBusy(false);}
    };
    this.launchPublication.addEventListener('click', () => void this.start(this.publication));
    this.history.addEventListener('click', () => void this.showHistory());
    this.restore.addEventListener('click', () => void this.restoreDraft());
    this.bind.addEventListener('click', () => void this.bindProfile(false));
    this.unbind.addEventListener('click', () => void this.bindProfile(true));
    child('#focus-object').addEventListener('click', () => {
      const object = this.selected;
      if (object && this.layout) this.focus(this.layout.positions[object.id] ?? object.position_m);
    });
  }

  private async members(account?:string,allow=false){
    const p=this.project;
    if(!p||p.owner||!sessionStorage.getItem('vsim.account'))return;
    const root=child('#editors');
    try{
      const result=await this.api<{revision:number;members:string[]}>(this.path(p,'editors'),account?'POST':'GET',
        account?{account,allow,expected_revision:this.editorRevision}:undefined);
      if(this.project!==p)return;
      this.editorRevision=result.revision;
      child('#collaboration').hidden=false;
      root.replaceChildren(...result.members.map(who=>{
        const button=document.createElement('button');
        button.textContent=who+' · 撤销授权';button.onclick=()=>void this.members(who,false);
        return button;
      }));
      if(account)child<HTMLInputElement>('#editor-account').value='';
    }catch(e){this.report(e);if(account)void this.members();}
  }

  close() {
    this.project = undefined;
    this.layout = undefined;
    this.clearHistory();
    this.selectObject(undefined);
  }

  showPreview() {
    if (this.project && this.layout) this.preview(this.project, this.layout);
  }

  pickGround(position: Coordinates) {
    const point=position.map(value=>value.toFixed(2)).join(', ');
    this.deploymentFeedback.textContent='拾取地表位置（东、上、南，米） '+point;
    if (!this.selected?.editable) return;
    this.coordinates.forEach((input,i)=>input.value=position[i].toFixed(3));
    this.dirty=true;
    if(this.project?.owner)return;
    this.instruction.value=`移动到 (${point}) 米`;
    this.clearPlan();
    this.instruction.focus();
  }

  private path(project: Project, action = 'layout') {
    return '/projects/' + encodeURIComponent(project.project_id) + '/' + action +
      '?revision=' + encodeURIComponent(project.published_revision_id)+(project.owner?'&owner='+encodeURIComponent(project.owner):'');
  }

  async selectProject(project: Project) {
    this.project = project;this.undo=undefined;this.dirty=false;
    this.layout = undefined;
    this.clearHistory();
    this.selectObject(undefined);
    child('#workspace-name').textContent = project.owner?project.owner+' · 协作位置编辑':project.name;
    child('#collaboration').hidden=true;
    child('#design').classList.toggle('guest-draft',!!project.owner);
    if(!project.owner)void this.members();
    child('#design-title').textContent = project.name;
    child('#design-anchor').textContent = '正在读取场景';
    this.feedback.textContent = '';
    try {
      const layout = await this.api<Layout>(this.path(project));
      if (this.project !== project) return;
      this.layout = layout;
      this.selectObject(layout.objects.find(object => object.editable) ?? layout.objects[0]);
      const { lat, lon, alt } = layout.geo_anchor;
      child('#design-anchor').textContent = lat !== undefined && lon !== undefined
        ? `WGS84 · ${Math.abs(lat).toFixed(4)}° ${lat<0?'S':'N'} · ${Math.abs(lon).toFixed(4)}° ${lon<0?'W':'E'} · 锚点 ${(alt ?? 0).toFixed(1)} m`
        : '场景地理视口';
      this.showPreview();
      if(!project.owner)void this.loadPublications(project);
    } catch (error) {
      if (this.project === project) this.report(error);
    }
  }

  selectMarker(id:string){
    const item=this.layout?.objects.find(o=>o.id===id);
    if(item)this.selectObject(item);
  }

  private async moveObject(undo:boolean){
    const {project,layout,selected}=this;
    if(!project||!layout||!selected?.editable||this.busy)return;
    if(undo&&this.undo?.id!==selected.id)return;
    const previous=layout.positions[selected.id]??null;
    const change=undo?this.undo!.value:this.coordinates.map(x=>x.valueAsNumber);
    const expected=undo?this.undo!.revision:this.base;
    this.setBusy(true);
    try{
      const result=await this.api<Layout>(this.path(project),'PUT',{
        expected_revision:expected,position_updates:{[selected.id]:change}
      });
      if(project!==this.project)return;
      this.layout=result;
      this.undo=undo?undefined:{id:selected.id,revision:result.revision,value:previous};
      this.dirty=false;
      this.selectObject(result.objects.find(o=>o.id===selected.id));
      this.showPreview();
      this.feedback.textContent=(undo?'已撤销移动':'已保存位置')+' · r'+result.revision;
    }catch(e){this.report(e,child('#move-hint'));}finally{this.setBusy(false);}
  }

  selectedModel() { return this.selected?.model_id; }

  async refresh() {
    const project = this.project;
    if (!project || this.busy || this.refreshing) return;
    this.refreshing = true;
    try {
      const updated = await this.api<Layout>(this.path(project));
      if (this.project !== project || this.busy || updated.revision <= (this.layout?.revision ?? -1)) return;
      if (!this.layout) { await this.selectProject(project); return; }
      this.layout = updated;
      const id = this.selected?.id;
      this.selectObject(updated.objects.find(object => object.id === id), true);
      this.showPreview();
    } finally { this.refreshing = false; }
  }

  private selectObject(object?: SceneObject, preservePlan = false) {
    if(this.selected?.id!==object?.id)this.dirty=false;
    this.selected = object;
    this.move.hidden=!object?.editable;
    child<HTMLButtonElement>('#revert-move').disabled=!object||this.undo?.id!==object.id;
    if (!preservePlan) {
      this.clearPlan();
      this.deploymentFeedback.textContent = '';
    }
    this.instruction.placeholder = object?.editable
      ? '添加 skywalker-x8 到 (20, 250, 50) 米，或移动选中目标'
      : '添加 skywalker-x8 到 (20, 250, 50) 米';
    child('#design-object-name').textContent = object ? object.label ?? localNames[object.id] ?? object.id : '选择场景对象';
    child('#design-object-id').textContent = object?.id ?? '';
    child('#design-note').textContent = object && !object.editable ? '该对象的位置取自发布场景' : '';
    child('#layout-version').textContent = this.layout ? `共享 r${this.layout.revision}` : '';
    child('#edit-author').textContent = this.layout?.last_edit ? '最近提交 · ' + this.layout.last_edit.author : '';
    child('#focus-object').hidden = object?.role !== 'target';
    const binding = object ? this.layout?.model_bindings?.[object.id] : undefined;
    child('#sensor-binding').hidden = !!this.project?.owner || !object?.model_id;
    this.unbind.hidden = !binding;
    child('#binding-note').textContent = binding ? `传感材质 · 模型档案 r${binding.revision}` : '传感材质 · 使用场景设置';
    this.launch.disabled = !this.layout || this.busy;
    this.versionButtons();
    const position = child('#object-position');
    position.hidden = !object?.editable;
    position.replaceChildren();
    if (object && this.layout && object.editable) {
      const values = this.layout.positions[object.id] ?? object.position_m;
      if(!this.dirty){
        this.base=this.layout.revision;
        this.coordinates.forEach((input,i)=>input.value=String(values[i]));
      }
      child('#move-hint').textContent=this.dirty&&this.base!==this.layout.revision?
        '共享版本已变化，保留当前输入。同一对象冲突时请重读位置。':'单位为米 · Alt 单击地表可填入坐标';
      ['东 X','上 Y','南 Z'].forEach((label, index) => {
        const pair = document.createElement('div');
        const name = document.createElement('dt'), value = document.createElement('dd');
        name.textContent = label; value.textContent = values[index] + ' m';
        pair.append(name, value); position.append(pair);
      });
    }
    this.renderObjects();
  }

  private renderObjects() {
    const objects = this.layout?.objects ?? [];
    child('#object-count').textContent = objects.length ? `${objects.length} 个` : '';
    if (!this.layout) { child('#design-objects').replaceChildren(); return; }
    const makeGroup = (title: string, rows: SceneObject[]) => {
      const group = document.createElement('details');
      group.open = true;
      const label = document.createElement('summary');
      label.textContent = title;
      group.append(label,...rows.map(object => this.choice(object.label ?? localNames[object.id] ?? object.id,
        object.role, object.id === this.selected?.id, () => this.selectObject(object))));
      return group;
    };
    const environment = document.createElement('p');
    environment.className = 'subline scene-env';
    environment.textContent = (this.layout.environment?.ocean ? '海洋' : '地球海洋') + ' · 天空 · 云';
    child('#design-objects').replaceChildren(environment,makeGroup('体素地形',objects.filter(o=>o.role==='terrain')),
      makeGroup('目标',objects.filter(o=>o.role!=='terrain')));
  }

  private choice(title: string, kind: string, selected: boolean, action: () => void) {
    const node = document.createElement('button');
    node.type = 'button';
    node.textContent = title;
    node.dataset.kind = kind;
    node.setAttribute('aria-pressed', String(selected));
    node.addEventListener('click', action);
    return node;
  }

  private clearPlan() {
    this.prepared = undefined;
    this.planView.hidden = this.apply.hidden = true;
  }

  private async prepare() {
    const project = this.project, layout = this.layout, selected = this.selected;
    if (!project || !layout || this.busy) return;
    this.clearPlan();
    this.setBusy(true);
    try {
      const planned = await this.api<{expected_revision: number; plan: Plan}>(
        this.path(project).replace('/layout?', '/layout-plan?'), 'POST', {
        expected_revision: layout.revision, selected: selected?.id, instruction: this.instruction.value
      });
      if (this.project !== project || this.selected?.id !== selected?.id) return;
      this.prepared = planned;
      this.planView.replaceChildren(...planned.plan.actions.map(action => {
        const row = document.createElement('p');
        if (action.op === 'route' || action.op === 'attach_sensor') {
          row.textContent = action.object + (action.op === 'route'
            ? ' · ' + action.points?.length + ' 个航点 · ' + action.speed_mps + ' m/s' : ' · 挂载 ' + action.profile);
          return row;
        }
        const name = action.op === 'add_target' ? `添加 ${action.model} · ${action.id}`
          : `移动 ${localNames[action.object ?? ''] ?? action.object}`;
        row.textContent = name +
          ' → ' + action.position.local_m.join(' / ') + ' m';
        return row;
      }));
      this.planView.hidden = this.apply.hidden = false;
      this.deploymentFeedback.textContent = '请确认方案后提交到共享工程';
    } catch (error) { this.report(error,this.deploymentFeedback); }
    finally { this.setBusy(false); }
  }

  private async persist() {
    const project = this.project, prepared = this.prepared, selected = this.selected;
    if (!project || !prepared || this.busy) return;
    this.setBusy(true);
    try {
      const saved = await this.api<Layout>(this.path(project), 'PUT', prepared);
      if (this.project !== project) return;
      this.layout = saved;
      const newObject = prepared.plan.actions.find(action => action.op === 'add_target')?.id;
      this.selectObject(saved.objects.find(object => object.id === (newObject ?? selected?.id)));
      this.deploymentFeedback.textContent = '已提交，同一工程的其他客户端会收到更新';
      this.instruction.value = '';
      this.showPreview();
    } catch (error) { this.report(error,this.deploymentFeedback); }
    finally { this.setBusy(false); }
  }

  private clearHistory() {
    this.publication = undefined;
    this.historyBase = undefined;
    this.revisions.replaceChildren();
    child('#layout-history').hidden = true;
  }

  private versionButtons() {
    const available = !!this.layout && !this.busy;
    this.publish.disabled = !available;
    this.history.disabled = !available;
    this.restore.disabled = !available || !this.layout?.editable || !this.revisions.options.length;
    this.online.hidden=!this.publication||!!this.project?.owner;
    this.online.disabled=!available||!this.publication;
    this.launchPublication.hidden = !this.publication;
    this.launchPublication.disabled = !available || !this.publication;
    if (this.publication) this.launchPublication.textContent = `运行发布版 r${this.publication.layout_revision}`;
  }

  private async loadPublications(project: Project) {
    try {
      const data = await this.api<{entries: Publication[]}>(this.path(project,'layout-publications'));
      if (this.project !== project || this.publication) return;
      this.publication = data.entries[0];
      this.versionButtons();
    } catch { /* Keep draft editing available on older backends. */ }
  }

  private async showHistory() {
    const {project,layout} = this;
    if (!project || !layout || this.busy) return;
    this.setBusy(true);
    try {
      const data = await this.api<{entries: HistoryEntry[]}>(this.path(project,'layout-history'));
      if (this.project !== project) return;
      this.revisions.replaceChildren(...data.entries.filter(entry => entry.revision !== layout.revision).map(entry =>
        new Option(`r${entry.revision}${entry.last_edit?.author ? ' · ' + entry.last_edit.author : ''}`, String(entry.revision))));
      this.historyBase = layout.revision;
      child('#layout-history').hidden = false;
    } catch (error) { this.report(error); }
    finally { this.setBusy(false); }
  }

  private async restoreDraft() {
    const {project,layout,selected} = this;
    if (!project || !layout || !this.revisions.value || this.historyBase === undefined || this.busy) return;
    this.setBusy(true);
    try {
      const restored = await this.api<Layout>(this.path(project,'layout-restore'),'POST',{
        expected_revision: this.historyBase, target_revision: Number(this.revisions.value)
      });
      if (this.project !== project) return;
      this.layout = restored;
      child('#layout-history').hidden = true;
      this.selectObject(restored.objects.find(object => object.id === selected?.id));
      this.feedback.textContent = `已恢复历史内容，新草稿为 r${restored.revision}`;
      this.showPreview();
    } catch (error) { this.report(error); }
    finally { this.setBusy(false); }
  }

  private async publishDraft() {
    const {project,layout} = this;
    if (!project || !layout || this.busy) return;
    this.setBusy(true);
    try {
      const published = await this.api<Publication>(this.path(project,'layout-publications'),'POST',{
        expected_revision: layout.revision
      });
      if (this.project !== project) return;
      this.publication = published;
      this.feedback.textContent = `已发布 r${published.layout_revision} · ${published.snapshot_id.slice(0,12)}`;
    } catch (error) { this.report(error); }
    finally { this.setBusy(false); }
  }

  private async start(publication?: Publication) {
    const project = this.project, layout = this.layout;
    if (!project || !layout || this.busy) return;
    this.setBusy(true);
    try {
      const run = await this.api<{ run_id: string }>('/runs', 'POST', {
        project_id: project.project_id, published_revision_id: project.published_revision_id,
        ...(publication ? {layout_snapshot_id: publication.snapshot_id} : {layout_revision: layout.revision})
      });
      this.opened(run.run_id);
    } catch (error) { this.report(error); }
    finally { this.setBusy(false); }
  }

  private async bindProfile(clear: boolean) {
    const {project, layout, selected} = this;
    if (!project || !layout || !selected?.model_id || this.busy) return;
    this.setBusy(true);
    try {
      const profile = clear ? undefined : await this.api<{revision: number}>('/models/' + selected.model_id);
      if (this.project !== project || this.selected !== selected) return;
      const saved = await this.api<Layout>(this.path(project).replace('/layout?', '/model-binding?'), 'PUT', {
        expected_revision: layout.revision, object: selected.id, model_revision: profile?.revision ?? null
      });
      if (this.project !== project) return;
      this.layout = saved;
      const selectedId = this.selected?.id;
      this.selectObject(saved.objects.find(object => object.id === selectedId));
      this.feedback.textContent = clear ? '已恢复场景材质' : '场景草稿已保存此档案版本';
      this.showPreview();
    } catch (error) { this.report(error); }
    finally { this.setBusy(false); }
  }

  private report(error: unknown, target = this.feedback) { target.textContent = error instanceof Error ? error.message : String(error); }

  private setBusy(busy: boolean) {
    this.busy = busy;this.move.inert=busy;
    const submit = this.form.querySelector<HTMLButtonElement>('button[type=submit]')!;
    submit.disabled = this.apply.disabled = this.bind.disabled = this.unbind.disabled = busy;
    this.launch.disabled = busy || !this.layout;
    this.versionButtons();
  }
}
