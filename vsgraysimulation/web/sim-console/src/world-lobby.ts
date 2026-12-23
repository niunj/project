import {listingDialog} from './listing';
import {BrowserSession,element} from './client';
import {watchMonitor,type Snapshot} from './monitor';
import {stateLabels,runUrl} from './run-data';
import './world-lobby.css';
import {coordination,type SharedWorld,type Scheduler} from './lobby-coordination';

type Weather={temperature_k:number;wind_speed_mps:number;rain_mm_h?:number;snow_water_mm_h?:number;preset?:string};
type World=SharedWorld & {scenario_id:string;name:string;state:string;publisher?:string;can_manage?:boolean;restricted?:boolean;listing_revision?:number;layout_revision?:number;environment?:{weather:{initial:Weather}};
  role?:'owner'|'pilot'|'operator'|'observer'|'available';sample?:Weather;members?:number;run_id?:string;
  generation_id?:string;tick?:string;platform_name?:string;seconds?:number;equipment?:number;platforms?:number};
type Host={resources?:Scheduler;session:BrowserSession;online:boolean;worlds:World[]};
const roles={owner:'主控席',pilot:'操纵席',operator:'装备席',observer:'观察席',available:'可加入'};
const labels:Record<string,string>={...stateLabels,restricted:'仅管理',idle:'未启动',queued:'排队中'};

