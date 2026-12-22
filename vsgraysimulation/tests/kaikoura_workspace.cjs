const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const path=require('node:path');
(async()=>{
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN,headless:true});
  const base=process.argv[2],output=process.argv[3],errors=[];
  let polls=0,feeds=0;
  try{
    async function login(token,route){
      const p=await browser.newPage({viewport:{width:1440,height:960}});
      p.setDefaultTimeout(18000);
      p.on('pageerror',e=>errors.push(e.message));
      p.on('request',req=>{
        if(req.url().endsWith('/monitor'))polls++;
        if(req.url().includes('/monitor/stream'))feeds++;
      });
      await p.goto(base+route);
      await p.fill('#account-key',token);
      await p.click('dialog button');
      await p.waitForSelector('#connection[data-online=true]');
      return p;
    }
    const home=await login(process.env.TEST_ONE,'/');
    const other=await login(process.env.TEST_TWO,'/workspace');
    await home.waitForFunction(()=>document.querySelector('#version').options.length===2);
    await other.waitForFunction(()=>document.querySelector('#version').options.length===1);
    assert.match(await home.getAttribute('#edit','href'),/project=kaikoura/);
    await home.selectOption('#version',{index:1});
    await home.click('#start');
    await home.waitForSelector('.instance');
    const link=await home.getAttribute('.instance a','href');
    const manager=await login(process.env.TEST_ONE,link);
    await manager.waitForSelector('[data-op=step]:enabled');
    await manager.waitForSelector('#tasks tr');
    assert.equal(await manager.locator('#equipment-task option').count(),3);
    await manager.click('[data-op=step]');
    await home.waitForFunction(()=>document.querySelector('.instance time')?.textContent==='0.02 s');
    await manager.waitForSelector('[data-op=step]:enabled');
    await manager.fill('#task-search','flight0-ir');
    assert.equal(await manager.locator('#tasks tr').count(),1);
    await manager.locator('#tasks tr').click();
    assert.match(await manager.innerText('#inspection'),/依赖/);
    assert.equal(await manager.inputValue('#equipment-task'),'2');
    assert.equal(await other.locator('.instance').count(),0);
    await home.screenshot({path:path.join(output,'workspace.png'),fullPage:true});
    await manager.screenshot({path:path.join(output,'tasks.png'),fullPage:true});
    const previous=feeds;
    // Terminate this page's own server session, verify client re-authentication
    // and re-establishment of its stream without reloading the document.
    const req=manager.waitForRequest(r=>r.url().endsWith('/monitor/stream'),{timeout:25000});
    const next=await req;
    const id=(await next.allHeaders())['x-client-id'];
    const deleted=await manager.request.delete(base+'/api/v1/sessions/'+id,{headers:{'X-Client-Id':id}});
    assert.equal(deleted.status(),204);
    await manager.waitForRequest(async r=>r.url().endsWith('/monitor/stream')&&(await r.allHeaders())['x-client-id']!==id);
    await manager.waitForSelector('#connection[data-online=true]');
    await manager.click('[data-op=step]');
    await home.waitForFunction(()=>document.querySelector('.instance time')?.textContent==='0.04 s');
    assert.ok(feeds>previous);
    const latencies=[],phases=[],stages=[];
    let sent,accepted;
    manager.on('request',r=>{if(r.url().endsWith('/commands'))sent=Date.now();});
    manager.on('response',r=>{if(r.url().endsWith('/commands'))accepted=Date.now();});
    for(let n=3;n<=10;n++){
      await manager.waitForSelector('[data-op=step]:enabled');
      const begun=Date.now();
      await manager.click('[data-op=step]');
      await home.waitForFunction(expected=>document.querySelector('.instance time')?.textContent===expected,(n*.02).toFixed(2)+' s');
      const seen=Date.now();
      latencies.push(seen-begun);
      phases.push([sent-begun,accepted-sent,seen-accepted]);
      const d=await home.locator('.instance time').evaluate(t=>({...t.dataset}));
      assert.ok(d.stepMs && d.writeMs && d.serverMs);
      stages.push({step_ms:Number(d.stepMs),write_ms:Number(d.writeMs),
        accepted_to_server_ms:Number(d.serverMs)-accepted,server_to_dom_ms:Number(d.arrivalMs)-Number(d.serverMs),
        dom_to_test_ms:seen-Number(d.arrivalMs)});
      await manager.waitForSelector('#runs button:enabled');
    }
    console.log('Step click to second page (ms)',JSON.stringify(latencies));
    console.log('Click to command, HTTP acceptance, second page observation (ms)',JSON.stringify(phases));
    require('node:fs').writeFileSync(path.join(output,'times.json'),JSON.stringify({latencies,phases,feeds,polls,stages}));
    assert.equal(polls,0);
    assert.equal(await other.locator('.instance').count(),0);
    assert.deepEqual(errors,[]);
    console.log('Workspace launch, step synchronization, two accounts, stream rotation and session recovery passed', {feeds,polls});
  }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
