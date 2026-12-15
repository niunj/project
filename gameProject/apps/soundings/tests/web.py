"""Run after tools/web.py. Optional arguments are local unencrypted .000 cells."""
import sys
from pathlib import Path
from playwright.sync_api import sync_playwright

root = Path(__file__).resolve().parents[1]
with sync_playwright() as pw:
    browser = pw.chromium.launch(channel="chrome", headless=True)
    for mobile in (False,True):
        page=browser.new_page(viewport={"width":390 if mobile else 1280,"height":820 if mobile else 800},has_touch=mobile,offline=True)
        errors=[]
        page.on("pageerror",lambda e:errors.append(str(e)))
        page.on("console",lambda msg:print("console",msg.text[:300]) if msg.type=="error" else None)
        page.goto((root/"dist/Soundings.html").as_uri())
        page.wait_for_function("document.querySelector('#name').textContent==='Silver Bay'",timeout=8000)
        page.screenshot(path="/tmp/snd-web-"+str(mobile)+".png")
        page.locator("#night").click()
        page.wait_for_function("!busy && !queue.length")
        assert page.locator("body").get_attribute("class")=="dark"
        if mobile: page.locator("#toggle").tap()
        page.locator("#layers input").first.click()
        page.wait_for_function("!busy && !queue.length")
        assert not page.locator("#layers input").first.is_checked()
        if mobile: page.locator("#toggle").tap()
        page.locator("#plus").click()
        page.wait_for_function("!busy && !queue.length")
        page.locator("canvas").click(position={"x":135,"y":230})
        page.locator("#hit").wait_for(state="visible")
        page.locator("#file").set_input_files(dict(name="bad.000",mimeType="application/octet-stream",buffer=b"garbage"))
        page.locator("#error").wait_for(state="visible")
        assert page.locator("#name").inner_text()=="Silver Bay"
        page.locator("#night").click()
        if mobile:page.locator("#toggle").tap()
        page.locator("#layers input").first.click()
        if mobile:page.locator("#toggle").tap()
        for f in sys.argv[1:]:
            page.locator("#file").set_input_files(f)
            page.wait_for_function("s=>document.querySelector('#name').textContent===s",arg=Path(f).name,timeout=6000)
            print(mobile,f,page.locator("#meta").text_content())
            if not mobile:page.screenshot(path="/tmp/snd-"+Path(f).stem+".png")
        samples=root/"build/samples"
        if (samples/"10100AA_X01SW.000").exists():
            for ext in ("000","001","002","003","004","005"):
                page.locator("#file").set_input_files(samples/("10100AA_X01SW."+ext))
                page.wait_for_function("n=>document.querySelector('#notice').textContent.endsWith('更新 '+n) && document.querySelector('#name').textContent==='10100AA_X01SW.000'",arg=int(ext),timeout=6000)
            for prefix,kind in [("102US","S-102"),("104US","S-104"),("111US","S-111"),("1242C","S-124")]:
                file=next(samples.glob(prefix+"*"))
                page.locator("#file").set_input_files(file)
                page.wait_for_function("k=>document.querySelector('#meta').textContent.startsWith(k)||!document.querySelector('#error').hidden",arg=kind,timeout=15000)
                assert page.locator("#error").is_hidden(),page.locator("#error").text_content()
                if kind in ["S-104","S-111"]:
                    page.locator("#timeline input").press("End")
                    page.wait_for_function("document.querySelector('#timeline span').textContent.includes('720/720')", timeout=5000)
                print(mobile,kind,page.locator("#meta").text_content(),flush=True)
                if not mobile:page.screenshot(path="/tmp/snd2/"+kind+".png")
        assert not errors,errors
        page.close()
    browser.close()
