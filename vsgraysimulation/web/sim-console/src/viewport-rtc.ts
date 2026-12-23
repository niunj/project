// Each reliable ordered message carries up to 16 KiB of one IDR record.
// Complete the stamp and pixels together. While decoding, retain at most one
// newer frame. In particular, do not mix a pick token with a different pose.
import type {Api} from './earth-view';

export async function* rtcFrames(api:Api,id:string,signal:AbortSignal,link:{channel?:RTCDataChannel; newestReceived?:number}) {
  const peer=new RTCPeerConnection();
  const dc=peer.createDataChannel('viewport-avc-v1',{ordered:true});
  dc.binaryType='arraybuffer';
  let wake:(()=>void)|undefined;
  let failure:Error|undefined;
  let latest:{headers:Headers; avc:Uint8Array<ArrayBuffer>}|undefined;
  let record:Uint8Array<ArrayBuffer>|undefined,offset=0;
  const path='/views/'+id+'/rtc';
  const fail=(message:string)=>{failure??=new Error(message);wake?.();};
  const abort=()=>{fail('视口已关闭');peer.close();};
  signal.addEventListener('abort',abort,{once:true});
  dc.onclose=()=>fail('WebRTC 通道关闭');
  dc.onerror=()=>fail('WebRTC 通道异常');
  peer.onconnectionstatechange=()=>{
    if(peer.connectionState==='failed')fail('WebRTC 连接失败，请检查网络和中继配置');
  };
  // Static scenes can remain unchanged longer than the viewport lease.
  let checking=false;
  const keepalive=window.setInterval(async()=>{
    if(checking||dc.readyState!=='open')return;
    checking=true;
    try{ if((await api<{failed?:boolean}>(path)).failed)fail('视口服务已关闭'); }
    catch{fail('视口租约已过期');}
    finally{checking=false;}
  },5000);
  const timer=window.setTimeout(()=>fail('WebRTC 建链超时'),25000);
  dc.onopen=()=>{clearTimeout(timer);link.channel=dc;};
  dc.onmessage=event=>{
    try {
      const part=new Uint8Array(event.data);
      if(!record) {
        const size=new DataView(part.buffer);
        const h=size.getUint32(0),n=size.getUint32(4);
        if(!h||h>65536||!n||n>4194304)throw Error();
        record=new Uint8Array(8+h+n);
        offset=0;
      }
      record.set(part,offset);
      offset+=part.length;
      if(offset!==record.length)return;
      const end=8+new DataView(record.buffer).getUint32(0);
      const headers=JSON.parse(new TextDecoder().decode(record.subarray(8,end)));
      latest={headers:new Headers(headers),avc:record.subarray(end)};
      const rev=latest.headers.get('X-Camera-Revision');
      if(rev!==null&&Number.isSafeInteger(Number(rev)))link.newestReceived=Number(rev);
      record=undefined;
      wake?.();
    } catch {fail('WebRTC 帧格式错误');}
  };
  try {
    await peer.setLocalDescription(await peer.createOffer());
    const deadline=performance.now()+12000;
    while(peer.iceGatheringState!=='complete'&&!failure&&performance.now()<deadline)
      await new Promise(resolve=>setTimeout(resolve,25));
    if(failure)throw failure;
    if(!peer.localDescription)throw Error('无法建立视口连接');
    type Answer=RTCSessionDescriptionInit & {pending?:boolean;failed?:boolean};
    let answer=await api<Answer>(path,'POST',peer.localDescription.toJSON());
    while(answer.pending&&!failure&&performance.now()<deadline){
      await new Promise(resolve=>setTimeout(resolve,60));
      if(!signal.aborted)answer=await api<Answer>(path);
    }
    if(failure)throw failure;
    if(answer.failed||answer.type!=='answer')throw Error('WebRTC 协商失败');
    await peer.setRemoteDescription(answer);
    while(!failure) {
      if(!latest)await new Promise<void>(resolve=>{wake=resolve;});
      wake=undefined;
      if(latest){const next=latest;latest=undefined;yield next;}
    }
    throw failure;
  } finally {
    clearInterval(keepalive);
    clearTimeout(timer);
    signal.removeEventListener('abort',abort);
    if(link.channel===dc)link.channel=undefined;
    dc.onmessage=null;
    peer.close();
  }
}
