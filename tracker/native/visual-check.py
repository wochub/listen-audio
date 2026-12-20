import json
import math
import pathlib
import statistics
import subprocess
import threading
import time

folder = pathlib.Path(__file__).resolve().parent
exe = folder / "ListenAudioVisual.exe"
journal = folder / "visual-routes.txt"

def routes():
    return [json.loads(line) for line in subprocess.check_output([str(exe), "--routes"], text=True).splitlines()]

before = routes()
output = before[0]["default"]
process = subprocess.Popen([str(exe), "--run", str(folder / "testdata/DJgpt.fac"), output, str(journal)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
frames = []

def read():
    for line in process.stdout:
        message = json.loads(line)
        if message.get("type") == "audio" and message.get("active"):
            frames.append((time.monotonic(), message))

reader = threading.Thread(target=read, daemon=True)
reader.start()
try:
    time.sleep(15)
finally:
    process.stdin.write("quit\n")
    process.stdin.flush()
    try:
        process.wait(timeout=15)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()
        subprocess.run([str(exe), "--recover", str(folder / "testdata/DJgpt.fac"), output, str(journal)], check=True, capture_output=True)
reader.join(2)
assert process.returncode == 0, process.stderr.read()
assert len(frames) > 100, len(frames)
signal = [frame for _, frame in frames if frame["visualizer"]["rms"] > .0001]
assert signal, "No song signal was observed"
for _, frame in frames:
    visual = frame["visualizer"]
    assert len(visual["bands"]) == 64 and len(visual["waveform"]) == 256
    assert all(math.isfinite(value) and 0 <= value <= 1 for value in visual["bands"])
    assert all(math.isfinite(value) and -1 <= value <= 1 for value in visual["waveform"])
intervals = [1000 * (frames[i][0] - frames[i - 1][0]) for i in range(1, len(frames))]
after = routes()
assert before[0]["default"] == after[0]["default"]
assert before[1] == after[1]
assert not journal.exists()
last = frames[-1][1]
assert last["dropped"] == last["underruns"] == last["renderUnderruns"] == 0, last
result = {"pass": True, "frames": len(frames), "signalFrames": len(signal), "medianIntervalMs": statistics.median(intervals), "p95IntervalMs": sorted(intervals)[int(len(intervals) * .95)], "minRms": min(frame["visualizer"]["rms"] for frame in signal), "maxRms": max(frame["visualizer"]["rms"] for frame in signal), "minBandPeak": min(max(frame["visualizer"]["bands"]) for frame in signal), "maxBandPeak": max(max(frame["visualizer"]["bands"]) for frame in signal), "dropped": last["dropped"], "underruns": last["underruns"], "renderUnderruns": last["renderUnderruns"], "routesRestored": True, "defaultUnchanged": True}
(folder.parent / "verification/visual-signal.json").write_text(json.dumps(result, indent=2))
print(json.dumps(result))
