"""Draws the BloodClip mark: a drop whose core is cut by a replay notch. Writes bloodclip.ico and logo.rgba."""
from PIL import Image, ImageDraw
import math, os
def mark(n, plate=True):
    S = 8; N = n * S; im = Image.new("RGBA", (N, N), (0, 0, 0, 0)); d = ImageDraw.Draw(im); u = N / 64
    if plate: d.rounded_rectangle((2*u, 2*u, 62*u, 62*u), 15*u, fill=(16, 17, 22, 255), outline=(39, 42, 52, 255), width=int(u))
    cx, cy, r = 32*u, 38*u, 14.5*u; tip = 9.5*u; pts = []           # drop = circle + tangents to the tip
    dist = cy - tip; a = math.acos(r / dist)
    for i in range(181):
        t = -math.pi/2 + a + (2*math.pi - 2*a) * i / 180; pts.append((cx + r*math.cos(t), cy + r*math.sin(t)))
    d.polygon([(cx, tip)] + pts, fill=(255, 54, 92, 255))
    k = 6.2*u; d.polygon([(cx - k*0.62, cy - k), (cx + k*1.05, cy), (cx - k*0.62, cy + k)], fill=(255, 255, 255, 255))  # play core
    return im.resize((n, n), Image.LANCZOS)
h = os.path.dirname(os.path.abspath(__file__)); sz = [16, 20, 24, 32, 40, 48, 64, 128, 256]; ims = [mark(s) for s in sz]
ims[-1].save(os.path.join(h, "bloodclip.ico"), sizes=[(s, s) for s in sz], append_images=ims[:-1])
ims[-1].save(os.path.join(h, "bloodclip.png")); open(os.path.join(h, "logo.rgba"), "wb").write(mark(96, False).tobytes())
