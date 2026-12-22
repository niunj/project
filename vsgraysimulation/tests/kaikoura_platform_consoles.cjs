const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
(async()=>{
  const [base,dir,run]=process.argv.slice(2);
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN,headless:true});
  const errors=[];
  try{
    const live=process.argv[5]==='instruments';
    const samples=JSON.parse(fs.readFileSync(path.join(dir,live?'manual-state.json':'measurements.json')));
    const page=await browser.newPage({viewport:{width:1440,height:900}});
    page.setDefaultTimeout(55000);
    page.on('pageerror',e=>errors.push(e.message));
    await page.goto(base+'/display?run='+run);
    await page.fill('#account-key',process.env.TEST_ONE);
    await page.click('dialog button');
    await page.waitForSelector('#earth[data-renderer]');
    for(const p of samples){
      const sea=!!p.surface_motion;
      await page.selectOption('#display-platform',String(p.platform_id));
      await page.click('#track');
      await page.waitForSelector('#track[aria-pressed=true]');
      await page.waitForFunction(tick=>document.querySelector('#run-status').dataset.tick===String(tick),p.time.tick);
      const values=await page.locator('#flight-readings b').allTextContents();
      const expected=[p.heading_deg,p.speed*3600/1852,...(sea?[p.course_deg,p.pitch,p.roll]:
                      [p.altitude_m,p.velocity[1],p.course_deg])].map(n=>n.toFixed(1));
      assert.deepEqual(values,expected);
      assert.equal(await page.getAttribute('#platform-card','data-domain'),sea?'sea':'air');
      assert.equal(await page.isVisible('#instrument'),false);
      await page.waitForFunction(()=>{
        const frame=document.querySelector('#earth').dataset;
        return Number(frame.cameraRevision)>=Number(frame.requestedFocus);
      });
      if(live){
        const fc=p.flight_control;
        assert.equal(fc.sample_tick,p.time.tick);
        const meters=page.locator('#drive-instruments > div');
        await page.waitForSelector('#drive-instruments:not([hidden])');
        assert.equal(await meters.count(),5);
        for(const meter of await meters.all()){
          const k=await meter.getAttribute('data-field');
          assert.equal(await meter.getAttribute('data-tick'),String(p.time.tick));
          const displayed=await meter.locator('b').evaluate(el=>el.firstChild.nodeValue);
          const number=fc.actual[k]*(k==='turn_dps'?60:1);
          assert.equal(displayed,number.toFixed(displayed.split('.')[1]?.length??0).replace(/^-0([.]0+)?$/,'0$1'),k);
        }
        await page.screenshot({path:path.join(dir,sea?'instruments-ship.png':'instruments-wing.png')});
        console.log('Instrument sample matched',fc.dynamics,p.time.tick,await meters.allInnerTexts());
        continue;
      }
      if(sea){
        await page.click('#edit-course');
        assert.equal(await page.isVisible('#climb'),false);
        assert.match(await page.innerText('#speed-label'),/kt/);
        await page.click('#level');
        assert.equal(await page.inputValue('#speed'),'0');
        await page.fill('#heading','124');
        await page.fill('#speed','11');
        await page.click('#send-course');
        await page.waitForFunction(()=>document.querySelector('#course-feedback').textContent.includes('仿真已确认'));
      }
      await page.screenshot({path:path.join(dir,sea?'bs-ship.png':'bs-plane.png')});
      await page.click('#drive-open');
      const editor=page.locator('.station-editor');
      if(sea){
        await editor.locator('[name=telegraph]').selectOption('full');
        await editor.locator('[name=rudder_deg]').fill('20');
      }else{
        await editor.locator('[name=throttle_pct]').fill('75');
        await editor.locator('[name=roll_deg]').fill('2');
      }
      await page.screenshot({path:path.join(dir,sea?'manual-ship.png':'manual-wing.png')});
      await editor.locator('button.primary').click();
      await page.waitForFunction(()=>document.querySelector('#drive-summary').textContent.includes('已确认'));
      console.log('Checked',p.model_id,values);
    }
    assert.deepEqual(errors,[]);
  }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
