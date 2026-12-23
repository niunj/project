import {rtcFrames} from './viewport-rtc';
import {ViewportVideo, supportsViewportVideo, viewportCodec, viewportPackets} from './viewport-video';
import {VoxelEarthView, type RunSurface} from './voxel-earth-view';
import {type Anchor, type Vec} from './earth-geo';
import {type ModelExperiment, type PickedCell} from './model-panel';

export type Api = <T>(path: string, method?: string, body?: object) => Promise<T>;
type EarthScale = 'globe' | 'tb';
type Camera = { preset: EarthScale; yaw_deg: number; pitch_deg: number; zoom: number; pan_x: number; pan_y: number; focus_m?: [number, number, number] };
type SectionPick = {seq:number; frame_serial:number; x:number; y:number};
type ViewScope = { key: string; body: object; shared: boolean; forceNative: boolean; publishedCloud: boolean };
type ViewConnection = {
  id: string; scope: ViewScope; client: string; abort: AbortController;
  sentRevision: number; displayedRevision: number; frameToken: string;
  newestReceived?:number; lastPaint?:number; lastInput?:number;
  sending: boolean; reading: boolean; decoder?:ViewportVideo; channel?:RTCDataChannel;
};
const orbitDegreesPerPixel = .008 * 180 / Math.PI;
const zoomPerNotch = .82;
const clamp = (value: number, min: number, max: number) => Math.max(min, Math.min(max, value));
const homeCamera = (preset: EarthScale): Camera => ({preset, yaw_deg: 0, pitch_deg: 0, zoom: 1, pan_x: 0, pan_y: 0});

export class EarthViewport {
  private readonly canvas = document.querySelector<HTMLCanvasElement>('#earth')!;
  private readonly message = document.querySelector<HTMLElement>('#earth-message')!;
  private readonly status = document.querySelector<HTMLElement>('#render-status')!;
  private readonly presets = document.querySelectorAll<HTMLButtonElement>('[data-preset]');
  private readonly context = this.canvas.getContext('2d', { alpha: false })!;
  private readonly slider = document.querySelector<HTMLInputElement>('#view-zoom')!;
  private readonly rendererToggle = document.querySelector<HTMLButtonElement>('#toggle-earth-renderer')!;
  private readonly gpuCanvas = document.createElement('canvas');
  private readonly markerLayer = document.createElement('div');
  private readonly sectionButton = document.createElement('button');
  private readonly sectionPanel = document.createElement('div');
  private readonly sectionTarget = document.createElement('select');
  private readonly sectionAxis = document.createElement('select');
  private readonly sectionPosition = document.createElement('input');
  private readonly sectionSide = document.createElement('button');
  private readonly sectionStatus = document.createElement('span');
  private readonly sceneOverlays = {reference_grid:false,pose_tracks:false,observed_tracks:false};
  private readonly gridButton = document.createElement('button');
  private readonly tracksButton = document.createElement('button');
  private readonly observedTracksButton = document.createElement('button');
  private sectionReverse = false;
  private sectionPick?: SectionPick;
  private sectionRevision=0;
  private gpu?: VoxelEarthView;
  private localOpening = false;
  private localUnavailable = false;
  private localRun?: AbortController;
  private localDisplayedRevision = -1;
  private pickSequence = 0;
  private anchor: Anchor = {lat:25.078,lon:121.772};
  private markerNodes: {element: HTMLElement; position: Vec; world: boolean}[]=[];
  private rendererChoice=new URLSearchParams(location.search).get('renderer');
  private camera = homeCamera('globe');
  private scope?: ViewScope;
  private view?: ViewConnection;
  private opening = false;
  private closing?: Promise<void>;
  private generation = 0;
  private retryAt = 0;
  private dragging?: { id: number; x: number; y: number; action: 'orbit' | 'pan' | 'dolly' | 'pose' };
  private modelPose = [0,0,0];
  private modelRadarRays = false;
  private modelExperiment?: ModelExperiment;
  private cellPick?: {x:number;y:number;seq:number};
  private cameraVersion = 0;
  private readonly rtcInput = new URLSearchParams(location.search).get('controls')==='rtc';
  private readonly rtc = new URLSearchParams(location.search).get('transport')!=='avc';
  private minimumCameraVersion = 0;
  // Return a commit closure so pixels and state change in the same paint.
  frameState?: (key:string,headers:Headers)=>Promise<(()=>boolean|void)|undefined>;
  onScaleChange?: (scale: EarthScale) => void;
  onGroundPick?: (position: Vec) => void;
  onModelPoseDrag?: (yaw: number, pitch: number) => void;
  onModelManualCamera?: () => void;
  onModelCell?: (hit:PickedCell) => void;

