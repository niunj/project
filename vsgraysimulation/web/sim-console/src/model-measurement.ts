import { ApiError, element } from './client';
import { type Api } from './earth-view';
import { type SensorPreview } from './model-panel';

type Camera = {input_revision: number};
type MeasurementView = {id: string; token: string; revision: number; displayed: number; sending: boolean};

export class ModelMeasurement {
  private readonly image = element<HTMLCanvasElement>('model-result-image');
  private readonly context = this.image.getContext('2d',{alpha:false})!;
  private readonly status = element('model-result-status');
  private request?: {model_id: string; sensor_preview: SensorPreview};
  private key = '';
  private working = false;
  private client = '';
  private view?: MeasurementView;
  private retryAt = 0;

  constructor(private readonly api: Api, private readonly session: () => string,
              private readonly camera: () => Camera | undefined) {
    window.setInterval(() => void this.update(),60);
  }

  show(model_id: string, sensor_preview: SensorPreview) {
    const body = {model_id,sensor_preview};
    const key = JSON.stringify(body);
    if (key===this.key) return;
    this.clear();
    this.key=key;
    this.request=structuredClone(body);
    this.status.textContent='GPU 正在计算当前草稿';
  }

  clear() {
    this.key='';
    this.request=undefined;
    this.view=undefined;
    this.retryAt=0;
    delete this.image.dataset.cameraRevision;
    delete this.image.dataset.token;
    this.image.hidden=true;
  }

  private async sendCamera(view: MeasurementView,camera: Camera) {
    view.sending=true;
    try {
      await this.api('/views/'+view.id+'/camera','PUT',camera);
      view.revision=camera.input_revision;
    } catch (error) {
      if (this.view===view) {
        this.status.textContent=error instanceof Error ? error.message : '无法更新观察方向';
        this.view=undefined;
        this.retryAt=Date.now()+600;
      }
    } finally { view.sending=false; }
  }

  private async update() {
    const request=this.request, camera=this.camera(), client=this.session();
    if (this.working || !request || !camera || !client || document.hidden || Date.now()<this.retryAt) return;
    if (client!==this.client) {
      this.client=client;
      this.view=undefined;
    }
    const current=()=>this.request===request && this.session()===client;
    this.working=true;
    try {
      if (!this.view) {
        const reply=await this.api<{view_id:string}>('/views','POST',{
          ...request, channel:'measurement', representation:'sensor', camera
        });
        if (!current()) return;
        this.view={id:reply.view_id,token:'',revision:camera.input_revision,displayed:-1,sending:false};
      }
      const view=this.view;
      if (view.displayed!==camera.input_revision) {
        this.status.textContent='GPU 测量正在跟随姿态';
        if (view.revision!==camera.input_revision && !view.sending) void this.sendCamera(view,camera);
      }
      const response=await fetch('/api/v1/views/'+view.id+'/frame',{
        headers:{'X-Client-Id':client,'X-After-Frame':view.token}, signal:AbortSignal.timeout(3500)
      });
      if (!current() || this.view!==view || response.status===204) return;
      if (!response.ok) throw new ApiError(response.status,(await response.json()).message??'传感结果暂不可用');
      view.token=response.headers.get('X-Frame-Token')??'';
      const stamp=response.headers.get('X-Camera-Revision');
      const revision=stamp===null ? -1 : Number(stamp);
      const latest=this.camera()?.input_revision??-1;
      if (revision<0 || revision<view.displayed || revision>latest) { await response.body?.cancel(); return; }
      const bitmap=await createImageBitmap(await response.blob());
      try {
        if (!current() || this.view!==view) return;
        if (this.image.width!==bitmap.width || this.image.height!==bitmap.height) {
          this.image.width=bitmap.width;
          this.image.height=bitmap.height;
        }
        this.context.drawImage(bitmap,0,0);
        view.displayed=revision;
        this.image.dataset.cameraRevision=String(revision);
        this.image.dataset.token=view.token;
        this.image.hidden=false;
        this.status.textContent=revision===this.camera()?.input_revision ? 'GPU 测量已更新 · 当前草稿' : 'GPU 测量正在跟随姿态';
      } finally { bitmap.close(); }
    } catch (error) {
      if (!current()) return;
      this.status.textContent=error instanceof Error ? error.message : '传感结果暂不可用';
      if (error instanceof ApiError && (error.status===404 || error.status===503)) this.view=undefined;
      this.retryAt=Date.now()+1500;
    } finally { this.working=false; }
  }
}