export function worldLobby(primary:BrowserSession){
  const hosts=new Map<string,Host>(), cards=element('worlds'),message=element('lobby-message');
  const pending=new Set<string>();
  const board=coordination();
  let selected='';
  const text=(tag:string,value:string)=>{const e=document.createElement(tag);e.textContent=value;return e;};
  function render(){
    const current=[...hosts.values()];
    const rows=current.flatMap(h=>h.worlds.map(w=>({h,w})));
    element('lobby').hidden=!rows.length&&current.length<2;
    element('fleet-status').textContent=current.filter(h=>h.online).length+'/'+current.length+' 节点在线　·　已加入 '+
      rows.filter(({h,w})=>h.online&&w.run_id).length+' 个世界';
    const focus=rows.find(({h,w})=>h.online&&w.run_id&&selected===h.session.node+'/'+w.scenario_id);
    if(focus&&focus.h.resources)board.show(focus.h.session,focus.w,focus.h.resources);
    else board.hide();
    const signature=JSON.stringify([selected,current.map(h=>[h.session.node,h.online,h.worlds.map(w=>
      [w.scenario_id,w.name,w.listing_revision,w.state,w.generation_id,w.role,w.platform_name,w.members,w.platforms,w.equipment,w.sample,
       w.roster?.people.filter(p=>p.online).length,w.roster?.people.filter(p=>p.request).length,w.roster?.successor])])]);
    if(cards.dataset.key!==signature){
      cards.dataset.key=signature;
      cards.replaceChildren();
      for(const [node,h] of hosts){
        if(!h.online){
          const card=document.createElement('article');
          card.append(text('small',node),text('h3','正在重连'),text('p','保留原节点，暂停操作'));
          cards.append(card);continue;
        }
        for(const w of h.worlds){
          const key=node+'/'+w.scenario_id, card=document.createElement('article');
          const air=w.sample||w.environment?.weather.initial;
          card.dataset.scenario=w.scenario_id;card.dataset.node=node;
          const rain=(air?.rain_mm_h||0)>0||air?.preset==='rain';
          card.className=rain||air?.snow_water_mm_h?'rain':'clear';
          const top=text('div',node+'　/　'+(w.run_id||(w.publisher!==undefined?'发布版 r'+w.layout_revision:w.scenario_id)));
          top.className='host';
          top.append(text('strong',labels[w.state]||w.state));
          const name=text('h3',w.name);
          const weather=text('p',!air?'沿用场景初始环境':(air.temperature_k-273.15).toFixed(1)+' °C　'+air.wind_speed_mps.toFixed(1)+' m/s'+
            (air.snow_water_mm_h?'　雪水当量 '+air.snow_water_mm_h.toFixed(1)+' mm/h':air.rain_mm_h?'　降雨 '+air.rain_mm_h.toFixed(1)+' mm/h':'')+(w.sample?'':'　初始环境'));
          const detail=text('div',w.role?roles[w.role]+(w.platform_name?' · '+w.platform_name:'')+'　'+w.members+' 个成员'+
            (w.platforms?'　'+w.platforms+' 平台 / '+w.equipment+' 装备':''):'首位启动者担任主控');
          if(w.roster){
            const count=w.roster.people.filter(p=>p.online).length;
            detail.append('　'+count+' 在线');
            if(w.roster.successor===h.session.account&&w.roster.successor)detail.append('　待接任主控');
            else if(w.role==='owner'&&w.roster.people.some(p=>p.request))detail.append('　有席位申请');
          }
          const clock=text('time','');card.append(top,name);
          if(w.publisher!==undefined)card.append(text('small','发布者　'+(w.publisher||'本机')));
          card.append(weather,detail,clock);
          const actions=document.createElement('footer');
          const button=(title:string,path:string,body:object)=>{
            const b=document.createElement('button');b.textContent=title;b.disabled=pending.has(key);
            b.onclick=async()=>{
              if(pending.has(key))return;
              pending.add(key);b.disabled=true;
              try{
                await h.session.call(path,'POST',body);
                message.textContent=w.name+(w.run_id?' · 已退出协作':' · 已提交，等待世界状态同步');
              }catch(e){message.textContent=String(e);}
              finally{pending.delete(key);b.disabled=false;}
            };
            actions.append(b);
          };
          if(!w.run_id){
            if(!w.restricted)button(w.state==='idle'?'启动共享世界':'加入观察席','/lobby/'+w.scenario_id+'/join',{});
          }
          else{
            const expand=document.createElement('button');
            expand.textContent=selected===key?'收起':w.role==='owner'?'席位与计算':'席位管理';
            expand.dataset.board=key;expand.setAttribute('aria-expanded',String(selected===key));
            expand.onclick=()=>{selected=selected===key?'':key;render();};
            actions.append(expand);
            for(const [label,path] of [['主控','/simulation'],['显控','/display'],['任务','/manager']]){
              if(path==='/manager'&&w.role!=='owner')continue;
              const a=document.createElement('a');
              a.textContent=(path==='/display'&&w.role==='operator'?'装备显控':label)+' ↗';
              a.href=runUrl(path,w.run_id,node);a.target='_blank';a.rel='opener';actions.append(a);
            }
            if(w.role!=='owner')button('退出','/runs/'+w.run_id+'/leave',{expected_generation_id:w.generation_id});
          }
          if(w.can_manage)for(const offline of [false,true]){
            const b=text('button',offline?'下线':'改名') as HTMLButtonElement;
            b.disabled=pending.has(key);
            b.onclick=async()=>{
              const name=offline?await listingDialog('下线「'+w.name+'」','关闭大厅入口，保留正在运行的仿真和原发布版。','确认下线'):
                await listingDialog('修改大厅名称','仅调整大厅显示名称。','保存',w.name);
              if(name===undefined||pending.has(key))return;
              pending.add(key);b.disabled=true;
              try{
                await h.session.call('/lobby/'+w.scenario_id+(offline?'/offline':'/rename'),'POST',
                  {expected_revision:w.listing_revision,...(offline?{}:{name})});
                message.textContent=offline?w.name+' 已下线':'已改名为 '+name;
              }catch(e){message.textContent=String(e);}
              finally{pending.delete(key);b.disabled=false;delete cards.dataset.key;render();}
            };
            actions.append(b);
          }
          card.append(actions);cards.append(card);
        }
      }
    }
    const online=rows.filter(r=>r.h.online);
    cards.querySelectorAll('time').forEach((t,i)=>{
      const w=online[i].w;t.textContent=w.seconds===undefined?'等待启动':'仿真 '+w.seconds.toFixed(2)+' s';
    });
  }
  function receive(node:string,h:Host,data:Snapshot){
    if(data.account!==primary.account || h.session.node!==node || data.scheduler.node!==node)return;
    h.online=true;h.resources=data.scheduler;
    h.worlds=(data as Snapshot&{scenarios?:World[]}).scenarios||[];
    render();
  }
  return {
    online(ok:boolean){
      const h=hosts.get(primary.node);
      if(h&&!ok){h.online=false;render();}
    },
    frame(data:Snapshot){
      if(!hosts.size){
        for(const node of primary.nodes){
          const session=node===primary.node?primary:new BrowserSession(node,true);
          const h:Host={session,online:false,worlds:[]};hosts.set(node,h);
          if(session!==primary)watchMonitor(session,d=>receive(node,h,d),ok=>{
            if(!ok){h.online=false;render();}
          },true,true);
        }
      }
      const home=hosts.get(primary.node);
      if(home)receive(primary.node,home,data);
    }
  };
}
