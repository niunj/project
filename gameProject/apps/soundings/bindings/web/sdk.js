// The same v1 C ABI is exported directly by the wasm32 build.
export class ChartSDK {
  static async create(bytes) {
    const { instance } = await WebAssembly.instantiate(bytes, {});
    return new ChartSDK(instance.exports);
  }
  constructor(api) {
    if (api.snd_abi() !== 1) throw Error("Unsupported ABI");
    this.api = api;
    this.view = api.snd_create();
    this.buffer = 0;
    this.capacity = 0;
    this.decoder = new TextDecoder();
    if (!this.view) throw Error("Cannot create view");
  }
  read(p) {
    const bytes = new Uint8Array(this.api.memory.buffer);
    return this.decoder.decode(bytes.subarray(p, bytes.indexOf(0,p)));
  }
  check(ok) {
    if (!ok) throw Error(this.read(this.api.snd_error(this.view)));
  }
  reserve(n) {
    if (n <= this.capacity) return;
    if (n > 67108864) throw Error("超过 64 MiB 限制");
    if (this.buffer) this.api.snd_free(this.buffer,this.capacity);
    this.buffer = this.api.snd_alloc(n);
    this.capacity = this.buffer ? n : 0;
    if (!this.buffer) throw Error("无法分配内存");
  }
  open(bytes) { this.load(bytes,false); }
  update(bytes) { this.load(bytes,true); }
  setTime(index) { this.check(this.api.snd_set_time(this.view,index)); }
  json(p) { this.check(p); return JSON.parse(this.read(p)); }
  capabilities() { return this.json(this.api.snd_capabilities(this.view)); }
  metrics() { return this.json(this.api.snd_metrics(this.view)); }
  configureCache(tiles=64,grid=48) { this.check(this.api.snd_configure_cache(this.view,tiles,grid,0,0,0,0)); }
  clearCache() { this.check(this.api.snd_clear_cache(this.view,0)); }
  layers() { return this.json(this.api.snd_layers(this.view)); }
  addLayer(bytes) {
    this.reserve(bytes.byteLength);
    new Uint8Array(this.api.memory.buffer,this.buffer,bytes.byteLength).set(new Uint8Array(bytes));
    const id=this.api.snd_layer_add(this.view,this.buffer,bytes.byteLength);
    this.check(id); return id;
  }
  setLayer(id,visible,opacity,z) { this.check(this.api.snd_layer_set(this.view,id,+visible,opacity,z)); }
  layerTime(id,index) { this.check(this.api.snd_layer_time(this.view,id,index)); }
  removeLayer(id) { this.check(this.api.snd_layer_remove(this.view,id)); }
  annotate(marks) {
    const bytes=new TextEncoder().encode(JSON.stringify(marks));
    this.reserve(bytes.length);
    new Uint8Array(this.api.memory.buffer,this.buffer,bytes.length).set(bytes);
    this.check(this.api.snd_annotations(this.view,this.buffer,bytes.length));
  }
  diagnostics() { return this.json(this.api.snd_diagnostics(this.view)); }
  catalogue(product,section) { return this.json(this.api.snd_catalogue(this.view,product,section)); }
  feature(index) { return this.json(this.api.snd_feature_json(this.view,index)); }
  sample(lon,lat) { return this.json(this.api.snd_sample(this.view,lon,lat)); }
  search(term,offset=0,limit=100) {
    const bytes=new TextEncoder().encode(term);
    this.reserve(bytes.length);
    new Uint8Array(this.api.memory.buffer,this.buffer,bytes.length).set(bytes);
    return this.json(this.api.snd_search(this.view,this.buffer,bytes.length,offset,limit));
  }
  load(bytes,delta) {
    this.reserve(bytes.byteLength);
    new Uint8Array(this.api.memory.buffer, this.buffer, bytes.byteLength).set(new Uint8Array(bytes));
    this.check((delta?this.api.snd_apply_update:this.api.snd_open)(this.view,this.buffer,bytes.byteLength));
  }
  resize(w,h) { this.check(this.api.snd_resize(this.view,w,h)); }
  demo() { this.check(this.api.snd_demo(this.view)); }
  fit() { this.api.snd_fit(this.view); }
  pan(dx,dy) { this.api.snd_pan(this.view,dx,dy); }
  zoom(f,x,y) { this.api.snd_zoom(this.view,f,x,y); }
  style(mask,night) { this.api.snd_style(this.view,mask,+night); }
  pick(x,y) { return JSON.parse(this.read(this.api.snd_pick(this.view,x,y))); }
  info() { return JSON.parse(this.read(this.api.snd_info(this.view))); }
  render() {
    const {width,height} = this.info();
    const n=width*height*4;
    this.reserve(n);
    this.check(this.api.snd_render(this.view,this.buffer,n));
    return new Uint8ClampedArray(this.api.memory.buffer,this.buffer,n).slice();
  }
  dispose() {
    if(this.buffer) this.api.snd_free(this.buffer,this.capacity);
    this.api.snd_destroy(this.view);
    this.buffer=this.view=this.capacity=0;
  }
}
