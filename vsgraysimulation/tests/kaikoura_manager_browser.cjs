// Optional browser leg of kaikoura_distributed.py. Only ephemeral fixture credentials.
const {chromium} = require('playwright');
const path = require('node:path');
const assert = require('node:assert/strict');
const [url, output, mode] = process.argv.slice(2);

(async () => {
  const browser = await chromium.launch({executablePath:process.env.CHROME_BIN, headless:true});
  try {
    const page = await browser.newPage({viewport:{width:1350,height:800}});
    page.setDefaultTimeout(20000);
    await page.goto(url+'/manager');
    await page.fill('#account-key',process.env.TEST_AIR);
    await page.click('dialog button');
    await page.getByText('wing-radar').first().waitFor();
    const text=await page.locator('body').innerText();
    if(mode==='multirate'){
      for(const label of ['ship-radar','线性调频','二相编码','轨迹 + 海浪','轨迹 + 阵风','物理求解'])
        assert(text.includes(label),label);
    }else{
      assert(!text.includes('ship-radar'));
      assert.match(await page.locator('#node').textContent(), /air/);
    }
    console.log('manager',await page.locator('#metrics').innerText());
    await page.screenshot({path:path.join(output,'manager.png'),fullPage:true});
    await page.click('[data-op=pause]');
    await page.locator('[data-op=step]:enabled').waitFor();
    await page.click('[data-op=play]');
    await page.locator('[data-op=pause]:enabled').waitFor();
    await page.click('#display');
    await page.locator('#display-equipment option[value="1"]').waitFor({state:'attached'});
    await page.selectOption('#display-equipment','1');
    await page.locator('#product').waitFor({state:'visible'});
    assert.equal(await page.locator('#product-name').innerText(),'wing-radar');
    if(mode==='multirate'){
      await page.getByText(/线性调频.*12 MHz/).first().waitFor();
      const stamp=await page.locator('#product-status').innerText();
      await page.waitForFunction(prev=>document.querySelector('#product-status').innerText!==prev,stamp);
      await page.selectOption('#display-equipment','2');
      await page.getByText(/二相编码.*7.5 MHz/).first().waitFor();
      assert.equal(await page.locator('#product-name').innerText(),'ship-radar');
      const vesselStamp=await page.locator('#product-status').innerText();
      await page.waitForFunction(prev=>document.querySelector('#product-status').innerText!==prev,vesselStamp);
    }
    console.log('display',await page.locator('#product-status').innerText());
    await page.locator('#earth[data-renderer="native_voxel"]').waitFor({state:'visible',timeout:40000});
    console.log('Vulkan frame',await page.locator('#earth').getAttribute('data-native-frame'));
    if(mode==='multirate'){
      // A cold-start image may refer to the launch snapshot. Check that the
      // actual frame tick advances along with the independent sensor feed.
      const sample=()=>page.evaluate(()=>({
        frame:document.querySelector('#earth').dataset.nativeFrame,
        tick:Number(document.querySelector('#earth').dataset.tick),
        world:document.querySelector('#run-status').textContent,
        sensor:document.querySelector('#product-status').textContent
      }));
      let prior=await sample();
      console.log('first viewport',prior);
      for(let i=0;i<3;++i){
        await page.waitForFunction(last=>Number(document.querySelector('#earth').dataset.tick)>last,
                                   prior.tick,{timeout:15000});
        prior=await sample();
        assert(Number.isSafeInteger(prior.tick)&&prior.tick>0);
        console.log('live viewport',prior);
      }
    }
    await page.screenshot({path:path.join(output,'display.png')});
  } finally {
    await browser.close();
  }
})().catch(e=>{console.error(e);process.exitCode=1});
