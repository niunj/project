"""End-to-end Chrome decode, orbit, and frame-indexed picking on the design page."""
from native_kaikoura_service import main
from playwright.sync_api import sync_playwright
import json
import time


def probe(url, output):
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(channel='chrome',headless=True)
        page = browser.new_page(viewport={'width':1440, 'height':900})
        page.on('pageerror', lambda e: print('page error',e,flush=True))
        page.on('response', lambda r: print(r.status,r.url,flush=True) if r.status>=400 else None)
        begin = time.monotonic()
        page.goto(url+'/design?project=kaikoura&revision=initial&renderer=native')
        page.wait_for_selector('#earth[data-codec]', timeout=150000)
        canvas = page.locator('#earth')
        state = canvas.evaluate('e=>({...e.dataset})')
        print('loaded',round(time.monotonic()-begin,3),state,flush=True)
        assert state['transport']=='avc-stream' and state['codec']=='avc1.64002A' and state['renderer']=='native_voxel'
        page.screenshot(path=str(output/'design.png'))
        box = canvas.bounding_box()
        x,y=box['x']+.50*box['width'],box['y']+.50*box['height']
        page.mouse.move(x,y)
        page.mouse.down()
        # Match each pointer event with the subsequent canvas presentation.
        page.evaluate("""() => {
            const c=document.querySelector('#earth');
            window.motion=[];
            let start=null, rev;
            c.addEventListener('pointermove',e=>{
                if(!e.buttons)return;
                start=performance.now();
                rev=Number(c.dataset.cameraRevision);
            });
            new MutationObserver(()=>{
                if(start!==null&&Number(c.dataset.cameraRevision)>rev) {
                    window.motion.push(performance.now()-start);
                    start=null;
                }
            }).observe(c,{attributes:true,attributeFilter:['data-camera-revision']});
        }""")
        for i in range(24):
            page.mouse.move(x+i+1,y+i/4)
            page.wait_for_function("i=>window.motion.length>i",arg=i,timeout=5000)
        samples=sorted(page.evaluate('window.motion'))
        print('pointer to canvas',len(samples),'p50',samples[11],'p95',samples[22],flush=True)
        (output/'motion.json').write_text(json.dumps(samples))
        page.mouse.up()
        page.wait_for_function("v=>Number(document.querySelector('#earth').dataset.cameraRevision)>v",
                               arg=int(state['cameraRevision']),timeout=5000)
        print('orbit',canvas.get_attribute('data-camera-revision'),flush=True)
        page.locator('#reset-camera').click()
        page.get_by_role('button',name='体素剖切').click()
        page.wait_for_function("()=>!!document.querySelector('.section-tools select').dataset.ids")
        page.wait_for_timeout(500)
        page.keyboard.down('Alt')
        page.mouse.click(x,box['y']+.80*box['height'])
        page.keyboard.up('Alt')
        page.wait_for_function("()=>document.querySelector('.section-tools [role=status]').textContent.includes('[')",timeout=5000)
        print('pick',page.locator('.section-tools [role=status]').text_content(),flush=True)
        page.screenshot(path=str(output/'picked.png'))
        browser.close()


if __name__=='__main__':
    main(probe)
