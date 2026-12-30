"""Writes assets/sounds/*.wav. A generated take named assets/sounds/src/<event>.mp3 wins over the built-in synthesis.
Every sound is trimmed, faded, high-passed and set to the same loudness."""
import math, pathlib, random, struct, subprocess, sys, wave
R = 48000; here = pathlib.Path(__file__).resolve().parent.parent / "assets/sounds"; random.seed(7)

def tone(f, at, dur, amp, decay, n):
    out = [0.0] * n
    for i in range(int(at * R), min(n, int((at + dur) * R))):
        t = i / R - at; out[i] = amp * math.exp(-t * decay) * min(1, t / 0.002) * (math.sin(2 * math.pi * f * t) + 0.25 * math.sin(2 * math.pi * f * 2.01 * t) * math.exp(-t * decay))
    return out
def click(at, amp, n, body=1900):  # filtered noise tick with a short wooden body
    out = [0.0] * n; y = 0.0
    for i in range(int(at * R), min(n, int((at + 0.03) * R))):
        t = i / R - at; y += 0.45 * (random.uniform(-1, 1) - y); out[i] = amp * (y * math.exp(-t * 420) + 0.6 * math.sin(2 * math.pi * body * t) * math.exp(-t * 260))
    return out
def mix(*tracks): return [sum(x) for x in zip(*tracks)]
def synth(ev):
    n = int(0.36 * R)
    return {
        "saved": lambda: mix(click(0, 0.8, n), tone(1318.5, 0.028, 0.3, 0.34, 17, n), tone(1975.5, 0.052, 0.28, 0.24, 20, n), tone(2637, 0.07, 0.2, 0.07, 26, n)),
        "failed": lambda: mix(click(0, 0.6, n, 900), tone(392, 0.02, 0.12, 0.5, 34, n), tone(329.6, 0.13, 0.2, 0.5, 26, n)),
        "started": lambda: mix(click(0, 0.7, n, 1400), tone(784, 0.03, 0.12, 0.3, 32, n), tone(1174.7, 0.09, 0.22, 0.3, 24, n)),
        "paused": lambda: mix(tone(1174.7, 0, 0.12, 0.3, 32, n), tone(784, 0.07, 0.22, 0.3, 24, n), click(0.075, 0.5, n, 1200)),
        "mic": lambda: mix(click(0, 0.9, int(0.14 * R), 1500), tone(620, 0.004, 0.12, 0.25, 60, int(0.14 * R))),
    }[ev]()
def decode(p):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(p), "-af", "highpass=f=90", "-ac", "1", "-ar", str(R), "-f", "f32le", "-"], capture_output=True, check=True).stdout
    return list(struct.unpack(f"<{len(raw) // 4}f", raw))
for ev in ("saved", "failed", "started", "paused", "mic"):
    src = here / "src" / f"{ev}.mp3"; x = decode(src) if src.exists() else synth(ev)
    peak = max(map(abs, x)); a = next(i for i, v in enumerate(x) if abs(v) > peak * 0.02); b = len(x) - next(i for i, v in enumerate(reversed(x)) if abs(v) > peak * 0.004)
    x = x[max(0, a - 48):b][:int(0.5 * R)]
    if ev == "mic" and not src.exists() and (here / "src" / "started.mp3").exists():  # same family: the click that opens "started"
        s = decode(here / "src" / "started.mp3"); pk = max(map(abs, s)); i0 = next(i for i, v in enumerate(s) if abs(v) > pk * 0.05); x = s[max(0, i0 - 48):i0 + int(0.09 * R)]
    f = min(len(x), int(0.03 * R))
    for i in range(f): x[-1 - i] *= i / f
    # Loudness from the loudest 50 ms, so short and long sounds feel equally strong. Peak stays under -3 dBFS.
    w = int(0.05 * R); e = max(math.sqrt(sum(v * v for v in x[i:i + w]) / w) for i in range(0, max(1, len(x) - w), w // 4)); g = min(0.16 / e, 0.7 / max(map(abs, x)))
    with wave.open(str(here / f"{ev}.wav"), "wb") as o: o.setnchannels(1); o.setsampwidth(2); o.setframerate(R); o.writeframes(b"".join(struct.pack("<h", int(v * g * 32767)) for v in x))
    print(ev, "generated" if src.exists() else "synthesized", f"{len(x) / R:.3f}s peak {max(map(abs, x)) * g:.2f}")
