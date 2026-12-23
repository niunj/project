// Six distinct browser contexts, no shared account cookies or cached sessions.
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const [origin,run]=process.argv.slice(2);
const keys=JSON.parse(process.env.SIX_KEYS);
(async()=>{
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN,headless:true,args:['--disable-dev-shm-usage']});
  const errors=[];
  try{
    const pages=await Promise.all(Object.entries(keys).map(async ([account,key])=>{
      const page=await browser.newPage({viewport:{width:1440,height:960}});
      page.setDefaultTimeout(18000);
      page.on('pageerror',e=>errors.push([account,e.message]));
      await page.goto(origin+'/workspace');
      await page.fill('#account-key',key);
      await page.click('dialog button');
      const card=page.locator('#worlds article').filter({hasText:'凯库拉 · 六人协同'});
      await card.locator('[data-board]').click();
      await page.waitForFunction(names=>{
        const text=document.querySelector('#seat-board')?.innerText||'';
        return names.every(n=>text.includes(n+' · ')) && text.includes('独立装备席 · radar') &&
          text.includes('独立装备席 · optronics');
      },Object.keys(keys));
      const board=await page.locator('#seat-board').innerText();
      assert(board.includes(run));
      assert.equal(await page.locator('#seat-board select').count(),account==='director'?4:0);
      return page;
    }));
    console.log('All six browser contexts synchronized with the same world and seat assignments');
    if(process.env.SIX_SCREENSHOT)await pages[0].screenshot({path:process.env.SIX_SCREENSHOT,fullPage:true});
    async function display(page,ids){

      for(const id of ids){
        await page.goto(origin+'/display?run='+run+'&equipment='+id);
        try{
          await page.waitForFunction(id=>{
            const product=document.querySelector('#product');
            return !!product.dataset.tick && document.querySelector("#product-status").title.includes("装备 #"+id+" ·") &&
              document.querySelector('#product-name').innerText.includes(['','雷达','TV','中波','测深'][id]);
          },id);
          console.log('Display',id,await page.locator('#product-status').innerText());
        }catch(error){
          console.error((await page.locator('body').innerText()).slice(0,800));throw error;
        }
      }
    }
    await Promise.all([display(pages[2],[1]),display(pages[3],[2,3,4])]);
    assert.deepEqual(errors,[]);
  }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