  constructor(private readonly api: Api, private readonly token: () => string) {
    const activityChanged=()=>{
      ++this.cameraVersion;
      const view=this.view;
      if(view && !view.sending) void this.sendCamera(view);
    };
    document.addEventListener('visibilitychange',activityChanged);
    window.addEventListener('focus',activityChanged);
    window.addEventListener('blur',activityChanged);
    window.addEventListener('pagehide',()=>this.resetConnection());
    this.gpuCanvas.className='webgpu-earth';
    this.gpuCanvas.hidden=true;
    this.gpuCanvas.setAttribute('aria-hidden','true');
    this.markerLayer.className='earth-markers';
    this.canvas.before(this.gpuCanvas,this.markerLayer);
    this.installSections();
    this.installSceneOverlays();
    this.rendererToggle.addEventListener('click',()=>{
      this.rendererChoice=this.gpu?'native':'webgpu';
      this.resetConnection();
      this.message.textContent='正在切换地球渲染方式';
      this.message.hidden=false;
    });
    for (const node of this.presets) node.addEventListener('click', () => {
      this.chooseScale(node.dataset.preset as EarthScale);
    });
    for (const node of document.querySelectorAll<HTMLButtonElement>('[data-zoom]'))
      node.addEventListener('click', () => this.zoom(node.dataset.zoom === 'in' ? zoomPerNotch : 1 / zoomPerNotch));
    this.slider.addEventListener('input', () => this.setZoom(2 ** -this.slider.valueAsNumber));
    document.querySelector('#reset-camera')!.addEventListener('click', () => this.setPreset(this.camera.preset));
    this.canvas.addEventListener('pointerdown', event => {
      if (event.button < 0 || event.button > 2) return;
      if (event.altKey && !this.sectionPanel.hidden) return;
      if (this.studio()) this.onModelManualCamera?.();
      const action = event.button === 2 ? 'dolly' : event.shiftKey && event.button===0 && this.studio() ? 'pose'
        : event.shiftKey || (event.button === 0 && event.ctrlKey) ? 'pan' : 'orbit';
      event.preventDefault();
      this.canvas.focus({preventScroll: true});
      this.canvas.setPointerCapture(event.pointerId);
      this.dragging = { id: event.pointerId, x: event.clientX, y: event.clientY, action };
      this.canvas.dataset.dragging = 'true';
    });
    this.canvas.addEventListener('pointermove', event => {
      const drag = this.dragging;
      if (!drag || drag.id !== event.pointerId) return;
      const dx = event.clientX - drag.x, dy = event.clientY - drag.y;
      if (drag.action === 'dolly') this.zoom(Math.exp(dy * .0035));
      else if (drag.action === 'pose') this.onModelPoseDrag?.(dx*orbitDegreesPerPixel,dy*orbitDegreesPerPixel);
      else if (drag.action === 'pan' && !this.studio()) {
        this.camera.pan_x = clamp(this.camera.pan_x - dx * .0016, -4, 4);
        this.camera.pan_y = clamp(this.camera.pan_y + dy * .0016, -4, 4);
        ++this.cameraVersion;
      } else this.rotate(dx, dy);
      drag.x = event.clientX;
      drag.y = event.clientY;
      this.flushInput();
    });
    this.canvas.addEventListener('lostpointercapture', () => {
      this.dragging = undefined;
      this.minimumCameraVersion=Math.max(this.minimumCameraVersion,this.cameraVersion);
      this.flushInput(true);
      delete this.canvas.dataset.dragging;
    });
    this.canvas.addEventListener('contextmenu', event => event.preventDefault());
    this.canvas.addEventListener('dblclick', () => this.setPreset(this.camera.preset));
    this.canvas.addEventListener('click', event=>{
      if(event.altKey && !this.sectionPanel.hidden && this.canvas.dataset.renderer==='native_voxel') {
        if(!this.canvas.dataset.sectionReady){
          this.sectionStatus.textContent='剖切画面加载中，完成后请点选';
          return;
        }
        const rect=this.canvas.getBoundingClientRect();
        const serial=Number(this.canvas.dataset.nativeFrame);
        if(rect.width>0 && rect.height>0 && Number.isSafeInteger(serial) && serial>0) {
          this.sectionPick={seq:++this.pickSequence,frame_serial:serial,
            x:clamp((event.clientX-rect.x)/rect.width,0,1),y:clamp((event.clientY-rect.y)/rect.height,0,1)};
          this.sectionStatus.textContent='正在读取体素';
          ++this.cameraVersion;
        }
        return;
      }
      if (!event.altKey || !this.gpu) return;
      void this.pickGround(event);
    });
    this.canvas.addEventListener('wheel', event => {
      event.preventDefault();
      const delta = event.deltaY * (event.deltaMode === 1 ? 32 : event.deltaMode === 2 ? 100 : 1);
      this.zoom(zoomPerNotch ** (-clamp(delta, -400, 400) / 100));
    }, { passive: false });
    this.canvas.addEventListener('keydown', event => {
      const keys: Record<string, [number, number]> = { ArrowLeft: [-12, 0], ArrowRight: [12, 0], ArrowUp: [0, 12], ArrowDown: [0, -12] };
      if (keys[event.key]) {
        event.preventDefault();
        this.rotate(...keys[event.key]);
        this.flushInput();
      }
      if (event.key === '+' || event.key === '=') this.zoom(zoomPerNotch);
      if (event.key === '-') this.zoom(1 / zoomPerNotch);
      if (!this.studio() && (event.key === 'Home' || event.key === 'End')) {
        event.preventDefault();
        this.chooseScale(event.key === 'Home' ? 'globe' : 'tb');
      }
    });
    window.setInterval(() => void this.updateConnection(), 33);
    const paint=()=>{
      const view=this.view;
      if(view && !document.hidden && !view.sending && view.sentRevision<this.cameraVersion)
        void this.sendCamera(view);
      if (this.gpu && !document.hidden && !this.canvas.hidden) {
        const before=this.gpuCanvas.dataset.frames;
        this.gpu.frame(this.camera,this.anchor,this.cameraVersion);
        if (before!==this.gpuCanvas.dataset.frames) this.localFrame();
      }
      requestAnimationFrame(paint);
    };
    requestAnimationFrame(paint);
  }

