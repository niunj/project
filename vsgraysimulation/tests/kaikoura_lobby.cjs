const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const path=require('node:path');

async function verify(){
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN,headless:true,
    args:['--disable-dev-shm-usage']});
  try{
    const context=await browser.newContext({viewport:{width:1440,height:960}});
    const page=await context.newPage(), errors=[];
    context.setDefaultTimeout(15000);
    context.on('page',tab=>tab.on('pageerror',e=>errors.push(String(e))));
    page.on('pageerror',e=>errors.push(String(e)));
    await page.goto(process.argv[2]+'/workspace');
    await page.fill('#account-key',process.env.LOBBY_TOKEN);
    await page.click('dialog button');
    await page.waitForFunction(()=>document.querySelectorAll('#worlds article time').length===2&&
      document.querySelector('#fleet-status').innerText.includes('已加入 2'));
    await page.waitForFunction(()=>document.querySelector('#summary b')?.innerText==='1'&&
      document.querySelector('#version')?.options.length>0);
    await page.locator('[data-node="air"] [data-board]').click();
    await page.waitForSelector('#workload tbody tr');
    assert((await page.locator('#workload').innerText()).includes('wing-radar'));
    assert((await page.locator('#workload').innerText()).includes('GPU'));
    if(process.env.LOBBY_CLUSTER){
      await page.waitForFunction(()=>['east','west'].every(id=>
        document.querySelector('#workload table')?.innerText.includes(id+' / CPU')));
      const rows=await page.locator('#workload tbody tr').allInnerTexts();
      const radars=rows.filter(r=>r.includes('-radar'));
      assert.equal(radars.length,2);
      for(const r of radars)assert(Number(r.split('\t')[3])>=3,r);
    }
    await page.screenshot({path:path.join(process.argv[3],'lobby.png'),fullPage:true});
    const tabs=[];
    for(const [node,temp,tick] of [['air','25.0',Number(process.env.AIR_TICK)],['sea','16.0',1]]){
      const card=page.locator('#worlds article[data-node="'+node+'"]');
      assert((await card.innerText()).includes(temp+' °C'));
      for(const link of await card.locator('a').all()){
        const url=new URL(await link.getAttribute('href'),page.url());
        assert.equal(url.searchParams.get('node'),node);
        assert.equal(url.searchParams.get('run'),'r1');
      }
      const [tab]=await Promise.all([context.waitForEvent('page'),card.locator('a[href^="/simulation"]').click()]);
      await tab.waitForFunction(t=>document.querySelector('#run-status')?.innerText.includes('第 '+t+' 步'),tick);
      assert.equal(await tab.locator('#run-title').innerText(),await card.locator('h3').innerText());
      tabs.push({tab,node,tick});
    }
    for(const {tab,node,tick} of tabs){
      const status=await tab.locator('#run-status').innerText();
      assert(status.includes('第 '+tick+' 步'),status);
      assert.equal(new URL(tab.url()).searchParams.get('node'),node);
      console.log(node,status.slice(0,56));
    }
    for(const {tab} of tabs)await tab.close();
    for(const {node,tick} of tabs){
      const card=page.locator('#worlds article[data-node="'+node+'"]');
      const [display]=await Promise.all([context.waitForEvent('page'),card.locator('a[href^="/display"]').click()]);
      await display.waitForFunction(t=>document.querySelector('#run-status')?.dataset.tick===String(t),tick);
      assert.equal(await display.locator('#run-title').innerText(),await card.locator('h3').innerText());
      assert.equal(new URL(display.url()).searchParams.get('node'),node);
      assert.equal(await display.locator('#display-platform option:not([value=""])').count(),2);
      await display.close();
    }
    const visitor=await browser.newPage();
    visitor.setDefaultTimeout(10000);
    await visitor.goto(process.argv[2]+'/workspace');
    await visitor.fill('#account-key',process.env.LOBBY_VISITOR);
    await visitor.click('dialog button');
    const card=visitor.locator('#worlds article[data-node="air"]');
    await card.getByRole('button',{name:'加入观察席'}).click();
    await card.getByRole('button',{name:'退出'}).waitFor();
    assert.equal(await visitor.locator('#worlds article').count(),1);
    assert.equal(await card.locator('a[href^="/manager"]').count(),0);
    await page.waitForFunction(()=>document.querySelector('[data-node="air"]')?.innerText.includes('3 个成员'));
    await card.locator('[data-board]').click();
    await visitor.locator('[data-action=request]').first().click();
    await page.locator('[data-action=approve]').waitFor();
    await page.locator('[data-action=approve]').click();
    await visitor.locator('[data-action=release]').click();
    await visitor.locator('[data-action=request]').first().waitFor();
    await card.getByRole('button',{name:'退出'}).click();
    await card.getByRole('button',{name:'加入观察席'}).waitFor();
    await visitor.close();
    assert.deepEqual(errors,[]);
    await context.close();
  }finally{await browser.close();}
}
verify().catch(e=>{console.error(e);process.exitCode=1;});
