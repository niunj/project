const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const {spawn}=require('node:child_process');
const path=require('node:path');
const {VSGRAYSIM_SERVICE_URL:url,VSGRAYSIM_ACCESS_TOKEN:host,DIRECTOR_VIEWER:reader,
       DIRECTOR_RUN:run,DIRECTOR_OUT:out,DIRECTOR_QT:exe}=process.env;
(async()=>{
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN||'/usr/bin/google-chrome',headless:true});
  const errors=[];
  async function connect(token){
    const p=await browser.newPage({viewport:{width:1550,height:970}});
    p.on('pageerror',err=>errors.push(err.message));
    p.on('response',r=>{if(r.status()>=400&&r.status()!==401)console.log(r.status(),r.request().method(),new URL(r.url()).pathname);});
    p.setDefaultTimeout(55000);
    await p.goto(url+'/simulation?run='+run+'&node=air');
    await p.fill('#account-key',token);await p.click('dialog button');
    await p.waitForSelector('#earth[data-renderer="native_voxel"]');
    await p.waitForFunction(()=>document.querySelector('#director-resources').textContent.includes('air'));
    return p;
  }
  const sample=(page,revision)=>page.waitForFunction(rev=>document.querySelector('#weather-sample').dataset.revision===rev,revision);
  const screenshot=(page,name)=>page.screenshot({path:path.join(out,name+'.png')});
  const aligned=page=>page.waitForFunction(()=>document.querySelector('#earth').dataset.tick===document.querySelector('#run-status').dataset.tick&&
    document.querySelector('#earth').dataset.snapshotRevision===document.querySelector('#run-status').dataset.revision);
  let qt,guest,owner;
  try{
    guest=await connect(reader);
    assert.equal(await guest.isVisible('#playback'),false);
    assert.equal(await guest.isVisible('#weather-edit'),false);
    assert.equal(await guest.isVisible('#compute-open'),false);
    await sample(guest,'3');
    if(process.env.DIRECTOR_PROFILE)await guest.evaluate(()=>{
      const canvas=document.querySelector('#earth');
      window.samples=[];
      new MutationObserver(()=>window.samples.push([Date.now(),canvas.dataset.tick])).observe(canvas,
        {attributes:true,attributeFilter:['data-tick']});
    });
    console.log('Browser observer joined');
    qt=spawn(exe,[],{stdio:'inherit'});
    const exit=await new Promise(resolve=>qt.once('exit',resolve));
    if(process.env.DIRECTOR_PROFILE)require('node:fs').writeFileSync(path.join(out,'bs-ticks.json'),
      JSON.stringify(await guest.evaluate(()=>window.samples)));
    assert.equal(exit,0);
    await sample(guest,'4');await aligned(guest);
    assert.match(await guest.innerText('#weather-sample'),/中雪.*-6.5/);
    await screenshot(guest,'bs-observer');
    owner=await connect(host);
    await sample(owner,'4');await aligned(owner);
    async function rendering(token){
      const session=await (await fetch(url+'/api/v1/sessions',{method:'POST',headers:{Authorization:'Bearer '+token,'Content-Type':'application/json'},body:'{"client_kind":"browser"}'})).json();
      const tasks=await (await fetch(url+'/api/v1/scheduler',{headers:{'X-Client-Id':session.client_id}})).json();
      return tasks.renderers.filter(r=>!r.parked&&r.gpu_owner).map(r=>r.gpu_owner);
    }
    const [a,b]=await Promise.all([rendering(host),rendering(reader)]);
    assert.equal(a.length,1);assert.equal(b.length,1);
    assert(a.every(r=>r.pid===b[0].pid&&r.slot!==b[0].slot));
    console.log('Shared GPU owner',b[0].pid,'independent camera slots',a.map(r=>r.slot),b[0].slot);
    const before=Number(await owner.getAttribute('#run-status','data-tick'));
    const revision=await owner.getAttribute('#earth','data-snapshot-revision');
    await owner.selectOption('#weather-preset','clear');
    await owner.fill('#air-temp','23.5');
    await owner.click('#apply-weather');
    await Promise.all([sample(owner,'5'),sample(guest,'5')]);
    await owner.waitForFunction(old=>document.querySelector('#earth').dataset.snapshotRevision!==old,revision);
    assert.equal(await guest.innerText('#weather-sample'),await owner.innerText('#weather-sample'));
    assert.match(await owner.innerText('#weather-sample'),/晴天.*23.5/);
    assert.equal(Number(await owner.getAttribute('#run-status','data-tick')),before);
    await Promise.all([aligned(owner),aligned(guest)]);
    await screenshot(owner,'bs-clear');
    const firstCamera=Number(await owner.getAttribute('#earth','data-camera-revision'));
    await owner.click('[data-preset=globe]');
    await owner.waitForSelector('[data-preset=globe][aria-pressed=true]');
    await owner.waitForFunction(c=>Number(document.querySelector('#earth').dataset.cameraRevision)>c&&document.querySelector('#earth').dataset.scale==='globe',firstCamera);
    const globeCamera=Number(await owner.getAttribute('#earth','data-camera-revision'));
    await owner.click('[data-preset=tb]');
    await owner.waitForSelector('[data-preset=tb][aria-pressed=true]');
    await owner.waitForFunction(c=>Number(document.querySelector('#earth').dataset.cameraRevision)>c&&document.querySelector('#earth').dataset.scale==='scene',globeCamera);
    await aligned(owner);
    await owner.click('[data-clock=step]');
    await guest.waitForFunction(t=>Number(document.querySelector('#run-status').dataset.tick)===t,before+1);
    await owner.click('[data-clock=play]');
    await guest.waitForFunction(t=>Number(document.querySelector('#run-status').dataset.tick)>t,before+2);
    await owner.selectOption('#weather-preset','heavy_rain');
    await owner.fill('#air-temp','11');
    await owner.fill('#weather-duration','0.5');
    await owner.click('#apply-weather');
    await sample(guest,'6');
    await guest.waitForFunction(()=>document.querySelector('#weather-sample').textContent.includes('11.0')&&
      !document.querySelector('#weather-sample').textContent.includes('剩余'));
    await owner.click('#compute-open');
    await owner.waitForFunction(()=>document.querySelectorAll('#compute-rows [data-kind=equipment]').length===2&&
      [...document.querySelectorAll('#compute-rows [data-kind=equipment]')].every(r=>r.cells[3].textContent!=='—'&&r.cells[4].textContent.includes('份/s')&&parseFloat(r.cells[4].textContent)>0));
    for(const kind of ['world','measurement','render','encoder'])assert(await owner.locator('#compute-rows [data-kind='+kind+']').count());
    assert.equal(await owner.locator('#compute-rows [data-kind=encoder]').count(),2);
    assert.equal(await owner.locator('#compute-rows [data-kind=render]').count(),1);
    if(process.env.DIRECTOR_NODES)for(const node of ['alpha','beta']){
      assert((await owner.innerText('#compute-rows')).includes(node));
    }
    await screenshot(owner,'bs-resources');
    await owner.click('#compute-close');
    await owner.click('[data-clock=pause]');
    for(const p of [owner,guest]){
      await p.waitForSelector('#run-status[data-state=paused]');
      await aligned(p);
    }
    assert.equal(await owner.getAttribute('#run-status','data-tick'),await guest.getAttribute('#run-status','data-tick'));
    assert.match(await guest.innerText('#weather-sample'),/大雨.*11.0/);
    await screenshot(owner,'bs-rain');
    console.log('Browser director + observer PASS', await guest.innerText('#weather-sample'),await owner.innerText('#director-resources'));
    assert.deepEqual(errors,[]);
  }catch(err){
    if(qt&&qt.exitCode===null)qt.kill();
    for(const p of [owner,guest])if(p)await screenshot(p,p===owner?'owner-error':'observer-error');
    console.error(errors);throw err;
  }finally{await browser.close();}
})().catch(err=>{console.error(err);process.exitCode=1;});