  private installSections() {
    this.sectionPanel.className='glass section-tools';
    this.sectionPanel.hidden=true;
    this.sectionButton.type=this.sectionSide.type='button';
    this.sectionButton.textContent='体素剖切';
    this.sectionButton.setAttribute('aria-pressed','false');
    this.sectionButton.hidden=true;
    this.sectionAxis.setAttribute('aria-label','剖切轴');
    this.sectionTarget.setAttribute('aria-label','剖切目标');
    this.sectionAxis.replaceChildren(...['X','Y','Z'].map((axis,i)=>new Option(axis,String(i))));
    this.sectionTarget.add(new Option('自动目标',''));
    this.sectionPosition.type='range';
    this.sectionPosition.min='0';
    this.sectionPosition.max='1';
    this.sectionPosition.step='.001';
    this.sectionPosition.value='.5';
    this.sectionPosition.setAttribute('aria-label','剖切位置');
    this.sectionSide.textContent='反向保留';
    this.sectionSide.setAttribute('aria-pressed','false');
    this.sectionStatus.setAttribute('role','status');
    this.sectionStatus.textContent='Alt + 单击查看体素';
    this.sectionPanel.append(this.sectionTarget,this.sectionAxis,this.sectionPosition,this.sectionSide,this.sectionStatus);
    document.querySelector('#view-tools')?.append(this.sectionButton,this.sectionPanel);
    this.sectionButton.addEventListener('click',()=>{
      this.sectionPanel.hidden=!this.sectionPanel.hidden;
      this.sectionButton.setAttribute('aria-pressed',String(!this.sectionPanel.hidden));
      this.sectionPick=undefined;
      if(this.gpu) this.resetConnection();
      this.sectionRevision=++this.cameraVersion;
      delete this.canvas.dataset.sectionReady;
      this.sectionStatus.textContent='等待剖切画面';
    });
    for(const input of [this.sectionAxis,this.sectionTarget,this.sectionPosition])
      input.addEventListener('input',()=>{this.sectionRevision=++this.cameraVersion;delete this.canvas.dataset.sectionReady;});
    this.sectionSide.addEventListener('click',()=>{
      this.sectionReverse=!this.sectionReverse;
      this.sectionSide.setAttribute('aria-pressed',String(this.sectionReverse));
      this.sectionRevision=++this.cameraVersion;
      delete this.canvas.dataset.sectionReady;
    });
  }

  private installSceneOverlays() {
    const buttons=[['reference_grid',this.gridButton,'参考网格'],
      ['pose_tracks',this.tracksButton,'规划航迹'],
      ['observed_tracks',this.observedTracksButton,'运行轨迹']] as const;
    for(const [key,button,label] of buttons) {
      button.type='button';
      button.textContent=label;
      button.hidden=true;
      button.setAttribute('aria-pressed','false');
      button.addEventListener('click',()=>{
        const wasServer=this.usesNative();
        this.sceneOverlays[key]=!this.sceneOverlays[key];
        button.setAttribute('aria-pressed',String(this.sceneOverlays[key]));
        if(wasServer!==this.usesNative())this.resetConnection();
        ++this.cameraVersion;
      });
    }
    document.querySelector('#view-tools')?.append(this.gridButton,this.tracksButton,this.observedTracksButton);
  }

  show(key: string, source: object, preset: EarthScale, shared = false, anchor?: Anchor, forceNative = false, publishedCloud = false) {
    if (anchor && Number.isFinite(anchor.lat) && Number.isFinite(anchor.lon) && JSON.stringify(anchor)!==JSON.stringify(this.anchor)) {
      this.anchor=anchor;
      ++this.cameraVersion;
    }
    if (key === this.scope?.key && this.scope.forceNative===forceNative && this.scope.publishedCloud===publishedCloud) return;
    const sameModel = this.scope && 'model_id' in this.scope.body && 'model_id' in source &&
      this.scope.body.model_id===source.model_id;
    this.resetConnection();
    this.cellPick=undefined;
    this.sectionPick=undefined;
    this.sectionPanel.hidden=true;
    this.sectionButton.setAttribute('aria-pressed','false');
    this.sectionButton.hidden='model_id' in source || 'sensor_preview' in source || !!document.querySelector('#view-tools[data-station]');
    this.gridButton.hidden=this.tracksButton.hidden=this.observedTracksButton.hidden=this.sectionButton.hidden||forceNative;
    this.scope = { key, body: source, shared, forceNative, publishedCloud };
    this.rendererToggle.hidden=this.studio()||forceNative||publishedCloud;
    this.slider.min = shared ? '-10.64' : '-2';
    this.slider.max = shared ? '7.96' : '2';
    if (!sameModel) this.setPreset(preset);
    this.minimumCameraVersion = this.cameraVersion;
    this.status.textContent = '正在准备三维视口';
    this.message.textContent = 'sensor_preview' in source ? 'GPU 正在测量草稿参数' :
      this.studio() ? '正在加载独立模型' : preset === 'globe' ? '正在加载地球' : '正在加载局部地形';
    this.message.hidden = false;
  }

