// Run through VSIM_CONSOLES_BROWSER=1 tests/kaikoura_operations.py.
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const path=require('node:path');
(async()=>{
  const [base,dir,run,platform]=process.argv.slice(2);
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN,headless:true});
  const errors=[];
  async function open(route){
    const page=await browser.newPage({viewport:{width:1440,height:900}});
    page.setDefaultTimeout(16000);
    page.on('pageerror',e=>{errors.push(e.message);console.error(e.message);});
    await page.goto(base+route);
    await page.fill('#account-key',process.env.TEST_ONE);
    await page.click('dialog button');
    return page;
  }
  let page;
  try{
    page=await open('/display?run='+run);
    await page.waitForSelector('#earth[data-renderer]');
    await page.selectOption('#display-platform',platform);
    await page.click('#track');
    await page.waitForSelector('#track[aria-pressed=true]');
    await page.click('#edit-course');
    await page.fill('#heading','118');await page.fill('#speed','16');
    await page.fill('#climb','1.5');
    await page.click('#send-course');
    await page.waitForFunction(()=>document.querySelector('#course-feedback').textContent.includes('仿真已确认'));
    const control=await open('/simulation?run='+run);
    await control.click('[data-clock=step]');
    await page.waitForFunction(()=>document.querySelector('#flight-readings').textContent.includes('31.1'));
    await page.waitForFunction(()=>document.querySelectorAll('#flight-readings b')[3].textContent==='1.5');
    await page.screenshot({path:path.join(dir,'platform.png')});
    await page.click('#level');
    await page.fill('#speed','0');
    await page.fill('#heading','180');
    await page.click('#send-course');
    await page.waitForFunction(()=>document.querySelector('#course-feedback').textContent.includes('仿真已确认'));
    await control.click('[data-clock=step]');
    await page.waitForFunction(()=>document.querySelectorAll('#flight-readings b')[4].textContent==='—');
    console.log('Platform command, ack and telemetry verified');
    await page.close();
    page=await open('/display?run='+run+'&equipment=1');
    await page.waitForSelector('#display-equipment');
    assert(await page.isHidden('#earth'));
    await control.click('[data-clock=play]');
    for(const [unit,name] of [['1','radar'],['2','ir'],['3','tv']]){
      await page.selectOption('#display-equipment',unit);
      await page.waitForFunction(id=>{
        const c=document.querySelector('#product');
        return !c.hidden&&c.dataset.tick===document.querySelector('#run-status').dataset.tick&&
          document.querySelector('#readings').textContent.includes('装备 #'+id+' ·');
      },unit);
      const sample=await page.getAttribute('#product','data-sample-time');
      await page.waitForFunction(last=>Number(document.querySelector('#product').dataset.sampleTime)>Number(last),sample);
      if(name==='ir'){
        await page.click('#reticle');
        await page.click('#invert');
        assert.equal(await page.locator('#product').evaluate(el=>el.style.filter),'invert(1)');
      }
      if(name==='tv')assert.equal(await page.locator('#product').evaluate(el=>el.style.filter),'');
      await page.click('#receiver-open');
      const editor=page.locator('.station-editor');
      if(name==='radar'){
        await editor.locator('[name=scan]').selectOption('sector');
        await editor.locator('[name=extent_deg]').fill('48');
        await editor.locator('[name=waveform]').selectOption('lfm');
        await editor.locator('[name=sweep_mhz]').fill('10');
      }else{
        await editor.locator('[name=azimuth_deg]').fill('3');
        await editor.locator('[name=focal_mm]').fill('12');
        await editor.locator('[name=integration_ms]').fill('6');
      }
      await editor.locator('button.primary').click();
      await page.waitForFunction(()=>document.querySelector('#receiver-summary').textContent.includes('已确认'));
      await page.waitForFunction(type=>{
        const t=document.querySelector('#readings').textContent;
        return type==='radar'?t.includes('带宽 10 MHz') && t.includes('2133 ns'):t.includes('6.00 ms')&&!t.includes('32.0°')&&!t.includes('46.0°');
      },name);
      console.log('Retuned receiver',name,await page.innerText('#readings'));
      if(name!=='radar'){
        // Known, static two-wing fixture. Compare raw P4 canvas pixels before
        // the operator's CSS inversion and separate reticle overlay.
        const contrast=await page.locator('#product').evaluate(canvas=>{
          const {width:w,height:h}=canvas;
          const pixels=canvas.getContext('2d').getImageData(0,0,w,h).data;
          let target=0,background=0,count=0;
          for(let y=-4;y<=4;y++)for(let x=-5;x<=5;x++){
            const i=((Math.floor(h/2)+y)*w+Math.floor(w/2)+x)*4;
            target+=pixels[i];background+=pixels[i-4*Math.floor(w*.3)];count++;
          }
          return Math.abs(target-background)/count;
        });
        console.log('Center to background contrast (8 bit)',name,contrast);
        assert(contrast>35,'No reference wing contrast in '+name);
        // Fixed camera and reference sample. Estimate temporal variation from
        // independent frames, never from spatial variation within a single image.
        const background=async()=>page.locator('#product').evaluate(canvas=>{
          const {width:w,height:h}=canvas;
          const pixels=canvas.getContext('2d').getImageData(0,0,w,h).data;
          const roi=[];
          for(let y=Math.floor(.12*h);y<.33*h;y++)
            for(let x=Math.floor(.15*w);x<.85*w;x++)roi.push(pixels[(y*w+x)*4]);
          return {roi,time:canvas.dataset.sampleTime};
        });
        let prev=await background(),noise=0,detail=0;
        const n=3;
        for(let i=0;i<n;i++){
          await page.waitForFunction(last=>Number(document.querySelector('#product').dataset.sampleTime)>Number(last),prev.time);
          const next=await background();
          const mean=next.roi.reduce((s,x)=>s+x,0)/next.roi.length;
          noise+=next.roi.reduce((s,x,j)=>s+(x-prev.roi[j])**2,0)/(2*next.roi.length);
          detail+=next.roi.reduce((s,x)=>s+(x-mean)**2,0)/next.roi.length;
          prev=next;
        }
        console.log('Static ROI temporal / spatial SD, 8 bit',name,Math.sqrt(noise/n),Math.sqrt(detail/n));
        await page.hover('#product');
        await page.waitForFunction(()=>!document.querySelector('#pixel-probe').hidden);
        assert(await page.evaluate(()=>{
          const text=document.querySelector('#pixel-probe').textContent;
          const c=document.querySelector('#product'),match=text.match(/[(]([0-9]+), ([0-9]+)[)] · 灰度 ([0-9]+)/);
          return !!match&&c.getContext('2d').getImageData(+match[1],+match[2],1,1).data[0]===+match[3];
        }),'pixel readout differs from delivered image');
      }
      await page.screenshot({path:path.join(dir,'bs-'+name+'.png')});
      if(name==='radar'){
        for(const scan of ['track/2','echo_range']){
          await page.click('#receiver-open');
          await editor.locator('[name=scan]').selectOption(scan);
          await editor.locator('button.primary').click();
          await page.waitForFunction(value=>document.querySelector('#readings').title.includes('"scan":"'+value+'"'),scan);
        }
        await page.waitForFunction(()=>document.querySelector('#readings').textContent.includes('固定波束'));
        console.log('Reference steering and echo range tracking checked');
      }
      const mode=async value=>{
        await page.click('#acquisition button[data-mode="'+value+'"]');
        await page.waitForFunction(expected=>document.querySelector('#acquisition').dataset.actual===expected,
                                   value==='single'?'held':value);
      };
      const before=Number(await page.getAttribute('#product','data-sample-time'));
      await mode('standby');
      await page.waitForSelector('#product',{state:'hidden'});
      await mode('single');
      await page.waitForFunction(old=>Number(document.querySelector('#product').dataset.sampleTime)>old,before);
      const held=await page.getAttribute('#product','data-sample-time');
      const at=Number(await page.getAttribute('#run-status','data-tick'));
      await page.waitForFunction(start=>Number(document.querySelector('#run-status').dataset.tick)>start+12,at);
      assert.equal(await page.getAttribute('#product','data-sample-time'),held);
      await mode('continuous');
      await page.waitForFunction(old=>Number(document.querySelector('#product').dataset.sampleTime)>Number(old),held);
      console.log('Verified standby / single / held / continuous',name,before,held);
    }
    await control.click('[data-clock=pause]');
    await page.waitForFunction(()=>document.querySelector('#run-status').textContent.includes('暂停'));
    await page.setViewportSize({width:390,height:820});
    assert(await page.locator('.console-bar').evaluate(el=>el.scrollWidth<=el.clientWidth));
    await page.click('#station-platform');
    await page.waitForSelector('#earth[data-renderer]');
    await page.click('#toggle-panels');
    assert(await page.isHidden('#platform-card'));
    assert.deepEqual(errors,[]);
  }catch(e){
    if(page&&!page.isClosed()){
      console.error((await page.locator('body').innerText()).slice(0,600));
      await page.screenshot({path:path.join(dir,'failed.png')});
    }
    throw e;
  }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
