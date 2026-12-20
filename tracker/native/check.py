import json
import math
import os
from pathlib import Path
import re
import subprocess
import threading
import time

folder = Path(__file__).resolve().parent
exe = folder / os.environ.get("LISTEN_AUDIO_BINARY", "ListenAudio.exe")
preset = folder / "testdata/DJgpt.fac"
journal = folder / "check-routes.txt"

def inspect():
    return [json.loads(line) for line in subprocess.check_output([str(exe), "--routes"], text=True).splitlines()]

before = inspect()
device = before[0]["default"]
assert not next(output["fx"] for output in before[0]["outputs"] if output["id"] == device)
process = subprocess.Popen([str(exe), "--run", str(preset), device, str(journal)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
messages = []
started = time.monotonic()

def read():
    for line in process.stdout:
        message = json.loads(line)
        message["elapsed"] = round(time.monotonic() - started, 3)
        messages.append(message)

reader = threading.Thread(target=read, daemon=True)
reader.start()
try:
    time.sleep(float(os.environ.get("LISTEN_AUDIO_SECONDS", "15")))
    process.stdin.write("power 0\n")
    process.stdin.flush()
    time.sleep(.5)
    process.stdin.write("power 1\ngain 0 3.5\neffect 0 4.2\nreset\n")
    process.stdin.flush()
    time.sleep(.5)
    process.stdin.write("stop\n")
    process.stdin.flush()
    process.wait(timeout=15)
finally:
    if process.poll() is None:
        process.kill()
        process.wait()
        subprocess.run([str(exe), "--recover", str(preset), device, str(journal)], check=True, capture_output=True)
reader.join(2)
trace = folder.parent / "verification"
trace.mkdir(exist_ok=True)
(trace / "native-trace.json").write_text(json.dumps(messages))
errors = process.stderr.read()
assert process.returncode == 0, (process.returncode, messages[-1:], errors)
frames = [message for message in messages if message["type"] == "audio" and message["active"]]
assert len(frames) >= 15, len(frames)
assert all(frame["capture"] == "spotify-process-tree" and frame["routed"] > 0 for frame in frames)
assert all(frame["eventDriven"] and frame["mmcss"] for frame in frames)
assert any(not frame["processing"] for frame in frames)
assert any(frame["processing"] for frame in frames)
assert all(math.isfinite(value) and 0 <= value <= 1 for frame in frames for value in frame["bands"])
original = preset.read_text()
frequencies = [float(value) for value in re.findall(r"([\d.]+): CF", original)]
gains = [float(value) for value in re.findall(r"(-?[\d.]+): Boost/Cut", original)]
presets = [message for message in messages if message["type"] == "preset"]
assert len(presets) >= 2
for settings in presets:
    assert len(settings["bands"]) == len(frequencies) == 10
    for band, frequency, gain in zip(settings["bands"], frequencies, gains):
        assert abs(band["frequency"] - frequency) < .01, (band, frequency)
        assert abs(band["gain"] - gain) < .01, (band, gain)
after = inspect()
assert before[0]["default"] == after[0]["default"]
assert before[1] == after[1], (before[1], after[1])
assert not journal.exists()
assert frames[-1]["dropped"] == 0, frames[-1]
assert frames[-1]["underruns"] == 0, frames[-1]
assert frames[-1]["renderUnderruns"] == 0, frames[-1]
assert max(frame["queuedMs"] + frame["paddingMs"] for frame in frames) <= 120
result = {"pass": True, "frames": len(frames), "capture": "Spotify process tree only", "preset": presets[0], "restoredRoutes": True, "defaultUnchanged": True, "droppedFrames": frames[-1]["dropped"], "underruns": frames[-1]["underruns"], "renderUnderruns": frames[-1]["renderUnderruns"], "maxBufferedMs": max(frame["queuedMs"] + frame["paddingMs"] for frame in frames), "eventDriven": True, "mmcss": True, "signalObserved": any(value > .002 for frame in frames for value in frame["bands"]), "checks": ["native DSP starts", "original DJgpt frequencies and gains", "real finite spectrum", "bypass and enable", "reset preset", "original routes restored", "system default unchanged", "no buffer underruns or dropped frames", "event-driven scheduling", "Windows audio priority", "bounded latency"]}
output = folder.parent / "verification"
output.mkdir(exist_ok=True)
(output / "native-result.json").write_text(json.dumps(result, indent=2))
print(json.dumps(result))