  clear() {
    this.scope = undefined;
    this.sectionPanel.hidden=this.sectionButton.hidden=true;
    this.gridButton.hidden=this.tracksButton.hidden=this.observedTracksButton.hidden=true;
    this.resetConnection();
    this.context.clearRect(0,0,this.canvas.width,this.canvas.height);
    delete this.canvas.dataset.layoutRevision;
    this.canvas.dispatchEvent(new CustomEvent('radio-validation-frame'));
  }

  focus(position: [number, number, number], zoom?:number, yaw=0, pitch=0) {
    if (!this.scope?.shared) return;
    this.camera = {...homeCamera('tb'),focus_m:position,yaw_deg:yaw,pitch_deg:pitch};
    this.setZoom(zoom ?? ('run_id' in this.scope.body ? .25 : .009));
    this.minimumCameraVersion = this.cameraVersion;
    this.canvas.dataset.requestedFocus = String(this.cameraVersion);
    this.canvas.focus({preventScroll:true});
  }

  follow(position:Vec){
    if(!this.scope?.shared||this.camera.preset==='globe'||!this.camera.focus_m)return false;
    if(position.some((v,i)=>Math.abs(this.camera.focus_m![i]-v)>.001)){
      this.camera.focus_m=position;
      ++this.cameraVersion;
    }
    return true;
  }

  resetConnection() {
    if(this.view) {
      this.view.abort.abort();
      this.closeViewport(this.view.id,this.view.client);
      this.view=undefined;
    }
    this.localRun?.abort();
    this.localRun=undefined;
    this.gpu?.destroy();
    this.gpu=undefined;
    this.gpuCanvas.hidden=true;
    this.markerLayer.hidden=true;
    this.canvas.classList.remove('local-earth-active');
    this.canvas.removeAttribute('data-renderer');
    delete this.canvas.dataset.contentRevision;
    this.localUnavailable=false;
    this.localDisplayedRevision=-1;
    delete this.canvas.dataset.activeGround;
    this.clearPick();
    ++this.generation;
    this.retryAt = 0;
  }

  private closeViewport(id: string,client: string) {
    const closing=fetch('/api/v1/views/'+encodeURIComponent(id),{
      method:'DELETE',headers:{'X-Client-Id':client},keepalive:true,signal:AbortSignal.timeout(2000)
    }).then(()=>{},()=>{});
    this.closing=closing;
    void closing.then(()=>{if(this.closing===closing)this.closing=undefined;});
  }

  chooseScale(scale: EarthScale) {
    if (this.scope?.shared) {
      this.camera = homeCamera('tb');
      this.setZoom(scale === 'globe' ? 920 : 1);
      this.minimumCameraVersion=this.cameraVersion;
      return;
    }
    if (this.studio() || this.camera.preset === scale) return;
    this.setPreset(scale);
    this.onScaleChange?.(scale);
  }

  private studio() { return !!this.scope && 'model_id' in this.scope.body; }

  private usesNative() {
    if (!this.sectionPanel.hidden) return true;
    if (this.camera.preset!=='globe'&&Object.values(this.sceneOverlays).some(Boolean)) return true;
    if (this.scope?.forceNative || this.scope?.publishedCloud) return true;
    if (this.rendererChoice==='native'||this.rendererChoice==='vsg') return true;
    if (this.rendererChoice==='webgpu') return false;
    // The native viewport draws scene effects from the same committed world frame.
    return true;
  }

  private setPreset(preset: EarthScale) {
    if (this.studio()) this.onModelManualCamera?.();
    const wasNative=this.usesNative();
    const changedScale = preset !== this.camera.preset;
    if ((preset === 'globe') !== (this.camera.preset === 'globe')) {
      this.message.textContent = preset === 'globe' ? '正在加载地球' : '正在加载局部地形';
      this.message.hidden = false;
    }
    this.camera = homeCamera(preset);
    if (wasNative!==this.usesNative()) this.resetConnection();
    this.slider.value = '0';
    for (const button of this.presets) {
      if (this.scope?.shared && !('run_id' in this.scope.body)) button.removeAttribute('aria-pressed');
      else button.setAttribute('aria-pressed', String(button.dataset.preset === preset));
    }
    ++this.cameraVersion;
    if (changedScale) this.minimumCameraVersion = this.cameraVersion;
  }

  private zoom(factor: number) {
    this.setZoom(this.camera.zoom * factor);
  }

  private setZoom(zoom: number) {
    if (this.studio()) this.onModelManualCamera?.();
    this.camera.zoom = this.scope?.shared ? clamp(zoom, .004, 1600) : clamp(zoom, .25, 4);
    this.slider.valueAsNumber = -Math.log2(this.camera.zoom);
    if(this.scope?.shared&&'run_id' in this.scope.body)for(const button of this.presets)
      button.setAttribute('aria-pressed',String(button.dataset.preset===(this.camera.zoom>180?'globe':'tb')));
    ++this.cameraVersion;
    this.flushInput();
  }

  private rotate(dx: number, dy: number) {
    if (this.studio()) this.onModelManualCamera?.();
    const yaw = this.camera.yaw_deg + dx * orbitDegreesPerPixel;
    this.camera.yaw_deg = yaw - Math.round(yaw / 360) * 360;
    this.camera.pitch_deg = clamp(this.camera.pitch_deg + dy * orbitDegreesPerPixel, -89, 89);
    ++this.cameraVersion;
  }

  modelCamera() {
    return this.scope && this.studio() ? this.cameraRequest(this.scope,false) : undefined;
  }

