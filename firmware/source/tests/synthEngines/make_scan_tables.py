#!/usr/bin/env python3
# Snake Leg: generates the SCAN wavetables (core/synth/snakeleg/ScanTables.h).
# All tables are original: built here from simple shapes and harmonic recipes.
# 8 tables x 16 key waves x 6 band-limited levels x 128 samples, int16.
# Level l keeps harmonics up to kCap[l]; the engine picks the level from the note frequency.
# usage: make_scan_tables.py <out header>
import sys
import numpy as np

N = 128
KEYS = 16
CAPS = [60, 30, 15, 7, 3, 1]
H = 64  # harmonics we compute (1..63)
rng = np.random.default_rng(224)

def spec_from_time(f):
    t = np.arange(4096) / 4096
    x = f(t)
    X = np.fft.rfft(x) / 2048
    return X[:H]  # complex, index = harmonic number

def spec_from_amps(a, phase=None):
    X = np.zeros(H, complex)
    for n, v in a.items():
        if 1 <= n < H:
            p = 0 if phase is None else phase.get(n, 0)
            X[n] = -1j * v * np.exp(1j * p)  # sine phase
    return X

def saw(t): return 1 - 2 * (t % 1)
def square(t, w=0.5): return np.where((t % 1) < w, 1.0, -1.0)
def tri(t): t = t % 1; return np.where(t < 0.5, 4 * t - 1, 3 - 4 * t)

def lerp(a, b, x): return a * (1 - x) + b * x

def table_classic():
    keys = []
    for k in range(KEYS):
        x = k / 15
        if k < 4:   f = lambda t, m=k/3: lerp(np.sin(2*np.pi*t), tri(t - 0.25), m)
        elif k < 8: f = lambda t, m=(k-4)/3: lerp(tri(t - 0.25), saw(t + 0.5), m)
        elif k < 12: f = lambda t, m=(k-8)/3: lerp(saw(t + 0.5), square(t), m)
        else:       f = lambda t, w=0.5 - (k-12)/3*0.4: square(t, w)
        keys.append(spec_from_time(f))
    return keys

def table_glass():
    keys = []
    for k in range(KEYS):
        c = 2 + k * 2.6; w = 1.2 + k * 0.08
        a = {1: 0.6}
        for n in range(2, 60):
            v = np.exp(-((n - c) ** 2) / (2 * w * w))
            if n % 2 == 0: v *= 0.55
            if v > 1e-3: a[n] = a.get(n, 0) + v
        keys.append(spec_from_amps(a))
    return keys

def table_organ():
    bars = [1, 2, 3, 4, 6, 8, 10, 12, 16]
    regs = [[8,0,0,0,0,0,0,0,0],[8,8,0,0,0,0,0,0,0],[8,8,8,0,0,0,0,0,0],[8,6,8,4,0,0,0,0,0],
            [8,8,8,8,4,0,0,0,0],[8,4,6,8,6,4,0,0,0],[8,8,8,8,8,8,0,0,0],[6,8,4,8,6,8,4,0,0],
            [8,0,8,0,8,0,8,0,8],[8,8,0,8,0,6,0,8,0],[8,8,8,8,8,8,8,8,8],[4,8,6,8,8,8,6,8,8],
            [2,4,8,6,8,8,8,8,8],[8,3,8,3,8,3,8,3,8],[0,8,8,8,0,8,8,0,8],[0,4,8,8,8,8,8,8,8]]
    keys = []
    for r in regs:
        a = {}
        for b, lv in zip(bars, r):
            if lv: a[b] = a.get(b, 0) + 10 ** ((lv - 8) * 3 / 20)
        keys.append(spec_from_amps(a))
    return keys

def table_vocal():
    # formant centre frequencies (Hz) and gains for five vowel-like targets (original values)
    vow = [[(730,1.0),(1090,0.5),(2440,0.25)], [(530,1.0),(1840,0.45),(2480,0.3)],
           [(290,1.0),(2250,0.35),(2890,0.3)], [(570,1.0),(840,0.6),(2410,0.2)],
           [(300,1.0),(870,0.4),(2240,0.15)]]
    f0 = 130.0
    keys = []
    for k in range(KEYS):
        p = k / 15 * 4; i = min(3, int(p)); m = p - i
        fm = [(lerp(vow[i][j][0], vow[i+1][j][0], m), lerp(vow[i][j][1], vow[i+1][j][1], m)) for j in range(3)]
        a = {}
        for n in range(1, 60):
            fn = n * f0; v = 0
            for (F, g) in fm:
                bw = 60 + F * 0.06
                v += g / (1 + ((fn - F) / bw) ** 2)
            a[n] = v / n ** 0.3
        keys.append(spec_from_amps(a))
    return keys

