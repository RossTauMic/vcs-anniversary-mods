"""Generate a 'neon Vice City' timecyc from the original VCS 20th AE files.

Usage:  python -I make_neon_timecyc.py <original_dir> <output_dir>
Reads TIMECYC.DAT (56 fields/line) and TIMECYCPSP.DAT (52 fields/line) from
<original_dir> and writes neon versions to <output_dir>. Comments and
whitespace layout are preserved; only numeric colour fields change.
"""
import os
import re
import sys

WEATHERS = ["SUNNY", "CLOUDY", "RAINY", "FOGGY", "EXTRASUNNY", "HURRICANE", "EXTRACOLOURS", "ULTRASUNNY"]
# How strongly each weather is pushed toward the neon palette (0 = untouched).
WEIGHT = {"SUNNY": 0.5, "CLOUDY": 0.35, "RAINY": 0.25, "FOGGY": 0.25,
          "EXTRASUNNY": 0.55, "HURRICANE": 0.2, "EXTRACOLOURS": 0.0, "ULTRASUNNY": 0.85}

# Field layouts (start index of each RGB group).
LAYOUT = {
    56: dict(amb=[0, 3, 6, 9], dir=12, top=15, bot=18, core=21, corona=24,
             low=38, topcl=41, botcl=44, blur=47, water=50),
    52: dict(amb=[0, 3, 6, 9], dir=12, top=15, bot=18, core=21, corona=24,
             low=36, topcl=39, botcl=42, blur=45, water=48),
}

N, D, Y = "night", "dusk", "day"
# Target colours per key hour (wraps around midnight).
KEY = {
    "top":    {0: (22, 6, 52), 4: (24, 8, 58), 5: (70, 40, 120), 6: (115, 80, 170), 7: (90, 140, 215),
               9: (45, 140, 235), 12: (35, 130, 240), 16: (50, 130, 235), 18: (110, 80, 200),
               19: (125, 50, 170), 20: (70, 20, 125), 21: (36, 8, 80), 23: (22, 6, 52)},
    "bot":    {0: (105, 18, 100), 4: (110, 25, 110), 5: (220, 90, 140), 6: (255, 125, 115), 7: (255, 175, 160),
               9: (210, 220, 245), 12: (170, 220, 250), 16: (225, 205, 220), 18: (255, 135, 95),
               19: (255, 80, 125), 20: (205, 35, 145), 21: (150, 25, 125), 23: (105, 18, 100)},
    "core":   {0: None, 5: (255, 150, 90), 7: (255, 210, 150), 9: (255, 240, 200), 16: (255, 235, 190),
               18: (255, 140, 60), 19: (255, 110, 70), 20: None},
    "corona": {0: None, 5: (255, 90, 130), 7: (255, 150, 120), 9: (255, 200, 150), 16: (255, 190, 140),
               18: (255, 80, 110), 19: (255, 60, 130), 20: None},
    "low":    {0: (120, 30, 115), 5: (240, 110, 140), 7: (255, 190, 190), 9: (255, 240, 245), 16: (255, 230, 235),
               18: (255, 120, 120), 19: (255, 80, 140), 20: (170, 40, 140), 23: (120, 30, 115)},
    "topcl":  {0: (80, 25, 115), 5: (230, 150, 170), 7: (255, 225, 230), 9: (250, 245, 255), 16: (255, 240, 250),
               18: (255, 155, 135), 19: (240, 110, 170), 20: (120, 40, 140), 23: (80, 25, 115)},
    "botcl":  {0: (50, 12, 85), 5: (190, 90, 140), 7: (225, 200, 225), 9: (205, 205, 235), 16: (215, 200, 225),
               18: (210, 85, 120), 19: (180, 50, 140), 20: (90, 20, 110), 23: (50, 12, 85)},
    "water":  {0: (8, 55, 85), 5: (70, 80, 140), 7: (40, 140, 170), 9: (35, 170, 190), 16: (40, 165, 185),
               18: (90, 90, 150), 19: (90, 50, 140), 20: (25, 50, 100), 23: (8, 55, 85)},
    "blur":   {0: None, 12: None},  # screen colour filter: keep the original (was tinting everything purple)
}
# Multiplicative tints for lighting (keeps the original brightness curve).
TINT = {
    "amb": {0: (1.0, 0.95, 1.08), 5: (1.04, 0.97, 1.03), 7: (1.02, 1.0, 1.01), 12: (1.02, 1.0, 1.0),
            17: (1.02, 0.99, 1.0), 19: (1.06, 0.96, 1.01), 21: (1.0, 0.95, 1.08), 23: (1.0, 0.95, 1.08)},
    "dir": {0: (0.98, 0.94, 1.08), 5: (1.06, 0.96, 0.98), 7: (1.02, 1.0, 1.0), 17: (1.02, 1.0, 1.0),
            19: (1.08, 0.94, 0.94), 21: (0.98, 0.94, 1.08), 23: (0.98, 0.94, 1.08)},
}
SATURATE = 1.0  # extra saturation on sky / clouds / water