  pickModelCell(clientX:number,clientY:number) {
    if (!this.studio() || this.canvas.dataset.renderer!=='vsg'&&this.canvas.dataset.renderer!=='native_voxel') return false;
    const rect=this.canvas.getBoundingClientRect();
    const scale=Math.min(rect.width/this.canvas.width,rect.height/this.canvas.height);
    const width=this.canvas.width*scale,height=this.canvas.height*scale;
    const x=(clientX-rect.left-(rect.width-width)/2)/width;
    const y=(clientY-rect.top-(rect.height-height)/2)/height;
    if (x<0 || x>1 || y<0 || y>1) return false;
    this.cellPick={x,y,seq:++this.cameraVersion};
    return true;
  }

  setModelSweepYaw(yaw: number) {
    if (!this.studio()) return;
    this.camera.yaw_deg=yaw-Math.round(yaw/360)*360;
    ++this.cameraVersion;
  }

  setModelPose(rotation: number[]) {
    if (this.modelPose.every((value,index)=>value===rotation[index])) return;
    this.modelPose=rotation;
    ++this.cameraVersion;
  }

  setModelRadarRays(visible: boolean) {
    if (this.modelRadarRays===visible) return;
    this.modelRadarRays=visible;
    ++this.cameraVersion;
  }

  setModelExperiment(experiment: ModelExperiment) {
    this.modelExperiment=experiment;
    ++this.cameraVersion;
  }

  private cameraRequest(scope: ViewScope, includePick=true) {
    const run='run_id' in scope.body;
    const activity={lighting_visible:!document.hidden,lighting_priority:document.hasFocus()?2:1};
    const section=this.sectionPanel.hidden?{}:{section:{object:this.sectionTarget.value,
      axis:Number(this.sectionAxis.value),position:this.sectionPosition.valueAsNumber,reverse:this.sectionReverse},
      ...(this.sectionPick?{section_pick:this.sectionPick}:{})};
    const overlays=this.gridButton.hidden?{}:{scene_overlays:{...this.sceneOverlays}};
    if (run) {
      const globe=this.camera.preset==='globe' || (scope.shared && this.camera.zoom>180);
      return {...this.camera, ...activity, ...section, ...overlays, input_revision:this.cameraVersion, preset:globe?'globe':'scene',
        zoom:clamp(globe && scope.shared ? this.camera.zoom/920 : this.camera.zoom, !globe && this.camera.focus_m ? .004 : .25, 4)};
    }
    const studio='model_id' in scope.body ? {model_rotation_deg:this.modelPose,radar_rays:this.modelRadarRays,
      model_experiment:this.modelExperiment,
      ...(includePick && this.cellPick ? {pick_cell:this.cellPick} : {})} : {};
    return {...this.camera, ...studio, ...activity, ...section, ...overlays, input_revision: this.cameraVersion, preset: scope.shared ? 'workspace'
      : this.camera.preset === 'tb' ? 'area' : 'globe'};
  }

  private async updateConnection() {
    const {scope, view} = this, client = this.token();
    if (!scope || !client || document.hidden || Date.now() < this.retryAt) return;
    if (!this.studio() && !this.usesNative() && !this.localUnavailable) {
      if (!this.gpu && !this.localOpening) void this.openLocal(scope,client);
      return;
    }
    if (view?.client === client) {
      if (!view.sending && view.sentRevision < this.cameraVersion) void this.sendCamera(view);
      if (!view.reading) void this.readFrames(view);
      return;
    }
    if (this.opening || this.closing) return;
    if (view) {this.resetConnection();return;}
    this.opening = true;
    const generation = this.generation;
    const camera = this.cameraRequest(scope);
    try {
      if(!await supportsViewportVideo())throw Error('原生视口需要 HTTPS 或 localhost 及 H.264 WebCodecs');
      if(this.generation!==generation || this.token()!==client)return;
      const {view_id} = await this.api<{view_id: string}>('/views', 'POST',
        {...scope.body, camera,video:this.rtc?'webrtc':'h264'});
      if (this.generation !== generation || this.token() !== client) {
        this.closeViewport(view_id,client);
        return;
      }
      this.view = {id:view_id, scope, client, abort:new AbortController(), sentRevision:camera.input_revision,
        displayedRevision:-1, frameToken:'', sending:false, reading:false};
      void this.readFrames(this.view);
    } catch (error) {
      if (this.generation === generation && this.token() === client) this.report(error);
    } finally { this.opening = false; }
  }

  setMarkers(markers: {name: string; position: Vec; world?: boolean; select?:()=>void}[]) {
    this.markerNodes=markers.map(marker=>{
      const element=document.createElement('span');
      element.textContent=marker.name;
      if(marker.select){
        element.setAttribute('role','button');
        element.tabIndex=0;
        element.onclick=marker.select;
        element.onkeydown=ev=>{if(ev.key==='Enter'||ev.key===' '){ev.preventDefault();marker.select?.();}};
      }
      return {element,position:marker.position,world:marker.world??false};
    });
    this.markerLayer.replaceChildren(...this.markerNodes.map(marker=>marker.element));
    this.positionMarkers();
  }

  private positionMarkers() {
    if (!this.gpu) return;
    for (const marker of this.markerNodes) {
      const p=this.gpu.projectMarker(marker.position,this.anchor,marker.world);
      marker.element.hidden=!p;
      if (p) marker.element.style.transform=`translate(${p[0]}px, ${p[1]}px) translate(-50%, -120%)`;
    }
  }

