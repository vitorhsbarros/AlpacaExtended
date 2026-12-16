#!/usr/bin/env python3
# Snake Leg: generates the LAYR attack transients and loops (core/synth/snakeleg/LayrTables.h).
# Every sound here is original and synthesized from scratch in this script (additive partials,
# filtered noise, a plucked-string model). No sampled or ROM data is used.
#
# One-shots: short attacks, kShotLen samples at 44.1 kHz, pitched at kRefHz (played back faster
# or slower with the note, like a sample).
# Loops: kLoopLen samples that loop seamlessly; pitched loops hold a whole number of cycles of
# kRefHz, so they also follow the keyboard.
# usage: make_layr_tables.py <out header>
import sys
import numpy as np

SR = 44100
PERIOD = 168                 # samples per cycle at the reference pitch
REF = SR / PERIOD            # 262.5 Hz (C4 + 5 cents)
SHOT = 15360                 # 0.35 s
LOOP = PERIOD * 48           # 8064 samples, 0.18 s
rng = np.random.default_rng(50)
t = np.arange(SHOT) / SR

def norm(x, peak=0.95):
    return x * (peak / max(1e-9, np.max(np.abs(x))))

def fade_out(x, ms=40):
    n = int(SR * ms / 1000)
    x = x.copy()
    x[-n:] *= np.linspace(1, 0, n) ** 2
    return x

def onepole_lp(x, fc):
    a = np.exp(-2 * np.pi * fc / SR)
    y = np.zeros_like(x); z = 0.0
    for i, v in enumerate(x):
        z = (1 - a) * v + a * z; y[i] = z
    return y

def bandnoise(n, lo, hi):
    X = np.fft.rfft(rng.standard_normal(n))
    f = np.fft.rfftfreq(n, 1 / SR)
    X[(f < lo) | (f > hi)] = 0
    return np.fft.irfft(X, n)

def partials(spec):
    # spec: list of (ratio, amp, decay seconds)
    y = np.zeros(SHOT)
    for r, a, d in spec:
        if r * REF < SR * 0.45:
            y += a * np.sin(2 * np.pi * r * REF * t + rng.uniform(0, 6.28)) * np.exp(-t / d)
    return y

def click(ms, lo, hi, amp):
    n = int(SR * ms / 1000)
    c = np.zeros(SHOT)
    c[:n] = bandnoise(n, lo, hi) * np.exp(-np.arange(n) / (n / 4))
    return amp * c / max(1e-9, np.max(np.abs(c)))

# ---- one-shots ----
def strike():  # struck metal bar: stretched, inharmonic overtones that die quickly
    return partials([(1, 1.0, 0.25), (2.76, 0.7, 0.12), (5.40, 0.5, 0.06), (8.93, 0.35, 0.035),
                     (13.34, 0.25, 0.02), (4.07, 0.3, 0.09)]) + click(4, 3000, 12000, 0.6)

def glass():   # thin glass: high, close overtones that beat against each other
    return partials([(1, 0.6, 0.3), (3.01, 0.8, 0.18), (3.04, 0.6, 0.18), (6.2, 0.5, 0.08),
                     (9.1, 0.4, 0.05), (12.6, 0.3, 0.03)]) + click(2, 6000, 16000, 0.4)

def chime():   # small tuned chime: long-ish, sparse partials
    return partials([(1, 1.0, 0.35), (2.0, 0.25, 0.3), (3.0, 0.2, 0.2), (4.2, 0.5, 0.15),
                     (5.4, 0.3, 0.1), (6.8, 0.2, 0.06)])

def breath():  # breath puff: noise swell with a soft vowel-like hump
    n = bandnoise(SHOT, 400, 9000)
    env = (1 - np.exp(-t / 0.025)) * np.exp(-t / 0.09)
    hump = 0.5 * onepole_lp(n, 1800) * 3 + 0.5 * n
    return hump * env

def chiff():   # pipe chiff: a quick burst of pitched noise around the low harmonics
    y = np.zeros(SHOT)
    nz = rng.standard_normal(SHOT)
    for h, a in [(1, 1.0), (2, 0.7), (3, 0.5), (4, 0.3)]:
        f = h * REF; bw = 60.0
        # resonator: two-pole band-pass
        r = np.exp(-np.pi * bw / SR); c = 2 * r * np.cos(2 * np.pi * f / SR)
        z1 = z2 = 0.0; out = np.zeros(SHOT)
        for i in range(SHOT):
            v = nz[i] + c * z1 - r * r * z2; z2 = z1; z1 = v; out[i] = v
        y += a * out / np.max(np.abs(out))
    return y * (1 - np.exp(-t / 0.004)) * np.exp(-t / 0.05)

def pluck():   # plucked string (simple delay-line string model)
    L = PERIOD
    buf = rng.uniform(-1, 1, L); buf = onepole_lp(np.tile(buf, 2), 6000)[L:]
    y = np.zeros(SHOT); p = 0
    for i in range(SHOT):
        y[i] = buf[p]; nxt = (p + 1) % L
        buf[p] = 0.996 * 0.5 * (buf[p] + buf[nxt]); p = nxt
    return y

