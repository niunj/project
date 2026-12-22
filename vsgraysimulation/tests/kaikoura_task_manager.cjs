// Exercise only the private lifecycle fixture, never a deployed user session.
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const path=require('node:path');
(async()=>{
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN,headless:true});
  try {
    const page=await browser.newPage({viewport:{width:1440,height:960}});
    const errors=[];
    page.on('pageerror',e=>errors.push(e.message));
    await page.goto(process.argv[2]+'/manager');
    await page.fill('#account-key',process.env.TEST_TASK_TOKEN);
    await page.click('dialog button');
    await page.locator('#equipment-task option[value="3"]').waitFor({state:'attached'});
    assert.equal(await page.locator('#equipment-task option').count(),3);
    if(process.env.TEST_CLUSTER){
      assert.ok((await page.innerText('#node')).includes('装备节点 '+process.env.TEST_CLUSTER));
      for(const name of ['alpha','beta'])assert.ok((await page.innerText('table')).includes(name));
      assert.equal(await page.locator('#fleet > div').count(),Number(process.env.TEST_CLUSTER));
      await page.locator('#topology button').last().click();
      assert.match(await page.innerText('#inspection'),/快照/);
      await page.screenshot({path:path.join(process.argv[3],'manager-cluster.png'),fullPage:true});
      assert.deepEqual(errors,[]);
      console.log('BS cluster status passed');
      return;
    }
    await page.selectOption('#equipment-task','3');
    page.on('dialog',d=>d.accept());
    for(const op of ['stop','auto','start']){
      await page.click('[data-task="'+op+'"]');
      await page.locator('[data-task="'+op+'"][aria-pressed="true"]:enabled').waitFor({timeout:15000});
      assert.equal(await page.inputValue('#equipment-task'),'3');
    }
    await page.screenshot({path:path.join(process.argv[3],'manager.png'),fullPage:true});
    assert.deepEqual(errors,[]);
    console.log('BS task controls passed');
  }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