  private localFrame() {
    if (!this.gpu?.ready) return;
    this.message.hidden=true;
    this.canvas.dataset.renderer='webgpu';
    this.canvas.dataset.scale=this.camera.preset==='globe' || (this.scope?.shared && this.camera.zoom>180) ? 'globe' : 'tb';
    this.canvas.dataset.cameraRevision=String(this.cameraVersion);
    this.canvas.dataset.cameraZoom=String(this.camera.zoom);
    const surface=this.gpuCanvas.dataset.activeGround??'';
    if (surface!==this.canvas.dataset.activeGround) this.clearPick();
    this.canvas.dataset.activeGround=surface;
    if (this.localDisplayedRevision!==this.cameraVersion) {
      this.localDisplayedRevision=this.cameraVersion;
      this.canvas.dispatchEvent(new CustomEvent('voxel-earth-frame',{detail:{cameraRevision:this.cameraVersion,zoom:this.camera.zoom}}));
    }
    this.status.textContent=`WebGPU · ${this.gpu.tileCount} 块 · ${this.gpuCanvas.width} × ${this.gpuCanvas.height}` +
      (this.canvas.dataset.activeGround ? ` · 地表 r${this.canvas.dataset.activeGround}` : '');
    this.positionMarkers();
  }

  private clearPick() {
    ++this.pickSequence;
    delete this.canvas.dataset.picked;
    delete this.canvas.dataset.pickVerified;
  }

  private async pickGround(event: MouseEvent) {
    const gpu=this.gpu,scope=this.scope;
    if (!gpu || !scope) return;
    this.clearPick();
    const pick=this.pickSequence;
    const rect=this.canvas.getBoundingClientRect();
    const hit=gpu.pick((event.clientX-rect.left)/rect.width,(event.clientY-rect.top)/rect.height,this.anchor);
    if (!hit) {
      this.status.textContent='WebGPU · 拾取射线无地表命中';
      return;
    }
    this.canvas.dataset.picked=JSON.stringify(hit.position);
    this.onGroundPick?.(hit.position);
    const source=scope.body as {run_id?:string;expected_generation_id?:string};
    const revision=this.canvas.dataset.activeGround;
    if (!revision || !source.run_id || !source.expected_generation_id) return;
    try {
      const path=`/runs/${encodeURIComponent(source.run_id)}/earth/${encodeURIComponent(source.expected_generation_id)}/pick`;
      const confirmed=await this.api<{position_m:Vec;surface_revision:string}|undefined>(path,'POST',{
        surface_revision:revision,origin_m:hit.origin,direction:hit.direction
      });
      if (confirmed && this.gpu===gpu && pick===this.pickSequence && this.canvas.dataset.activeGround===confirmed.surface_revision) {
        this.canvas.dataset.picked=JSON.stringify(confirmed.position_m);
        this.canvas.dataset.pickVerified=confirmed.surface_revision;
        this.status.textContent=`WebGPU · 地表 r${confirmed.surface_revision} · 拾取高程 ${confirmed.position_m[1].toFixed(2)} m`;
      }
    } catch (error) {
      if (this.gpu===gpu && pick===this.pickSequence)
        this.status.textContent=error instanceof Error ? error.message : '地表拾取确认失败';
    }
  }

  private async openLocal(scope: ViewScope,client: string) {
    const generation=this.generation;
    this.localOpening=true;
    try {
      const gpu=await VoxelEarthView.create(this.gpuCanvas,client);
      if (this.generation!==generation || this.token()!==client) {gpu.destroy();return;}
      this.gpu=gpu;
      this.rendererToggle.textContent='原生视图';
      this.gpuCanvas.hidden=false;
      this.markerLayer.hidden=false;
      this.canvas.classList.add('local-earth-active');
      void gpu.lost.then(()=>{
        if (this.gpu===gpu) {this.resetConnection();this.localUnavailable=true;}
      });
      const source=scope.body as {run_id?:string; expected_generation_id?:string};
      if (source.run_id && source.expected_generation_id) {
        const controller=new AbortController();
        this.localRun=controller;
        const path=`/runs/${encodeURIComponent(source.run_id)}/earth/${encodeURIComponent(source.expected_generation_id)}`;
        void this.followSurface(gpu,path,source.expected_generation_id,client,controller.signal);
      }
    } catch {
      if (this.generation===generation) this.localUnavailable=true;
    } finally {this.localOpening=false;}
  }

  private async followSurface(gpu: VoxelEarthView,path: string,generation: string,client: string,signal: AbortSignal) {
    while (!signal.aborted && this.gpu===gpu) {
      try {
        const response=await fetch('/api/v1'+path,{headers:{'X-Client-Id':client,'X-Wait-For-Surface':'1',
          'X-After-Surface':gpu.localSurface?.surface_revision??''},signal:AbortSignal.any([signal,AbortSignal.timeout(4000)])});
        if (response.status===204) continue;
        if (response.status===401 || response.status===409) return;
        if (!response.ok) throw new Error('无法读取仿真地表');
        const state=await response.json() as RunSurface;
        if (state.generation_id===generation && !signal.aborted) {
          this.anchor=state.anchor;
          await gpu.setSurface(state,path+'/');
        }
      } catch {if (!signal.aborted) await new Promise(resolve=>setTimeout(resolve,1000));}
    }
  }

