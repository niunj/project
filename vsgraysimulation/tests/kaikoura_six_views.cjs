// Six independent authenticated display workspaces. Count actual presentations,
// never HTTP responses, duplicate polls or simulation ticks.
const {chromium}=require('playwright');
const fs=require('node:fs'), path=require('node:path'), assert=require('node:assert/strict');
const [url,run]=process.argv.slice(2), dir=process.env.SIX_VIEWS;
const accounts=Object.entries(JSON.parse(process.env.SIX_KEYS));
function save(name,data){fs.writeFileSync(path.join(dir,name+'.json'),JSON.stringify(data,null,2));}
function p95(rows,k){
  const values=rows.map(r=>r[k]).sort((a,b)=>a-b);
  return values[Math.ceil(values.length*.95)-1];
}
(async()=>{
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN,headless:!process.env.SIX_VISIBLE,
    args:['--disable-background-timer-throttling','--disable-renderer-backgrounding','--disable-backgrounding-occluded-windows','--disable-dev-shm-usage']});
  const errors=[],pages=[],events=[],views=[],recoverable=[];
  const delay=ms=>new Promise(resolve=>setTimeout(resolve,ms));
  const live=new Set();
  const isInstrument=i=>i===2||i===3;
  function event(action,account){
    const row={stamp:Date.now(),action,account,live:[...live]};
    events.push(row);
    save('events',events);
    console.log(action,account,row.live);
  }
  try{
    async function open(i){
      const [account,key]=accounts[i];
      const page=await browser.newPage({viewport:{width:1440,height:900}});
      pages[i]=page;
      page.setDefaultTimeout(80000);
      page.on('pageerror',e=>errors.push([account,e.message]));
      page.on('response',r=>{
        const route=new URL(r.url()).pathname;
        if(r.status()<400||!route.includes('/api/'))return;
        if(r.status()===401&&route.endsWith('/sessions')&&!r.request().headers().authorization)return;
        // Expired pre-roll ticks and cancelled close requests are not presented.
        const transient=r.status()===404&&(route.includes('/display/')||route.endsWith('/preview')||r.request().method()==='DELETE');
        (transient?recoverable:errors).push([account,r.status(),route,Date.now()]);
      });
      page.on('request',r=>{
        if(!isInstrument(i)||r.method()!=='POST')return;
        const route=new URL(r.url()).pathname;
        if(route.endsWith('/views')||(route.endsWith('/leases')&&r.postDataJSON().kind==='world'))
          errors.push([account,'unexpected 3D allocation',route]);
      });
      await page.addInitScript(({key,instrument})=>{
        if(location.origin==='null')return;
        sessionStorage.setItem('vsim.account',key);
        window.framesSeen=[];
        document.addEventListener('viewport-presented',e=>{
          const p=document.querySelector('#product');
          window.framesSeen.push({...e.detail,stamp:Date.now(),status:document.querySelector('#run-status').dataset.tick,
            renderer:document.querySelector('#earth').dataset.renderer,platform:document.querySelector('#display-platform').value,
            equipment:document.querySelector('#display-equipment').value,product:p.hidden?null:p.dataset.tick,sample:p.dataset.sampleTime});
        },true);
        if(instrument)document.addEventListener('DOMContentLoaded',()=>{
          const product=document.querySelector('#product');
          new MutationObserver(()=>{
            const stamp=product.dataset.tick, sample=product.dataset.sampleTime;
            if(!stamp||!sample||window.framesSeen.at(-1)?.tick===stamp)return;
            window.framesSeen.push({stamp:Date.now(),tick:stamp,product:stamp,sample,
              equipment:document.querySelector('#display-equipment').value,
              status:document.querySelector('#run-status').dataset.tick,
              renderer:document.querySelector('#earth').dataset.renderer||'instrument'});
          }).observe(product,{attributes:true,attributeFilter:['data-tick']});
        });
      },{key,instrument:isInstrument(i)});
      await page.goto(url+'/display?run='+run);
      if(isInstrument(i)){
        await page.waitForFunction(id=>document.body.classList.contains('device-mode')&&
          window.framesSeen.some(f=>+f.equipment===id),i-1,{timeout:18000});
      }else{
        const pid=[3,1,1,1,2,4][i];
        await page.selectOption('#display-platform',String(pid),{timeout:15000});
        if(i!==0)await page.click('#locate');
      }
      await page.waitForFunction(()=>window.framesSeen.length>=3);
      live.add(account);
      event('opened',account);
    }
    const seconds=Number(process.env.SIX_SECONDS||4);
    async function observe(indices){
      const start=Date.now();
      if(!views.length)save('start',{start,seconds});
      await delay(seconds*1000);
      const end=Date.now();
      for(const i of indices){
        const page=pages[i], account=accounts[i][0];
        const rows=(await page.evaluate(()=>window.framesSeen)).filter(r=>r.stamp>=start&&r.stamp<=end);
        save(account+'-'+start,rows);
        const products=rows.filter(f=>f.product);
        const renderer=isInstrument(i)?'instrument':'native_voxel';
        const invalid=rows.filter((f,j)=>f.renderer!==renderer||f.tick!==f.status||
          (j&&+f.tick<+rows[j-1].tick)||(f.product&&(f.product!==f.tick||
            Number(f.sample)>Number(f.tick)*.02+1e-7)));
        views.push({account,start,end,count:indices.length,threeD:indices.filter(k=>!isInstrument(k)).length,
          frames:rows.length,fps:isInstrument(i)?null:rows.length*1000/(end-start),
          ticks:[rows[0]?.tick,rows.at(-1)?.tick],unique:new Set(rows.map(f=>f.tick)).size,
          products:products.length,samples:new Set(products.map(f=>f.sample)).size,invalid:invalid.length,
          paths:[...new Set(rows.map(f=>f.path||'instrument'))],
          gpu:p95(rows,'gpuMs'),render:p95(rows,'renderMs'),encode:p95(rows,'encodeMs')});
        save('views',{views,events,errors,recoverable});
      }
    }
    async function close(i){
      const page=pages[i],account=accounts[i][0];
      if(process.env.SIX_SHOTS)await page.screenshot({path:path.join(dir,account+'.png')});
      await page.goto('about:blank');
      await delay(300);
      await page.context().close();
      pages[i]=null;
      live.delete(account);
      event('closed',account);
    }
    if(process.env.SIX_SIMULTANEOUS){
      await Promise.all(accounts.map((_,i)=>open(i)));
      await observe(accounts.map((_,i)=>i));
      for(let i=accounts.length-1;i>=0;--i)await close(i);
    }else{
      await open(2);
      await open(3);
      await observe([2,3]);
      for(const id of [3,4,2]){
        await pages[3].selectOption('#display-equipment',String(id));
        await pages[3].waitForFunction(id=>+window.framesSeen.at(-1)?.equipment===id,id,{timeout:13000});
      }
      let previous;
      for(const i of [0,1,4,5]){
        await open(i);
        if(previous!==undefined){
          await observe([2,3,previous,i]);
          await close(previous);
          await delay(1200);
        }
        await observe([2,3,i]);
        previous=i;
      }
      await close(previous);
      await delay(2400);
      await observe([2,3]);
      await close(3);
      await observe([2]);
      await close(2);
    }
    save('views',{views,events,errors,recoverable});
    assert(views.every(v=>!v.invalid&&v.unique>1));
    for(const key of ['radar','optronics'])assert(views.some(v=>v.account===key&&v.samples>1));
    assert.deepEqual(errors,[]);
  }catch(e){
    console.error('View errors',errors.slice(0,6));
    for(const p of pages)if(p)console.error(await p.evaluate(()=>[window.framesSeen?.length,document.querySelector('#earth-message')?.innerText,document.querySelector('#run-status')?.innerText]).catch(()=>null));
    throw e;
  }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
