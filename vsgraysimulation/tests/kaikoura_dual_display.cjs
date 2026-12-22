// Two isolated browser accounts. Measure only the interval both are presenting.
const {chromium} = require('playwright');
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const [origin, out, ...runs] = process.argv.slice(2);
const land = process.env.VSIM_DUAL_MODE === 'land';
const clients = [];
const errors = [];
async function open(i) {
  const browser = await chromium.launch({executablePath:process.env.CHROME_BIN,headless:true});
  clients.push(browser);
  const page = await browser.newPage({viewport:{width:1440,height:900}});
  page.setDefaultTimeout(65000);
  page.on('pageerror', e=>errors.push(e.message));
  page.on('response', r=>{
    if (r.status()>=400 && r.url().includes('/display/')) errors.push([r.status(),r.url()]);
  });
  await page.addInitScript(()=>{
    window.framesSeen=[];
    document.addEventListener('viewport-presented',e=>{
      const p=document.querySelector('#product');
      const status=document.querySelector('#run-status');
      window.framesSeen.push({...e.detail,stamp:Date.now(),status:status.dataset.tick,
        sample:p.dataset.sampleTime,product:p.hidden?null:p.dataset.tick,
        name:document.querySelector('#product-name').innerText});
    },true);
  });
  await page.goto(origin+'/display?run='+runs[i]);
  await page.fill('#account-key',[process.env.DUAL_ONE,process.env.DUAL_TWO][i]);
  await page.click('dialog button');
  await page.locator('#display-platform option[value="1"]').waitFor({state:'attached'});
  await page.selectOption('#display-platform','1');
  await page.selectOption('#display-equipment','1');
  try {
    await page.waitForFunction(()=>window.framesSeen.some(x=>x.product));
  } catch(err) {
    console.error(i,(await page.locator('body').innerText()).slice(0,800),errors.slice(0,4));
    throw err;
  }
  assert.equal(await page.locator('#display-run option').count(),2);
  return page;
}
function stats(samples, key) {
  const x = samples.map(f=>f[key]).sort((a,b)=>a-b);
  // Browser Date.now and the service timestamp are quantised independently.
  // Keep the raw signed samples, allow a single millisecond of clock skew.
  assert(x.every(v=>Number.isFinite(v)&&v>=(key==='deliveryMs'?-1:0)),key+JSON.stringify(x));
  return {median:x[Math.floor(x.length/2)],p95:x[Math.ceil(x.length*.95)-1]};
}
(async()=>{
  try {
    const pages=await Promise.all([0,1].map(open));
    const start=Date.now();
    for(const id of land?['1','2','3']:['1']) {
      await Promise.all(pages.map(p=>p.selectOption('#display-equipment',id)));
      const since=Date.now();
      await Promise.all(pages.map((p,i)=>p.waitForFunction(({since,n,name})=>{
        const frames=window.framesSeen.filter(f=>f.stamp>=since&&f.product&&f.name===name);
        return frames.length>=n && frames.at(-1).stamp-frames[0].stamp>=10000;
      },{since,n:land?15:40,name:land?'flight'+i+'-'+['radar','ir','tv'][Number(id)-1]:i?'ship-radar':'wing-radar'})));
    }
    const end=Date.now();
    const report=await Promise.all(pages.map(async(p,i)=>{
      const all=await p.evaluate(()=>window.framesSeen);
      const rows=all.filter(f=>f.stamp>=start&&f.stamp<=end);
      const products=rows.filter(f=>f.product);
      assert(rows.every(f=>f.status===f.tick));
      assert(products.every(f=>f.tick===f.product&&Number(f.sample)<=Number(f.tick)*.02+1e-8));
      assert(rows.every((f,k)=>!k||Number(f.tick)>=Number(rows[k-1].tick)));
      const names=[...new Set(products.map(f=>f.name))].sort();
      assert.deepEqual(names,land?['ir','radar','tv'].map(s=>'flight'+i+'-'+s):[i?'ship-radar':'wing-radar']);
      assert(new Set(products.map(f=>f.sample)).size>1);
      const ageMs={};
      for(const name of names){
        const data=products.filter(f=>f.name===name);
        assert(data.every((f,k)=>!k||Number(f.sample)>=Number(data[k-1].sample)));
        ageMs[name]=stats(data.map(f=>({age:Math.round((Number(f.tick)*.02-Number(f.sample))*1000)})),'age');
      }
      await p.screenshot({path:path.join(out,'user'+(i+1)+'.png')});
      fs.writeFileSync(path.join(out,'frames'+i+'.json'),JSON.stringify(rows));
      return {name:names,ageMs,frames:rows.length,products:products.length,seconds:(end-start)/1000,
        fps:rows.length*1000/(end-start),codec:rows[0].codec,path:rows[0].path,
        ...Object.fromEntries(['renderMs','gpuMs','encodeMs','deliveryMs','decodeMs'].map(k=>[k,stats(rows,k)]))};
    }));
    console.log('Dual browser',JSON.stringify(report), 'errors', errors.slice(0,4));
    fs.writeFileSync(path.join(out,'browser.json'),JSON.stringify({report,errors},null,2));
    assert.equal(errors.length,0);
  } finally {
    await Promise.all(clients.map(browser=>browser.close()));
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
