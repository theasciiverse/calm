#!/usr/bin/env python3
"""Records the catalog preview at 100x30 with hub/tools/castrec.py: five
flights of the tour (calm -place P -tour, in half blocks in a pty), each
from one place to the next in a different fractal: the Mandelbulb, the
Mandelbox, the Menger sponge, a quaternion Julia set and the Sierpinski
tetrahedron. Each flight is cut at its length and the five are joined;
Calm redraws the whole screen every frame, so the result is re-encoded at
15 fps (asciiverse/cast-cap-fps.py), which keeps it under the 25 MiB a site file may be. About 19 s.

  asciiverse/record-preview.py ./calm asciiverse/calm.cast   (from the repo root)
"""
import json, os, subprocess, sys, tempfile

FLIGHTS = [("10-heart", 5.5), ("22-lanterns", 5.0), ("31-tunnel", 5.0),
           ("41-ribbons", 5.0), ("51-chamber", 5.0)]
here = os.path.dirname(os.path.abspath(__file__))
binary, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
castrec = os.path.join(here, "../../../hub/tools/castrec.py")
tmp = tempfile.mkdtemp()
joined = os.path.join(tmp, "joined.cast")
head, events = None, []
for i, (place, secs) in enumerate(FLIGHTS):
    raw = os.path.join(tmp, f"{i}.cast")
    subprocess.run([sys.executable, castrec, raw, os.path.dirname(binary), f"w{secs + 0.5}",
                    "--", binary, "-place", place, "-tour", "-blitter", "half"], check=True)
    lines = open(raw).read().splitlines()
    head = head or lines[0]
    t = 0.0
    for l in lines[1:]:
        e = json.loads(l)
        # asciicast v3: times are intervals; keep output up to the cut
        if t + e[0] > secs:
            break
        t += e[0]
        if e[1] == "o":
            events.append(e)
with open(joined, "w") as f:
    f.write(head + "\n")
    for e in events:
        f.write(json.dumps(e) + "\n")
subprocess.run([sys.executable, os.path.join(here, "cast-cap-fps.py"), joined, out, "15"], check=True)
for n in os.listdir(tmp):
    os.remove(os.path.join(tmp, n))
os.rmdir(tmp)
print(out, os.path.getsize(out) // 1024, "KB")
