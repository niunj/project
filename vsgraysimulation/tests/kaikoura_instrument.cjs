// One live platform viewport, one instrument popup at a time.
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const [origin,run]=process.argv.slice(2);
(async()=>{
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN,headless:true,args:['--disable-background-timer-throttling','--disable-renderer-backgrounding','--disable-backgrounding-occluded-windows','--disable-dev-shm-usage']});
  const errors=[];
  try{
    const page=await browser.newPage({viewport:{width:1440,height:960}});
    const context=page.context();
    context.setDefaultTimeout(25000);
    const childIds=new Map();
    context.on('response',async response=>{
      const r=response.request();
      if(!r.url().endsWith('/sessions')||r.method()!=='POST'||!r.postDataJSON().instrument)return;
      if(!response.ok()){errors.push(await response.text());return;}
      childIds.set(r.postDataJSON().instrument.equipment_id,(await response.json()).client_id);
    });
    context.on('request',r=>{
      if(r.method()!=='POST'||r.frame().page()===page)return;
      if(r.url().endsWith('/views')||(r.url().endsWith('/leases')&&r.postDataJSON().kind==='world'))
        errors.push('instrument acquired 3D resources');
    });
    context.on('page',p=>p.on('pageerror',e=>errors.push(e.message)));
    await page.addInitScript(key=>{
      sessionStorage.setItem('vsim.account',key);
      window.framesSeen=0;
      document.addEventListener('viewport-presented',()=>window.framesSeen++,true);
    },process.env.BRIDGE_KEY);
    await page.goto(origin+'/display?run='+run);
    await page.selectOption('#display-platform','1');
    console.log("Platform selected, opening instruments during 3D startup");
    for(const id of [2,1]){
      await page.selectOption('#display-equipment',String(id));
      const [child]=await Promise.all([page.waitForEvent('popup'),page.click('#enlarge')]);
      try{
        await child.waitForFunction(()=>document.querySelector('#product')?.dataset.tick);
        const pin=childIds.get(id);
        assert(pin);
        assert.equal(await child.isVisible('#earth'),false);
        assert.equal(await child.isVisible('#station-platform'),false);
        assert.equal(await child.isVisible('#display-equipment'),false);
        const access=async (path,data)=>context.request.fetch(origin+'/api/v1'+path,{
          method:data?'POST':'GET',headers:{'X-Client-Id':pin},data});
        const path='/runs/'+run;
        const state=await (await access(path)).json();
        assert.equal(state.equipment.length,1);
        assert.equal(state.equipment[0].id,id);
        assert.equal(state.equipment[0].can_operate,id===1);
        assert(!state.prescribed_controls&&!state.platforms[0].position);
        const stamp={expected_generation_id:state.generation_id};
        for(const [suffix,data] of [['/leases',{kind:'platform_control',platform_id:1}],
            ['/leases',{kind:'world'}],['/leases',{kind:'equipment_data',equipment_id:id===1?2:1}],
            ['/platforms/1/commands',{command_id:'set_drive'}],['/commands',{command:'pause'}],
            ['/equipment/'+(id===1?2:1)+'/commands',{command_id:'set_receiver'}]])
          assert.equal((await access(path+suffix,{...stamp,...data})).status(),403,suffix);
        console.log('Pinned instrument',id,await child.innerText('#instrument-host'),await child.innerText('#readings'));
        if(id===2){
          assert.equal(await child.isVisible('[data-mode=standby]'),false);
          assert.equal((await access(path+'/leases',{...stamp,kind:'equipment_control',equipment_id:id})).status(),403);
        }else{
          await child.click('#receiver-open');
          await child.selectOption('.station-editor [name=scan]','echo_range');
          await child.click('.station-editor button.primary');
          await child.waitForFunction(()=>document.querySelector('#readings').textContent.includes('固定波束'));
          console.log('Confirmed measured output',await child.innerText('#readings'));
          for(const [mode,actual] of [['standby','standby'],['single','held'],['continuous','continuous']]){
            await child.click('[data-mode='+mode+']');
            await child.waitForFunction(m=>document.querySelector('#acquisition').dataset.actual===m,actual);
            if(mode==='standby')await child.waitForFunction(()=>document.querySelector('#product').hidden);
            else await child.waitForFunction(()=>document.querySelector('#product').dataset.tick);
            console.log('Instrument mode',mode,actual,await child.innerText('#product-status'));
            if(mode==='single'){
              const t=await child.getAttribute('#product','data-sample-time');
              await child.waitForTimeout(550);
              assert.equal(await child.getAttribute('#product','data-sample-time'),t);
            }
          }
        }
        await page.click('#station-device');
        assert.equal(context.pages().length,2);
        assert.equal(await page.inputValue('#display-platform'),'1');
      }catch(e){console.error(errors,await child.innerText('body'));throw e;}
      finally{await child.close();}
    }
    await page.bringToFront();
    const before=await page.evaluate(()=>window.framesSeen);
    try{await page.waitForFunction(n=>window.framesSeen>n,before,{timeout:85000});}
    catch(e){console.error(errors,await page.innerText('body'));throw e;}
    assert.equal(await page.getAttribute('#earth','data-renderer'),'native_voxel');
    assert.equal(await page.isVisible('#earth'),true);
    assert.deepEqual(errors,[]);
    console.log('Independent instruments passed; pilot still presenting 3D');
  }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
