# Grab a screenshot from the player over USB serial (firmware command `$`).
# usage: python tools/screenshot.py COM9 out.png [keys...]   keys: text, \n, \t, "wait:SEC"
# needs: pip install pyserial pillow
import serial, sys, time, re
from PIL import Image
port, out = sys.argv[1], sys.argv[2]
s = serial.Serial(); s.port = port; s.baudrate = 115200; s.timeout = 0.05; s.write_timeout = 1
s.dtr = False; s.rts = False; s.open(); s.dtr = True
def drain(t):
    end = time.time() + t
    while time.time() < end: s.read(65536)
drain(0.3)
for a in sys.argv[3:]:
    if a.startswith("wait:"): drain(float(a[5:])); continue
    for ch in a.encode().decode("unicode_escape").encode("latin-1"):
        s.write(bytes([ch])); s.flush(); drain(0.08)
drain(0.5)
s.write(b"$"); s.flush()
buf = b""; end = time.time() + 15
while time.time() < end and b"SHOT END" not in buf:
    buf += s.read(65536)
txt = buf.decode("latin-1")
m = re.search(r"SHOT BEGIN (\d+) (\d+)", txt)
W, H = int(m[1]), int(m[2])
img = Image.new("RGB", (W, H))
lines = txt[m.end():].splitlines()
i = 0; areas = 0
while i < len(lines):
    am = re.match(r"SHOT AREA (\d+) (\d+) (\d+) (\d+)", lines[i].strip())
    if not am: i += 1; continue
    x0, y0, w, h = map(int, am.groups()); areas += 1
    for y in range(h):
        row = lines[i + 1 + y].strip()
        for x in range(w):
            v = int(row[x*4:x*4+4], 16)
            img.putpixel((x0 + x, y0 + y), (((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31))
    i += 1 + h
img.save(out)
print(f"{out}: {W}x{H}, {areas} blocks")
