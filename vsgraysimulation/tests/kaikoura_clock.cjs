const {chromium}=require('playwright'),assert=require('node:assert/strict'),fs=require('node:fs'),crypto=require('node:crypto');
const {URL_ROOT:url,RUN:run,OWNER,PILOT,OUT,CLIENT,SECOND,LEASE,DEVICE}=process.env;
const sleep=t=>new Promise(r=>setTimeout(r,t));
async function api(extra='',second=false){
 const r=await fetch(url+'/api/v1/runs/'+run+extra,{headers:{'X-Client-Id':second?SECOND:CLIENT,...(extra?{'X-Lease-Id':LEASE}:{})}});
 if(!r.ok){if(r.status===404&&extra)return null;throw Error(await r.text())}return r.json();
}
(async()=>{
 const browser=await chromium.launch({executablePath:process.env.CHROME_BIN||'/usr/bin/google-chrome',headless:true,args:['--disable-dev-shm-usage']});
 const errors=[];
 async function login(path,key){
  const page=await browser.newPage({viewport:{width:1440,height:920}});
  page.setDefaultTimeout(55000);
  page.on('pageerror',e=>errors.push(e.message));
  await page.goto(url+'/'+path);await page.fill('#account-key',key);await page.click('dialog button');
  return page;
 }
 let p,d;
 try{
  p=await login('simulation?run='+run+'&node=air',OWNER);
  await p.waitForSelector('#earth[data-renderer="native_voxel"]');
  console.log('native ready');
  d=await login('display?run='+run+'&equipment='+DEVICE,PILOT);
  await p.click('[data-clock=play]');
  let last=0;
  const data=[];
  const cases=[['clear',25,null],['clear',25,'12:00:00'],['rain',10,'18:00:00'],['snow',-6,'23:59:59'],['clear',-6,'00:00:00'],['clear',25,'06:00:00']];
  for(const [idx,[preset,temp,utc]] of cases.entries()){
   if(idx){
    const before=await api();assert.equal(before.state,'running');
    if(idx>1){
      await p.selectOption('#weather-preset',preset);
      await p.fill('#air-temp',String(temp));await p.fill('#weather-duration','1');
    }
    const fields=utc.split(':').map(n=>String(Number(n)));
    await p.selectOption('#utc-time',fields[0]);
    await p.selectOption('#utc-minute',fields[1]);
    await p.selectOption('#utc-second',fields[2]);
    await p.click('#apply-weather');
    await p.waitForFunction(expected=>document.querySelector('#weather-sample').dataset.revision===String(expected),idx);
   }
   let deadline=Date.now()+32000,first,state,frame,intermediate=false,at;
   while(Date.now()<deadline){
    state=await api();
    const w=state.world_weather;
    if(state.state==='fault')throw Error(JSON.stringify(state.error));
    if(state.state==='running'&&w.revision===String(idx)){
      if(w.remaining_s>0)intermediate=true;
      if(w.remaining_s===0&&w.preset===preset) {
        if(!first){first=state.tick;at=state.sim_time;}
        const pr=await api('/equipment/'+DEVICE+'/preview',true);
        if(pr&&pr.sim_time_s>=at+.4&&pr.sim_time_s>last){frame=pr;break;}
      }
    }
    await sleep(85);
   }
   if(!frame)throw Error('Missing fresh sample '+JSON.stringify([state.state,state.tick,state.world_weather,state.equipment[0].frames]));
   last=frame.sim_time_s;
   await d.waitForFunction(t=>Number(document.querySelector('#product').dataset.sampleTime)>=t,last);
   await p.waitForFunction(t=>Number(document.querySelector('#earth').dataset.tick)>=t,first);
   const b=await api('',true);
   assert.equal(b.world_weather.revision,String(idx));assert.equal(b.world_weather.preset,preset);
   assert.equal(b.generation_id,state.generation_id);assert.equal(frame.generation_id,state.generation_id);
   assert.equal(frame.kind,'infrared');assert.equal(frame.content_revision,state.clock.content_revision);
   assert.equal(frame.platform_id,state.platforms[0].platform_id);assert.equal(frame.equipment_id,Number(DEVICE));
   assert(Math.abs(state.world_weather.temperature_k-273.15-temp)<.02);
   const bytes=Buffer.from(frame.image.pixels_base64,'base64');
   const w=state.world_weather;
   const task=state.tasks.find(t=>t.type==='infrared');
   assert.equal(task.backend,'Vulkan GPU');
   assert.equal(frame.measurement_model,'vulkan_spectral');
   if(utc){
    const [h,m,s]=utc.split(':').map(Number),elapsed=(w.utc_seconds-h*3600-m*60-s+86400)%86400;
    assert(elapsed<12,JSON.stringify(w));
   }
   assert.equal(b.world_weather.utc_origin.hours_utc,w.utc_origin.hours_utc);
   const row={idx,requested:utc,observed:w.utc_seconds,date:w.utc_date,backend:task.backend,saturation:bytes.filter(v=>v===255||v===0).length/bytes.length,preset,temp,intermediate,first,tick:state.tick,time:state.sim_time,viewTick:await p.getAttribute('#earth','data-tick'),display:await d.innerText('#product-status'),rain:w.rain_mm_h,snow:w.snow_water_mm_h,wet:w.surface_wetness,cover:w.snow_cover,utc:w.utc_origin,position:state.platforms[0].position,speed:state.platforms[0].speed,frame:frame.frame_id,sample:last,model:frame.measurement_model,width:frame.image.width,height:frame.image.height,mean:bytes.reduce((a,v)=>a+v,0)/bytes.length,levels:new Set(bytes).size,digest:crypto.createHash('sha256').update(bytes).digest('hex').slice(0,12)};
   data.push(row);console.log('phase',JSON.stringify(row));fs.writeFileSync(OUT+'/results.json',JSON.stringify(data,null,2));
   assert(row.levels>10&&row.saturation<.25,JSON.stringify(row));
   if(idx!==1&&idx!==3)continue;
   await p.screenshot({path:OUT+'/'+idx+'-director.png'});
   await d.screenshot({path:OUT+'/'+idx+'-mwir.png'});
  }
  assert.deepEqual(errors,[]);
  assert(data.every((row,i)=>!i||(row.tick>data[i-1].tick&&row.sample>data[i-1].sample)));
  assert.notDeepEqual(data[2].date,data[3].date);
  if(!process.env.HOLD)assert.notDeepEqual(data[0].position,data.at(-1).position);
 }catch(e){if(p)console.error('director', (await p.locator('body').innerText()).slice(0,750));if(d)console.error('pilot', (await d.locator('body').innerText()).slice(0,470));throw e}
 finally{await browser.close()}
})().catch(e=>{console.error(e);process.exitCode=1});
