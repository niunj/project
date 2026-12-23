const {chromium}=require('playwright');
const assert=require('node:assert/strict');
(async()=>{
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN,headless:true});
  const errors=[];
  try{
    async function login(token){
      const p=await browser.newPage({viewport:{width:1440,height:960}});
      p.setDefaultTimeout(13000);
      p.on('pageerror',e=>errors.push(e.message));
      await p.goto(process.argv[2]+'/workspace');
      await p.fill('#account-key',token);
      await p.click('dialog button');
      await p.waitForFunction(()=>document.querySelector('#version').options.length===2);
      return p;
    }
    const a=await login(process.env.LOBBY_TOKEN),b=await login(process.env.GUEST_TOKEN);
    const select=p=>p.locator('#worlds article').filter({hasText:'浏览器共享'});
    const dialog=a.locator('dialog.listing-editor');
    const confirm=async name=>{
      if(name)await dialog.locator('input').fill(name);
      await dialog.locator('button[type=submit]').click();
    };
    assert(await a.isDisabled('#online-version'));
    await a.selectOption('#version',{index:1});
    await a.click('#online-version');
    await confirm('浏览器共享');
    await select(b).waitFor();
    assert.equal(await select(b).getByText('下线').count(),0);
    await select(a).getByText('改名').click();
    await confirm('浏览器共享 · 修订');
    await select(b).getByText('浏览器共享 · 修订').waitFor();
    await select(a).getByText('下线').click();
    await confirm();
    await select(b).waitFor({state:'detached'});
    await select(a).waitFor({state:'detached'});
    assert.deepEqual(errors,[]);
    console.log('Browser publish, rename and delist synchronized across accounts');
  }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
