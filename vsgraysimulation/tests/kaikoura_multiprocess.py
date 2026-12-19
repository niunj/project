"""Compare isolated and shared GPU submissions on two matched cameras."""
import concurrent.futures
import hashlib
import json
import math
import os
import signal
import subprocess
import time
from urllib.request import Request, urlopen
import psutil
from native_kaikoura_service import main, Client, wait

def probe(url, out):
    clients = [Client(url), Client(url)]
    initial = clients[0].request("/scheduler")["resources"]
    shared = "VSGRAYSIM_ISOLATED_VIEW_GPU" not in os.environ
    paths, tokens = [], ["", ""]
    project = dict(project_id="kaikoura", published_revision_id="initial")
    video = bool(os.getenv("VERIFY_NVENC_IPC"))
    matched = bool(os.getenv("VERIFY_MATCHED_CAMERAS"))
    split = bool(os.getenv("VERIFY_VIEW_SPLIT"))
    nearby = bool(os.getenv("VERIFY_NEARBY_VIEWS"))
    if nearby:
        assert shared and video and not matched and not split
    if split:
        assert matched and video and shared
    def paired(rev):
        return matched and not (split and 15 <= rev <= 26)
    if video:
        project["video"] = "h264"
    def pose(i, rev):
        if nearby:
            return dict(preset="scene", yaw_deg=12+rev*.25+i*.08, input_revision=rev)
        return dict(preset="scene", yaw_deg=(1 if i or paired(rev) else -1)*(12+rev*.25), input_revision=rev)
    def capture(i, rev):
        start = time.monotonic()
        c = clients[i]
        if rev>1:
            c.request(paths[i]+"/camera", pose(i,rev), method="PUT", expected=204)
        while time.monotonic()-start < 100:
            headers={"X-Client-Id":c.id,"X-Wait-For-Frame":"1"}
            if tokens[i]:
                headers["X-After-Frame"]=tokens[i]
            with urlopen(Request(c.origin+paths[i]+"/frame",headers=headers),timeout=10) as r:
                data=r.read()
                if r.status!=200:
                    continue
                h=r.headers
                tokens[i]=h["X-Frame-Token"]
                if int(h["X-Camera-Revision"])!=rev:
                    continue
                assert h["X-Render-Backend"]=="native_voxel" and h["X-Sim-Tick"]=="0"
                if video:
                    direct="VSGRAYSIM_HOST_VIDEO" not in os.environ
                    assert data.startswith(b"\0\0\0\1\x67") and h.get_content_type()=="video/h264", h
                    assert h["X-Video-Path"]==("vulkan-fd" if direct else "host"), h
                    assert int(h["X-Host-Readback-Bytes"])==(0 if direct else 1440*900*4), h
                else:
                    assert data[:2]==b"\xff\xd8"
                row=dict(serial=int(h["X-Native-Frame"]),gpu=float(h["X-Gpu-Ms"]),readback=float(h["X-Render-Readback-Ms"]),
                         camera_ms=(time.monotonic()-start)*1000,token=tokens[i],sha=hashlib.sha256(data).hexdigest())
                if video:
                    row.update(encode_ms=float(h["X-Encode-Ms"]), host_bytes=int(h["X-Host-Readback-Bytes"]),
                               path=h["X-Video-Path"], packet_bytes=len(data))
                if rev==8:
                    suffix="h264" if video else "jpg"
                    (out/f"camera-{i}.{suffix}").write_bytes(data)
                return row
        raise TimeoutError(paths[i])
    gpu_log=(out/"gpu.csv").open("w")
    gpu=subprocess.Popen(["nvidia-smi","--query-gpu=memory.used,utilization.gpu","--format=csv,noheader,nounits","-lms","250"],stdout=gpu_log)
    def renderers():
        return [p for p in psutil.Process().children(recursive=True) if "vsgraysim_web" in p.name()]
    try:
        start=time.monotonic()
        for i,c in enumerate(clients):
            paths.append("/views/"+c.request("/views",dict(**project,camera=pose(i,1)),expected=201)["view_id"])
        def cpu_ns():
            # Linux process clocks include every thread. Sample only the render
            # owner and encoders, not the client or the HTTP control service.
            return sum(time.clock_gettime_ns((~p.pid << 3) | 2) for p in workers)
        # An instrumented driver can exceed worker deadlines over a full route.
        # Short runs are diagnostics only, never eligible for the ABBA report.
        frames=int(os.environ.get("VERIFY_VIEW_FRAMES","30"))
        if not 1<=frames<=30 or (frames!=30 and (split or os.getenv("VERIFY_RENDER_RECOVERY"))):
            raise ValueError("use 1..30 frames, 30 for split/recovery")
        samples=[]
        shared_work=[]
        with concurrent.futures.ThreadPoolExecutor(2) as pool:
            for rev in range(1,9+frames):
                if rev>=9:
                    cpu_start=cpu_ns()
                if frames<30:
                    # Under Vulkan instrumentation the second camera may take
                    # longer than the 15 s idle lease. Keep a completed peer
                    # alive by reading its latest output without changing pose.
                    futures=[pool.submit(capture,i,rev) for i in range(2)]
                    while True:
                        done,pending=concurrent.futures.wait(futures,timeout=5)
                        if not pending:
                            break
                        for i,future in enumerate(futures):
                            if future in done:
                                future.result()
                                c=clients[i]
                                with urlopen(Request(c.origin+paths[i]+"/frame",
                                                     headers={"X-Client-Id":c.id}),timeout=10) as r:
                                    r.read()
                    pair=[f.result() for f in futures]
                else:
                    pair=list(pool.map(lambda i:capture(i,rev),range(2)))
                if rev>=9:
                    cpu_ms=(cpu_ns()-cpu_start)*1e-6
                assert pair[0]["token"] != pair[1]["token"]
                if not paired(rev):
                    assert pair[0]["sha"]!=pair[1]["sha"]
                    if shared:
                        assert pair[0]["serial"]!=pair[1]["serial"]
                elif shared and pair[0]["serial"]==pair[1]["serial"]:
                    assert pair[0]["gpu"]==pair[1]["gpu"]
                if nearby:
                    views=clients[0].request("/scheduler")["renderers"]
                    shared_work.append([v.get("residency",{}) for v in views])
                if split and rev in (12, 23, 36):
                    owners = [v["gpu_owner"] for v in clients[0].request("/scheduler")["renderers"]]
                    assert len(owners)==2 and all(o["shared_scene_output"]==paired(rev) for o in owners), owners
                    assert (owners[0]["submissions"]==owners[1]["submissions"])==paired(rev), owners
                if rev==1:
                    first=time.monotonic()-start
                    workers=sorted(renderers(),key=lambda p:"--gpu-owner" in p.cmdline())
                    assert len(workers)==2+int(shared), [(p.pid,p.cmdline()) for p in workers]
                if rev==8:
                    began=time.monotonic()
                    for p in workers:
                        p.cpu_percent()
                if rev>=9:
                    samples.append(dict(frames=pair,cpu_ms=cpu_ms,rss=[p.memory_info().rss for p in workers]))
        elapsed=time.monotonic()-began
        cpu=[p.cpu_percent() for p in workers]
        status=clients[0].request("/scheduler")
        (out/"scheduler.json").write_text(json.dumps(status,indent=2))
        if nearby:
            (out/"reuse.json").write_text(json.dumps(shared_work,indent=2))
            assert any(v.get("earth_graph_hit") for pair in shared_work for v in pair)
        (out/"frames.json").write_text(json.dumps(samples,indent=2))
        def p95(xs):
            return sorted(xs)[math.ceil(.95*len(xs))-1]
        report=dict(first_pair_s=first,seconds=elapsed,frames_per_view=len(samples),cpu_pct=cpu,
            peak_rss_mib=[max(s["rss"][i] for s in samples)/2**20 for i in range(len(workers))],
            p95=[{k:p95([s["frames"][i][k] for s in samples]) for k in ("gpu","readback","camera_ms")} for i in range(2)])
        if video:
            for i in range(2):
                report["p95"][i]["encode_ms"]=p95([s["frames"][i]["encode_ms"] for s in samples])
        report["matched_cameras"]=matched
        report["mode"]="shared" if shared else "isolated"
        report["pids"]=[p.pid for p in workers]
        views=status["renderers"]
        residents={p["pid"]:p["gpu_bytes"] for v in views for p in (v,v.get("gpu_owner",v)) if p["gpu_bytes"] is not None}
        report["gpu_process_mib"]={pid:used/2**20 for pid,used in residents.items()}
        report["peak_total_rss_mib"]=max(sum(s["rss"]) for s in samples)/2**20
        report["cpu_core_pct"]=sum(cpu)
        if shared:
            assert {v["gpu_owner"]["pid"] for v in views}=={workers[-1].pid}
            assert len({v["gpu_owner"]["slot"] for v in views})==2
            assert all(not v["residency"]["solid_fallback_objects"] for v in views)
            assert all(v["residency"]["solid_pages_reused"]>0 for v in views)
            assert all(v["residency"]["solid_pages_uploaded"]==0 for v in views)
            owners=[v["gpu_owner"] for v in views]
            combined=all(o.get("shared_scene_output",False) for o in owners)
            assert not combined or (matched and video)
            assert len({o["submissions"] for o in owners})==(1 if combined else 2)
            report["shared_pairs"]=sum(s["frames"][0]["serial"]==s["frames"][1]["serial"] for s in samples)
        print(report,flush=True)
        if os.getenv("VERIFY_RENDER_RECOVERY"):
            pid=workers[0].pid
            assert any(w["pid"]==pid and w["transport"]=="memfd" for w in status["renderers"])
            os.kill(pid,signal.SIGKILL)
            time.sleep(.4)
            with concurrent.futures.ThreadPoolExecutor(2) as pool:
                fresh=list(pool.map(lambda i:capture(i,39),range(2)))
            after=clients[0].request("/scheduler")
            assert len(renderers())==len(workers) and pid not in [p.pid for p in renderers()]
            assert sum(f["token"].split("/")[0]!=s["token"].split("/")[0] for f,s in zip(fresh,samples[-1]["frames"]))==1
            report["recovery"]=after["renderers"]
            print("recovery ok",flush=True)
            current={p.pid for p in renderers()}
            clients[0].request(paths[0],method="DELETE",expected=204)
            assert sum(w["parked"] for w in clients[1].request("/scheduler")["renderers"])==1
            info=clients[0].request("/views",dict(**project,camera=pose(0,40)),expected=201)
            assert info["resumed"] and paths[0]!="/views/"+info["view_id"]
            paths[0]="/views/"+info["view_id"]
            tokens[0]=""
            capture(0,40)
            assert current=={p.pid for p in renderers()}
            report["reused"]=True
            if shared:
                owner=workers[-1].pid
                assert owner in current
                epochs=[token.split("/")[0] for token in tokens]
                os.kill(owner,signal.SIGKILL)
                time.sleep(.45)
                with concurrent.futures.ThreadPoolExecutor(2) as pool:
                    pair=list(pool.map(lambda i:capture(i,41),range(2)))
                assert all(row["token"].split("/")[0]!=epoch for row,epoch in zip(pair,epochs))
                assert set(p.pid for p in renderers()) & current == current-{owner}
                if not paired(41):
                    assert pair[0]["sha"]!=pair[1]["sha"] and pair[0]["serial"]!=pair[1]["serial"]
                elif pair[0]["serial"]==pair[1]["serial"]:
                    assert pair[0]["gpu"]==pair[1]["gpu"]
                report["gpu_recovered"]=True
    finally:
        gpu.terminate()
        gpu.wait()
        gpu_log.close()
        for c in clients:
            c.close()
    observer=Client(url)
    try:
        def released():
            result=observer.request("/scheduler")
            return result["resources"] if not result["renderers"] and not renderers() else None
        final=wait(released,timeout=25)
        report["released"]={key:final[key] for key in ("cpu_reserved","ram_reserved_mib","gpu_reserved_mib")}
        assert all(value==initial[key] for key,value in report["released"].items())
    finally:
        observer.close()
    report["gpu_device_peak_mib"]=max(int(line.split(",")[0]) for line in (out/"gpu.csv").read_text().splitlines() if line.strip())
    (out/"summary.json").write_text(json.dumps(report,indent=2))

if __name__=="__main__":
    main(probe)
