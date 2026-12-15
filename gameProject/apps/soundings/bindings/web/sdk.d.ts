export interface ChartInfo {
  name:string; format:"S-57"|"S-101"|"S-102"|"S-104"|"S-111"|"S-124"|"DEMO"; features:number; skipped:number;
  edition:number; update:number; withdrawn:boolean; bounds:number[];
  grid:null|{count:number;active:number;time:string;epsg:number;columns:number;rows:number;fields:string[]};
  width:number; height:number; lon:number; lat:number; mpp:number;
  night:boolean; layers:number; revision:number
}
export interface Selection {
  lon:number; lat:number; revision:number;
  hits?:number[];
  feature?: {id:number; index?:number; type:string; geometry:string; depth?:number|null; attributes:Record<string,string|number|null>}
}
export class ChartSDK {
  private constructor();
  static create(bytes:ArrayBuffer):Promise<ChartSDK>;
  open(bytes:ArrayBuffer):void;
  update(bytes:ArrayBuffer):void; setTime(index:number):void;
  capabilities():Record<string,unknown>; diagnostics():Record<string,unknown>;
  catalogue(product:57|101,section:1|2|3):Record<string,unknown>;
  feature(index:number):Record<string,unknown>;
  sample(lon:number,lat:number):Selection["feature"]|null;
  search(term:string,offset?:number,limit?:number):{total:number;indices:number[]};
  resize(width:number,height:number):void;
  demo():void; fit():void; pan(dx:number,dy:number):void;
  zoom(factor:number,x:number,y:number):void; style(mask:number,night:boolean):void;
  pick(x:number,y:number):Selection; info():ChartInfo; render():Uint8ClampedArray;
  metrics():Record<string,unknown>; configureCache(tiles?:number,grid?:number):void;
  clearCache():void; layers():Array<Record<string,unknown>>; addLayer(bytes:ArrayBuffer):number;
  setLayer(id:number,visible:boolean,opacity:number,z:number):void;
  layerTime(id:number,index:number):void; removeLayer(id:number):void;
  annotate(marks:Array<{points:[number,number][];polygon?:boolean;text?:string;color?:number}>):void;
  dispose():void;
}
