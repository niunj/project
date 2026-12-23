// AVC Annex B. Each packet contains SPS/PPS and an IDR, allowing older frames
// to be discarded before decode. At most one promise is outstanding per view.
export const viewportCodec = 'avc1.64002A';
const config: VideoDecoderConfig = {codec:viewportCodec, optimizeForLatency:true};
let support: Promise<boolean> | undefined;
export function supportsViewportVideo() {
  if (!globalThis.isSecureContext || typeof VideoDecoder === 'undefined') return Promise.resolve(false);
  return support ??= VideoDecoder.isConfigSupported(config).then(r=>!!r.supported).catch(()=>false);
}

export class ViewportVideo {
  private decoder: VideoDecoder;
  private timestamp=0;
  private pending?: {resolve:(frame:VideoFrame)=>void; reject:(error:Error)=>void; timer:number};

  constructor(signal:AbortSignal) {
    this.decoder=new VideoDecoder({
      output:frame=>{
        const waiting=this.pending;
        if (!waiting) {frame.close();return;}
        this.pending=undefined;
        clearTimeout(waiting.timer);
        waiting.resolve(frame);
      },
      error:error=>this.dispose(error)
    });
    this.decoder.configure(config);
    signal.addEventListener('abort',()=>this.dispose(new DOMException('Closed','AbortError')),{once:true});
    if(signal.aborted)this.dispose(new DOMException('Closed','AbortError'));
  }

  private dispose(error:Error) {
    const waiting=this.pending;
    this.pending=undefined;
    if(waiting){clearTimeout(waiting.timer);waiting.reject(error);}
    if(this.decoder.state!=='closed')this.decoder.close();
  }

  decode(data:ArrayBuffer|Uint8Array<ArrayBuffer>):Promise<VideoFrame> {
    if(this.pending || this.decoder.state!=='configured')throw new Error('视频解码器不可用');
    return new Promise((resolve,reject)=>{
      const timer=window.setTimeout(()=>this.dispose(new Error('视频解码超时')),2000);
      this.pending={resolve,reject,timer};
      try {
        // Each access unit owns its buffer. No other frames or pick metadata
        // reference it once the transport has parsed the headers.
        const buffer=data instanceof ArrayBuffer?data:data.buffer;
        const init:EncodedVideoChunkInit & {transfer:ArrayBuffer[]}={type:'key',timestamp:++this.timestamp*33333,data,transfer:[buffer]};
        this.decoder.decode(new EncodedVideoChunk(init));
      } catch(error) {this.dispose(error as Error);}
    });
  }
}

// Network reads can split a record anywhere or contain multiple records.
// Lengths are in network order. Do not rely on HTTP chunk boundaries.
export async function* viewportPackets(response:Response) {
  if(response.headers.get('Content-Type')!=='application/vnd.voxel.avc-stream') {
    yield response;
    return;
  }
  if(!response.body)throw new Error('视口视频流为空');
  const reader=response.body.getReader();
  const decoder=new TextDecoder();
  let part:Uint8Array=new Uint8Array();
  async function exact(length:number,allowEnd=false) {
    const data=new Uint8Array(length);
    let pos=0;
    while(pos<length) {
      if(!part.length) {
        const next=await reader.read();
        if(next.done) {
          if(!pos&&allowEnd)return null;
          throw new Error('视频帧不完整');
        }
        part=next.value;
      }
      const n=Math.min(length-pos,part.length);
      data.set(part.subarray(0,n),pos);
      part=part.subarray(n);
      pos+=n;
    }
    return data;
  }
  try {
    for(;;) {
      const prefix=await exact(8,true);
      if(!prefix)return;
      const size=new DataView(prefix.buffer);
      const metaSize=size.getUint32(0),bodySize=size.getUint32(4);
      if(!metaSize||metaSize>65536||!bodySize||bodySize>4194304)throw new Error('视频帧长度无效');
      const headers=JSON.parse(decoder.decode((await exact(metaSize))!));
      yield new Response((await exact(bodySize))!,{headers});
    }
  } finally {
    await reader.cancel().catch(()=>{});
    reader.releaseLock();
  }
}