  // Send the first pose immediately. Collapse high-rate events to the latest
  // absolute pose, retaining the animation frame as a trailing-edge retry.
  private flushInput(final=false) {
    const view=this.view;
    if(!view||view.sending||view.sentRevision>=this.cameraVersion||document.hidden)return;
    if(!final&&performance.now()-(view.lastInput??-Infinity)<8)return;
    void this.sendCamera(view);
  }

  private async sendCamera(view: ViewConnection) {
    view.lastInput=performance.now();
    view.sending = true;
    const camera = this.cameraRequest(view.scope);
    try {
      if(this.rtcInput&&view.channel?.readyState==='open'){
        // Recompute the newest absolute pose on the next animation frame.
        if(view.channel.bufferedAmount>16384)return;
        view.channel.send(JSON.stringify(camera));
      } else await this.api('/views/' + view.id + '/camera', 'PUT', camera);
      view.sentRevision = camera.input_revision;
    } catch (error) {
      if (this.view === view && this.token() === view.client) this.report(error);
    } finally {
      view.sending = false;
      if(this.view===view && camera.input_revision<this.cameraVersion && !view.channel?.bufferedAmount &&
         (document.hidden||!this.dragging||performance.now()-view.lastInput>=8))
        void this.sendCamera(view);
    }
  }

  private async *frames(view:ViewConnection) {
    if(this.rtc){
      this.canvas.dataset.transport='webrtc';
      yield* rtcFrames(this.api,view.id,view.abort.signal,view);
      return;
    }
    while(this.view===view&&!document.hidden){
      const response = await fetch('/api/v1/views/' + view.id + '/frame', {
        headers: {'X-Client-Id': view.client, 'X-After-Frame': view.frameToken, 'X-Wait-For-Frame': '1','X-Video-Stream':'1'},
        signal: AbortSignal.any([view.abort.signal, AbortSignal.timeout(3500)])
      });
      if (this.view!==view) return;
      if (response.status === 204) {
        if (response.headers.get('X-Frame-Wait') !== '1')
          await new Promise(resolve => setTimeout(resolve, 140));
        continue;
      }
      if (response.status === 404) { this.resetConnection(); return; }
      if (!response.ok) throw new Error((await response.json()).message ?? '视口暂不可用');
      const streaming=response.headers.get('Content-Type')==='application/vnd.voxel.avc-stream';
      this.canvas.dataset.transport=streaming?'avc-stream':'single-frame';
      yield* viewportPackets(response);
    }
  }

  private async readFrames(view: ViewConnection) {
    view.reading = true;
    const current = () => this.view === view && this.token() === view.client;
    try {
      for await(const packet of this.frames(view)) {
        if(!current()||document.hidden)return;
        view.frameToken=packet.headers.get('X-Frame-Token')??'';
        const rev=packet.headers.get('X-Camera-Revision');
        const revision=rev===null?undefined:Number(rev);
        // Recheck after asynchronous decode. Keep previews flowing during a
        // long drag even when the sender always leads the latest complete IDR.
        const obsolete=()=>revision!==undefined&&(
          revision<Math.max(view.displayedRevision,this.minimumCameraVersion)||
          (revision<this.cameraVersion&&revision===view.displayedRevision)||
          (revision<(view.newestReceived??-1)&&performance.now()-(view.lastPaint??-Infinity)<65));
        if(obsolete())continue;
        const received=Date.now();
        const state=this.frameState?.(view.scope.key,packet.headers);
        const scale=this.camera.preset;
        let decodeStart=performance.now();
        let bitmap:ImageBitmap|VideoFrame;
        if(packet.headers.get('X-Frame-Codec')===viewportCodec) {
          const encoded='avc' in packet?packet.avc:await packet.arrayBuffer();
          if(!current())return;
          try {
            view.decoder??=new ViewportVideo(view.abort.signal);
            decodeStart=performance.now();
            bitmap=await view.decoder.decode(encoded);
          } catch(error) {
            if(current())this.resetConnection();
            throw error;
          }
        } else throw Error('视口未收到 H.264 数据');
        try {
          const decodeMs=performance.now()-decodeStart;
          const commit=await state;
          if(current()&&this.camera.preset===scale&&(!state||commit)&&
              !obsolete()&&commit?.()!==false) {
            this.displayFrame(bitmap,packet.headers,view,revision);
            view.lastPaint=performance.now();
            const sent=Number(packet.headers.get('X-Sent-Unix-Ms'));
            this.canvas.dispatchEvent(new CustomEvent('viewport-presented',{detail:{
              tick:this.canvas.dataset.tick, decodeMs, deliveryMs:sent?received-sent:null,
              internalWidth:Number(packet.headers.get('X-Internal-Width')),internalHeight:Number(packet.headers.get('X-Internal-Height')),
              terrainAsync:packet.headers.get('X-Terrain-Async')==='1',lateCamera:packet.headers.get('X-Late-Camera')==='1',
              gpuMs:Number(packet.headers.get('X-Gpu-Ms')),renderMs:Number(packet.headers.get('X-Render-Ms')),
              encodeMs:Number(packet.headers.get('X-Encode-Ms')),codec:this.canvas.dataset.codec,
              slot:packet.headers.get('X-Video-Slot'),cpu:JSON.parse(packet.headers.get('X-Render-Cpu')??'null'),
              path:packet.headers.get('X-Video-Path')
            }}));
          }
        } finally {bitmap.close();}
      }
    } catch (error) {
      if (current()) this.report(error);
    } finally { view.reading = false; }
  }