def mallet():  # soft mallet on a wooden bar: fundamental + tuned 4th harmonic + knock
    return partials([(1, 1.0, 0.3), (3.93, 0.45, 0.06), (9.2, 0.15, 0.015)]) + click(6, 200, 3000, 0.5)

def spark():   # bright digital-sounding metallic burst (two-operator FM, inharmonic ratio)
    env = np.exp(-t / 0.07)
    mod = np.sin(2 * np.pi * REF * 3.53 * t) * 4.5 * np.exp(-t / 0.05)
    return np.sin(2 * np.pi * REF * t + mod) * env + click(2, 5000, 15000, 0.3)

SHOTS = [("Strike", strike), ("Glass", glass), ("Chime", chime), ("Breath", breath),
         ("Chiff", chiff), ("Pluck", pluck), ("Mallet", mallet), ("Spark", spark)]

# ---- loops (built in the frequency domain so they loop without a seam) ----
lf = np.fft.rfftfreq(LOOP, 1 / SR)
binsPerHarm = LOOP // PERIOD  # 48

def loop_from(amp_fn, width_bins):
    # Narrow bands of random-phase noise around each harmonic: pitched, but breathy/moving.
    X = np.zeros(len(lf), complex)
    for h in range(1, int(SR * 0.45 / REF)):
        a = amp_fn(h, h * REF)
        if a <= 0: continue
        c = h * binsPerHarm
        for k in range(-width_bins, width_bins + 1):
            b = c + k
            if 0 < b < len(lf):
                w = np.exp(-(k / max(0.5, width_bins / 2)) ** 2)
                X[b] += a * w * np.exp(1j * rng.uniform(0, 6.283))
    return np.fft.irfft(X, LOOP)

def air():     # airy, breathy tone: soft harmonics smeared into narrow noise bands, gentle top
    return loop_from(lambda h, f: (0.6 if h == 1 else 1.0) * np.exp(-f / 2200) / h ** 0.8, 3)

def vox():     # soft "ooh/aah" vowel: harmonic comb through two formant humps
    def a(h, f):
        return (np.exp(-((f - 600) / 250) ** 2) + 0.6 * np.exp(-((f - 1100) / 300) ** 2) +
                0.25 * np.exp(-((f - 2600) / 500) ** 2) + 0.15) / h ** 0.7
    return loop_from(a, 2)

def shimmer(): # high, sparkly overtones that slowly shift inside the loop
    return loop_from(lambda h, f: (1.0 / h ** 0.3) * (1 if f > 1500 else 0.2) * np.exp(-f / 9000), 3)

def noise():   # plain bright noise (not pitched; follows the key only by its speed)
    X = np.fft.rfft(rng.standard_normal(LOOP)); X[lf < 30] = 0
    return np.fft.irfft(X, LOOP)

LOOPS = [("Air", air), ("Vox", vox), ("Shimmer", shimmer), ("Noise", noise)]

def to_i16(x): return np.clip(np.round(x * 32767), -32767, 32767).astype(int)

def emit(f, name, arr):
    f.write(f" {{ // {name}\n")
    for i in range(0, len(arr), 24):
        f.write("  " + ",".join(str(v) for v in arr[i:i + 24]) + ",\n")
    f.write(" },\n")

def main():
    out = sys.argv[1]
    shots = [to_i16(norm(fade_out(fn()))) for _, fn in SHOTS]
    loops = [to_i16(norm(fn(), 0.9)) for _, fn in LOOPS]
    with open(out, "w") as f:
        f.write("#pragma once\n// Generated by tests/synthEngines/make_layr_tables.py - do not edit.\n")
        f.write("// LAYR attack one-shots and loops, all synthesized in that script (no sampled data). int16.\n")
        f.write("#include <cstdint>\n\nnamespace polysynth::engines::layr\n{\n")
        f.write(f"constexpr float kRefHz = {REF:.6f}f; // pitch of the tables\n")
        f.write(f"constexpr int kShots = {len(SHOTS)};\nconstexpr int kShotLen = {SHOT};\n")
        f.write(f"constexpr int kLoops = {len(LOOPS)};\nconstexpr int kLoopLen = {LOOP};\n")
        f.write("constexpr const char* kShotNames[kShots] = { " + ", ".join(f'"{n}"' for n, _ in SHOTS) + " };\n")
        f.write("constexpr const char* kLoopNames[kLoops] = { " + ", ".join(f'"{n}"' for n, _ in LOOPS) + " };\n")
        f.write("alignas(4) const int16_t kShotData[kShots][kShotLen] = {\n")
        for (n, _), a in zip(SHOTS, shots): emit(f, n, a)
        f.write("};\nalignas(4) const int16_t kLoopData[kLoops][kLoopLen] = {\n")
        for (n, _), a in zip(LOOPS, loops): emit(f, n, a)
        f.write("};\n} // namespace polysynth::engines::layr\n")
    print(f"{out}: {(len(SHOTS) * SHOT + len(LOOPS) * LOOP) * 2 / 1024:.0f} KB of tables")

if __name__ == "__main__":
    main()
