import type {Api} from './earth-view';
import type {Project} from './design-panel';

export function listingDialog(title:string,detail:string,action:string,initial?:string){
  return new Promise<string|undefined>(resolve=>{
    const modal=document.createElement('dialog');
    modal.className='account-login listing-editor';
    const form=document.createElement('form'), heading=document.createElement('strong');
    heading.textContent=title;
    const note=document.createElement('label');
    note.textContent=detail;
    form.append(heading,note);
    const name=document.createElement('input');
    if(initial!==undefined){
      name.setAttribute('aria-label','场景名称');
      name.required=true;name.maxLength=64;name.value=initial;
      name.oninput=()=>name.setCustomValidity('');
      form.append(name);
    }
    const cancel=document.createElement('button'), submit=document.createElement('button');
    cancel.type='button';cancel.textContent='取消';cancel.onclick=()=>modal.close();
    submit.type='submit';submit.textContent=action;
    const buttons=document.createElement('div');
    buttons.append(cancel,submit);form.append(buttons);modal.append(form);
    form.onsubmit=e=>{
      e.preventDefault();
      if(initial!==undefined&&!name.value.trim()){
        name.setCustomValidity('请输入场景名称');name.reportValidity();return;
      }
      modal.close('submit');
    };
    modal.onclose=()=>{modal.remove();resolve(modal.returnValue==='submit'?name.value.trim():undefined);};
    document.body.append(modal);modal.showModal();
    if(initial!==undefined)name.select();
  });
}

export async function listPublication(api:Api,project:Project,snapshot:string,revision:string){
  const name=await listingDialog('上线到仿真大厅',revision+' · 当前节点用户可见并可加入，仿真不会自动启动。','确认上线',project.name);
  if(!name)return;
  const entry=await api<{name:string;host_node:string}>('/lobby','POST',{
    project_id:project.project_id,published_revision_id:project.published_revision_id,layout_snapshot_id:snapshot,name
  });
  return '已上线至 '+entry.host_node+' · '+entry.name+'，可在大厅改名或下线。';
}