# Minimum far clip (view distance, metres) per weather. Fog/rain keep their haze.
FARCLIP_MIN = {"SUNNY": 2400.0, "CLOUDY": 2000.0, "RAINY": 900.0, "FOGGY": 0.0,
               "EXTRASUNNY": 2600.0, "HURRICANE": 0.0, "EXTRACOLOURS": 0.0, "ULTRASUNNY": 2600.0}
FARCLIP_IDX = 33
FOGSTART_IDX = 34
# Project2DFX "ViewDistance": extra view distance (metres) added to far clip and fog start.
VIEW_ADD = {"SUNNY": 800.0, "CLOUDY": 600.0, "RAINY": 300.0, "FOGGY": 0.0,
            "EXTRASUNNY": 800.0, "HURRICANE": 0.0, "EXTRACOLOURS": 300.0, "ULTRASUNNY": 800.0}
FARCLIP_MAX = 3400.0


def interp(keys, hour):
    """Linear interpolation over key hours with wrap-around. None = keep original."""
    hs = sorted(keys)
    for i, h0 in enumerate(hs):
        h1 = hs[(i + 1) % len(hs)]
        span = (h1 - h0) % 24 or 24
        if (hour - h0) % 24 < span:
            a, b = keys[h0], keys[h1]
            t = ((hour - h0) % 24) / span
            if a is None or b is None:
                if a is None and b is None:
                    return None, 0.0
                # fade in/out of an untouched segment
                c = b if a is None else a
                w = t if a is None else 1 - t
                return c, w
            return tuple(a[k] + (b[k] - a[k]) * t for k in range(len(a))), 1.0
    raise AssertionError


def saturate(rgb, s):
    g = sum(rgb) / 3
    return [g + (c - g) * s for c in rgb]


def clamp(v):
    return max(0, min(255, int(round(v))))


def process_line(tokens, hour, weight, lay):
    vals = [float(t) for t in tokens]
    if weight <= 0:
        return vals
    for name in ("top", "bot", "core", "corona", "low", "topcl", "botcl", "water", "blur"):
        i = lay[name]
        target, w = interp(KEY[name], hour)
        if target is None:
            continue
        w *= weight
        orig = vals[i:i + 3]
        new = [o + (t - o) * w for o, t in zip(orig, target)]
        if name in ("top", "bot", "low", "topcl", "botcl", "water"):
            new = saturate(new, 1 + (SATURATE - 1) * weight)
        vals[i:i + 3] = [clamp(c) for c in new]
    for name, idxs in (("amb", lay["amb"]), ("dir", [lay["dir"]])):
        tint, _ = interp(TINT[name], hour)
        tint = [1 + (t - 1) * weight for t in tint]
        for i in idxs:
            vals[i:i + 3] = [clamp(vals[i + k] * tint[k]) for k in range(3)]
    return vals


def fmt(orig_tok, v):
    return ("%d" % int(v)) if "." not in orig_tok else orig_tok


def convert(src, dst):
    out, idx = [], 0
    with open(src, encoding="latin1", newline="") as f:
        lines = f.read().split("\n")
    for line in lines:
        s = line.strip()
        if not s or s.startswith("//"):
            out.append(line)
            continue
        parts = re.split(r"(\s+)", line)
        toks = [p for p in parts if p and not p.isspace()]
        lay = LAYOUT[len(toks)]
        weather, hour = WEATHERS[idx // 24], idx % 24
        vals = process_line(toks, hour, WEIGHT[weather], lay)
        if vals[FARCLIP_IDX] < FARCLIP_MIN[weather]:
            vals[FARCLIP_IDX] = FARCLIP_MIN[weather]
            toks[FARCLIP_IDX] = "%.1f" % FARCLIP_MIN[weather]
        add = VIEW_ADD[weather]
        if add > 0:
            vals[FARCLIP_IDX] = min(vals[FARCLIP_IDX] + add, FARCLIP_MAX)
            vals[FOGSTART_IDX] = min(vals[FOGSTART_IDX] + add, vals[FARCLIP_IDX] - 50.0)
            for i in (FARCLIP_IDX, FOGSTART_IDX):
                toks[i] = ("%.1f" % vals[i]) if "." in toks[i] else ("%d" % int(vals[i]))
        it = iter(zip(toks, vals))
        rebuilt = []
        for p in parts:
            if p and not p.isspace():
                t, v = next(it)
                rebuilt.append(fmt(t, v))
            else:
                rebuilt.append(p)
        out.append("".join(rebuilt))
        idx += 1
    assert idx == 192, idx
    with open(dst, "w", encoding="latin1", newline="") as f:
        f.write("\n".join(out))
    print("wrote", dst, idx, "lines")


if __name__ == "__main__":
    src_dir, dst_dir = sys.argv[1], sys.argv[2]
    os.makedirs(dst_dir, exist_ok=True)
    for name in ("TIMECYC.DAT", "TIMECYCPSP.DAT"):
        convert(os.path.join(src_dir, name), os.path.join(dst_dir, name))
