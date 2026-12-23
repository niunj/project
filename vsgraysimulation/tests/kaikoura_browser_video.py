"""End-to-end Chrome decode, orbit, and frame-indexed picking on the design page."""
from native_kaikoura_service import main
from playwright.sync_api import sync_playwright
import json
import os
import time


def probe(url, output):
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(channel='chrome',headless=True)
        page = browser.new_page(viewport={'width':1440, 'height':900})
        page.on('pageerror', lambda e: print('page error',e,flush=True))
        page.on('response', lambda r: print(r.status,r.url,flush=True) if r.status>=400 else None)
        frame_requests=[]
        page.on('request',lambda r:frame_requests.append(r.url) if r.url.endswith('/frame') and '/views/' in r.url else None)
        begin = time.monotonic()
        rtc_input=os.environ.get('KAIKOURA_RTC_INPUT')=='1'
        page.add_init_script("""{
            window.cameraSent={};window.videoStages=[];
            const fetch0=window.fetch;
            window.fetch=function(url,options) {
                if(String(url).endsWith('/camera') && options?.body){
                    const rev=JSON.parse(options.body).input_revision;
                    window.cameraSent[rev]=performance.now();
                }
                return fetch0.apply(this,arguments);
            };
        }""")
        page.goto(url+'/design?project=kaikoura&revision=initial&renderer=native'+('&controls=rtc' if rtc_input else ''))
        page.wait_for_selector('#earth[data-codec]', timeout=150000)
        canvas = page.locator('#earth')
        state = canvas.evaluate('e=>({...e.dataset})')
        print('loaded',round(time.monotonic()-begin,3),state,flush=True)
        assert state['transport']=='webrtc' and state['codec']=='avc1.64002A' and state['renderer']=='native_voxel'
        assert state['videoPath']=='vulkan-fd' and state['hostReadback']=='0',state
        page.screenshot(path=str(output/'design.png'))
        camera_requests=[]
        page.on('request',lambda r:camera_requests.append(r.url) if r.url.endswith('/camera') else None)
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
            },true);
            c.addEventListener('viewport-presented',e=>{
                const revNow=Number(c.dataset.cameraRevision);
                if(start!==null&&revNow>rev)window.videoStages.push({...e.detail,revision:revNow,
                    inputMs:(window.cameraSent[revNow]??start)-start,totalMs:performance.now()-start});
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
        stages=page.evaluate('window.videoStages')
        assert len(stages)==24 and all(x['path']=='vulkan-fd' for x in stages)
        assert all(a['revision']<b['revision'] for a,b in zip(stages,stages[1:]))
        (output/'stages.json').write_text(json.dumps(stages,indent=2))
        for key in ('inputMs','gpuMs','renderMs','encodeMs','deliveryMs','decodeMs','totalMs'):
            vals=sorted(e[key] for e in stages if e.get(key) is not None)
            if vals:print(key,'p50',round(vals[(len(vals)-1)//2],2),'p95',round(vals[(len(vals)*95-1)//100],2),flush=True)
        # Sustained drag without a wait per event. Timestamp each absolute input
        # independently, including revisions skipped by latest-only queues.
        page.evaluate("""() => {
            const c=document.querySelector('#earth');
            const start=Number(c.dataset.cameraRevision);
            window.burst={start,inputs:[],frames:[]};
            c.addEventListener('pointermove',e=>{if(e.buttons)burst.inputs.push(performance.now())},true);
            c.addEventListener('viewport-presented',e=>{
                const revision=Number(c.dataset.cameraRevision);
                if(revision>burst.start)burst.frames.push({...e.detail,revision,age:performance.now()-burst.inputs[revision-burst.start-1]});
            });
        }""")
        for i in range(48):
            page.mouse.move(x+25+i,y+6+i*.125)
        page.mouse.up()
        page.wait_for_function("""()=>burst.inputs.length && burst.frames.at(-1)?.revision===burst.start+burst.inputs.length""",timeout=10000)
        burst=page.evaluate('burst')
        (output/'burst.json').write_text(json.dumps(burst,indent=2))
        frames=burst['frames']
        assert len(frames)>1 and all(a['revision']<=b['revision'] for a,b in zip(frames,frames[1:]))
        ages=sorted(f['age'] for f in frames)
        assert len(burst['inputs'])==48 and ages[0]>=0
        print('burst inputs',len(burst['inputs']),'presented',len(frames),'p95 ms',
              round(ages[(len(ages)*95-1)//100],1),'final ms',round(frames[-1]['age'],1),flush=True)
        if os.environ.get('KAIKOURA_DYNAMIC_CHECK')=='1':
            assert all(720<=s['internalWidth']<=1440 and 450<=s['internalHeight']<=900 for s in stages)
            assert any(s['internalWidth']<1440 for s in stages)
            assert any(s['terrainAsync'] for s in stages)
            page.wait_for_function("""()=>burst.frames.some(f=>f.revision===burst.start+burst.inputs.length &&
                f.internalWidth===1440 && f.internalHeight===900)""",timeout=5000)
            settled=page.evaluate('burst.frames.at(-1)')
            assert not settled['lateCamera'] and not settled['terrainAsync']
            (output/'settled.json').write_text(json.dumps(settled,indent=2))
            print('moving grids',sorted(set((s['internalWidth'],s['internalHeight']) for s in stages)),
                  'async',sum(s['terrainAsync'] for s in stages),'late',sum(f['lateCamera'] for f in frames),
                  'settled',settled['internalWidth'],settled['internalHeight'],round(settled['age'],1),flush=True)
        if os.environ.get('KAIKOURA_BURST_SERIES')=='1':
            # Exercise different release phases relative to GPU submission.
            # Return to the same pose in each pair, with no new event handlers.
            series=[]
            for n in (23,31,39,47,55):
                for stop in (x+28,x+72):
                    page.wait_for_timeout(350)
                    page.evaluate("""() => {
                        const c=document.querySelector('#earth');
                        burst.start=Number(c.dataset.cameraRevision);
                        burst.inputs=[];burst.frames=[];
                    }""")
                    page.mouse.down()
                    page.mouse.move(stop,y+12,steps=n)
                    page.mouse.up()
                    page.wait_for_function("""()=>burst.inputs.length &&
                        burst.frames.at(-1)?.revision===burst.start+burst.inputs.length""",timeout=5000)
                    result=page.evaluate('burst')
                    seq=[f['revision'] for f in result['frames']]
                    assert len(result['inputs'])==n and seq==sorted(seq)
                    assert all(0<=f['age']<5000 for f in result['frames'])
                    series.append(result)
            (output/'series.json').write_text(json.dumps(series,indent=2))
            print('last movement to final canvas ms',
                  [round(run['frames'][-1]['age'],1) for run in series],flush=True)
        page.wait_for_function("v=>Number(document.querySelector('#earth').dataset.cameraRevision)>v",
                               arg=int(state['cameraRevision']),timeout=5000)
        print('orbit',canvas.get_attribute('data-camera-revision'),flush=True)
        page.locator('#reset-camera').click()
        page.get_by_role('button',name='体素剖切').click()
        page.wait_for_function("()=>!!document.querySelector('.section-tools select').dataset.ids")
        page.wait_for_selector('#earth[data-section-ready]',timeout=30000)
        page.keyboard.down('Alt')
        page.mouse.click(x,box['y']+.80*box['height'])
        page.keyboard.up('Alt')
        page.wait_for_function("()=>document.querySelector('.section-tools [role=status]').textContent.includes('[')",timeout=5000)
        print('pick',page.locator('.section-tools [role=status]').text_content(),flush=True)
        page.screenshot(path=str(output/'picked.png'))
        assert not frame_requests,frame_requests
        assert bool(camera_requests)!=rtc_input,camera_requests
        browser.close()


if __name__=='__main__':
    main(probe)
