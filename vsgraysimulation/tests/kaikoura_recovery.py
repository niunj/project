"""Kill only this probe's private simulator. Verify checkpoint, lease and queue isolation."""
import json
import os
import signal
import time
from native_kaikoura_service import main, Client, wait

def probe(url, output):
    client=Client(url)
    project=dict(project_id="kaikoura",published_revision_id="initial")
    def complete(job):
        def check():
            row=client.request("/jobs/"+job["job_id"])
            if row["state"]=="failed":
                raise RuntimeError(row)
            return row if row["state"]=="succeeded" else None
        return wait(check,timeout=120,tick=client.renew)
    try:
        run=client.request("/runs",project,expected=202)
        path="/runs/"+run["run_id"]
        complete(run)
        before=client.request(path)
        queued=client.request("/runs",project,expected=202)
        scheduler=client.request("/scheduler")
        assert [w["run_id"] for w in scheduler["waiting"]]==[queued["run_id"]]
        client.request("/runs/"+queued["run_id"],method="DELETE",expected=204)
        clock=client.lease(run,"run_control")
        client.lease(run,"world")
        time.sleep(.6)
        command=dict(expected_generation_id=run["generation_id"],control_lease_id=clock)
        complete(client.request(path+"/commands",dict(**command,command="step",expected_tick="0"),expected=202))
        assert client.request(path)["tick"]==1
        assert before["pid"]==scheduler["workers"][0]["pid"] and before["pid"]>1
        os.kill(before["pid"],signal.SIGKILL)
        wait(lambda: client.request(path)["state"]=="fault")
        assert client.request("/scheduler")["workers"]==[]
        again=client.request(path+"/commands",dict(**command,command="recover"),expected=202)
        client.leases.clear()
        complete(again)
        recovered=client.request(path)
        assert recovered["pid"]!=before["pid"] and recovered["generation_id"]!=before["generation_id"]
        assert recovered["recovered"] and recovered["tick"]==1 and recovered["state"]=="paused"
        client.request(path+"/commands",dict(**command,command="play"),expected=409)
        report=dict(old=before["pid"],new=recovered["pid"],tick=recovered["tick"],
                    state=recovered["state"],recovered=True,queue_cancelled=True,stale_rejected=True)
        (output/"recovery.json").write_text(json.dumps(report,indent=2))
        print(report)
    finally:
        client.close()

if __name__=="__main__":
    os.environ["VSGRAYSIM_WORLD_WORKERS"]="1"
    main(probe)