  private displayFrame(bitmap: ImageBitmap|VideoFrame, headers: Headers, view: ViewConnection, revision?: number) {
    const width='displayWidth' in bitmap ? bitmap.displayWidth : bitmap.width;
    const height='displayHeight' in bitmap ? bitmap.displayHeight : bitmap.height;
    this.canvas.dataset.codec=headers.get('X-Frame-Codec')??'';
    this.canvas.dataset.videoPath=headers.get('X-Video-Path')??'';
    this.canvas.dataset.hostReadback=headers.get('X-Host-Readback-Bytes')??'';
    if (this.canvas.width !== width || this.canvas.height !== height) {
      this.canvas.width = width; this.canvas.height = height;
    }
    this.context.drawImage(bitmap, 0, 0);
    if (revision !== undefined) view.displayedRevision = revision;
    this.canvas.dataset.scale = this.cameraRequest(view.scope).preset;
    this.canvas.dataset.token = view.frameToken;
    this.canvas.dataset.sequence = headers.get('X-Frame-Sequence') ?? '';
    this.canvas.dataset.tick = headers.get('X-Sim-Tick') ?? '';
    this.canvas.dataset.snapshotRevision=headers.get('X-Snapshot-Revision')??'';
    const layout = headers.get('X-Layout-Revision') ?? '';
    this.canvas.dataset.layoutRevision = layout;
    this.canvas.dataset.cameraRevision = headers.get('X-Camera-Revision') ?? '';
    this.canvas.dataset.cameraZoom = headers.get('X-Camera-Zoom') ?? '';
    this.canvas.dataset.nativeFrame=headers.get('X-Native-Frame')??'';
    this.canvas.dataset.renderer=headers.get('X-Render-Backend')??'unknown';
    this.canvas.dataset.solidInstances=headers.get('X-Native-Solid-Instances')??'';
    this.canvas.dataset.solidFallback=headers.get('X-Native-Solid-Fallback')??'';
    this.canvas.dataset.earthTiles=headers.get('X-Earth-Tiles')??'';
    const ready=!this.sectionPanel.hidden&&revision!==undefined&&revision>=this.sectionRevision&&headers.has('X-Voxel-Section');
    if(ready&&!this.canvas.dataset.sectionReady&&!this.sectionPick)this.sectionStatus.textContent='Alt + 单击查看体素';
    if(ready)this.canvas.dataset.sectionReady='1';
    else delete this.canvas.dataset.sectionReady;
    const available=headers.get('X-Voxel-Solids');
    if(available && this.sectionTarget.dataset.ids!==available) {
      this.sectionTarget.dataset.ids=available;
      const object=this.sectionTarget.value;
      this.sectionTarget.replaceChildren(new Option('自动目标',''),
        ...(JSON.parse(available) as string[]).map(id=>new Option(id,id)));
      if(Array.from(this.sectionTarget.options).some(option=>option.value===object))this.sectionTarget.value=object;
    }
    const result=headers.get('X-Section-Pick');
    if(result && this.sectionPick) {
      const hit=JSON.parse(result);
      if(hit.seq===this.sectionPick.seq) {
        this.sectionPick=undefined;
        this.sectionStatus.textContent=hit.status==='hit' ? `${hit.object} · ${hit.cap?'剖面':'表面'} [${hit.cell.join(', ')}]` :
          hit.status==='expired' ? '该画面已更新，请重新点选' : '当前位置没有体素';
      }
    }
    const pick=headers.get('X-Cell-Pick');
    if (pick && this.cellPick) {
      const hit=JSON.parse(pick) as PickedCell;
      if (hit.seq===this.cellPick.seq) {
        this.cellPick=undefined;
        this.onModelCell?.(hit);
      }
    }
    const geometry = headers.get('X-Content-Revision') ?? '';
    if (this.canvas.dataset.contentRevision !== geometry) {
      this.canvas.dataset.contentRevision = geometry;
      this.canvas.dispatchEvent(new Event('voxel-content-revision'));
    }
    const radio=headers.get('X-Radio-Validation');
    const packet=radio?JSON.parse(new TextDecoder().decode(Uint8Array.from(atob(radio),c=>c.charCodeAt(0)))):null;
    this.canvas.dispatchEvent(new CustomEvent('radio-validation-frame',{detail:
      packet?.tick===this.canvas.dataset.tick&&packet?.content_revision===geometry?packet:null}));
    this.rendererToggle.textContent='WebGPU 视图';
    this.message.hidden = true;
    this.status.textContent = (this.canvas.dataset.renderer==='native_voxel' ? '原生 Vulkan · ' : 'Vulkan · ') + width + ' × ' + height + (this.canvas.dataset.codec===viewportCodec?' · H.264':'') +
      (layout ? ' · 共享工程 r' + layout : ' · 渲染帧 #' + this.canvas.dataset.sequence + ' · 步 ' + this.canvas.dataset.tick);
  }

  private report(error: unknown) {
    this.message.textContent = error instanceof Error ? error.message : '无法读取三维视口';
    this.message.hidden = false;
    this.resetConnection();
    this.retryAt = Date.now() + 1800;
  }
}