def table_bell():
    parts = [1, 2, 3, 5, 7, 9, 12, 17, 23, 31, 41, 53]
    base = rng.uniform(0.3, 1.0, len(parts))
    keys = []
    for k in range(KEYS):
        x = k / 15
        a = {}
        for i, n in enumerate(parts):
            tilt = np.exp(-((i - x * 11) ** 2) / 8)
            a[n] = base[i] * (0.15 + tilt) / (1 + 0.04 * n * (1 - x))
        ph = {n: rng.uniform(0, 2 * np.pi) * 0.3 for n in parts}
        keys.append(spec_from_amps(a, ph))
    return keys

def table_pulse():
    return [spec_from_time(lambda t, w=0.5 - k / 15 * 0.47: square(t, w)) for k in range(KEYS)]

def table_sawmorph():
    keys = []
    for k in range(KEYS):
        r = 1 + k * 0.5  # hard-sync ratio 1..8.5
        keys.append(spec_from_time(lambda t, r=r: saw(t * r + 0.5) * (1 - 0.3 * t)))
    return keys

def table_digital():
    keys = []
    for k in range(KEYS):
        a = {}
        ph = {}
        dens = 0.25 + 0.6 * k / 15
        for n in range(1, 60):
            if n == 1 or rng.random() < dens:
                a[n] = rng.uniform(0.2, 1.0) / n ** (0.9 - 0.5 * k / 15)
                ph[n] = rng.choice([0, np.pi / 2, np.pi])
        keys.append(spec_from_amps(a, ph))
    return keys

TABLES = [('Classic', table_classic), ('Glass', table_glass), ('Organ', table_organ),
          ('Vocal', table_vocal), ('Bell', table_bell), ('Pulse Sweep', table_pulse),
          ('Saw Morph', table_sawmorph), ('Digital', table_digital)]

def render(X, cap):
    Y = np.zeros(N // 2 + 1, complex)
    Y[1:cap + 1] = X[1:cap + 1]
    return np.fft.irfft(Y * (N / 2), N)

data = np.zeros((len(TABLES), len(CAPS), KEYS, N))
for ti, (_, fn) in enumerate(TABLES):
    keys = fn()
    for ki, X in enumerate(keys):
        full = render(X, CAPS[0])
        scale = 1.0 / max(1e-9, np.abs(full).max())
        for li, cap in enumerate(CAPS):
            data[ti, li, ki] = render(X, cap) * scale
q = np.clip(np.round(data * 32000), -32767, 32767).astype(np.int16)

out = sys.argv[1]
with open(out, 'w') as f:
    f.write('#pragma once\n// Generated by tests/synthEngines/make_scan_tables.py - do not edit.\n')
    f.write('// SCAN wavetables (original): [table][level][key][sample], int16.\n#include <cstdint>\n\n')
    f.write('namespace polysynth::engines::scan\n{\n')
    f.write(f'constexpr int kTables = {len(TABLES)};\nconstexpr int kLevels = {len(CAPS)};\n')
    f.write(f'constexpr int kKeys = {KEYS};\nconstexpr int kLen = {N};\n')
    f.write('constexpr int kLevelCap[kLevels] = { ' + ', '.join(map(str, CAPS)) + ' };\n')
    f.write('constexpr const char* kTableNames[kTables] = { ' + ', '.join(f'"{n}"' for n, _ in TABLES) + ' };\n')
    f.write('alignas(4) const int16_t kWaves[kTables][kLevels][kKeys][kLen] = {\n')
    for ti in range(len(TABLES)):
        f.write(' {\n')
        for li in range(len(CAPS)):
            f.write('  {\n')
            for ki in range(KEYS):
                f.write('   {' + ','.join(str(v) for v in q[ti, li, ki]) + '},\n')
            f.write('  },\n')
        f.write(' },\n')
    f.write('};\n} // namespace polysynth::engines::scan\n')
print('wrote', out, q.nbytes, 'bytes of table data')
