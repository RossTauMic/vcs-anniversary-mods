"""
Builds plugins/lodlights.dat for lodlights.dll (Project2DFX-style LOD lights for GTA VCS PC).

For every map instance (IPL listed in Data/gta_vcs.dat) whose model has 2dfx light
effects (IDE "2dfx" section, type 0), the light offset is transformed into world space
with the instance transform, exactly like the game loader does (CFileLoader at
0xecb10: rotation of -2*acos(w) around axis (x, y, z), i.e. the conjugate quaternion).

Output (little endian):
  char[4] "VLL2", uint32 count,
  count x { float x, y, z; uint8 r, g, b, flash; float size; float coronaDist;
            float groundZ; float poolSize; float poolIntensity; }
  flash >= 0x80: traffic light, bit 2 = type 2, bits 0-1 = colour (0 green, 1 yellow, 2 red)
"""
import math
import os
import struct
import sys

def _game_dir():
    """Game folder: VCS_GAME_DIR, else the current folder, else two levels above this script."""
    for d in (os.environ.get("VCS_GAME_DIR"), os.getcwd(),
              os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")):
        if d and os.path.isfile(os.path.join(d, "gta_vcs.exe")):
            return os.path.abspath(d)
    sys.exit("gta_vcs.exe not found: run this from the game folder or set VCS_GAME_DIR")


GAME = _game_dir()
# flash types kept: 0 always on, 1 on at night, 3 flicker at night
KEEP_FLASH = {0, 1, 3}
# traffic lights (2dfx flash 12): effect index -> colour (0 green, 1 yellow, 2 red),
# as chosen by CTrafficLights::DisplayActualLight (0xc1540) for each model
TRAFFIC = {
    "mtraffic1": {0: 2, 1: 2, 2: 1, 3: 1, 4: 0, 5: 0},
    "mtraffic2": {0: 2, 3: 2, 1: 1, 4: 1, 2: 0, 5: 0},
}
TRAFFIC_RGB = {0: (0, 255, 70), 1: (255, 128, 0), 2: (255, 0, 0)}


def lines(path):
    with open(path, "r", encoding="latin-1") as f:
        for raw in f:
            s = raw.split("#", 1)[0].strip()
            if s and not s.startswith(";") and not s.startswith("//"):
                yield s


def sections(path):
    cur = None
    for s in lines(path):
        low = s.lower()
        if cur is None:
            cur = low.split()[0]
            continue
        if low == "end":
            cur = None
            continue
        yield cur, s


def find_case(path):
    """resolve a Windows-style path case-insensitively"""
    parts = path.replace("\\", "/").split("/")
    cur = GAME
    for p in parts:
        hit = None
        for n in os.listdir(cur):
            if n.lower() == p.lower():
                hit = n
                break
        if hit is None:
            return None
        cur = os.path.join(cur, hit)
    return cur


def rotate_conj(q, v):
    x, y, z, w = q
    n = math.sqrt(x * x + y * y + z * z + w * w) or 1.0
    x, y, z, w = -x / n, -y / n, -z / n, w / n  # conjugate
    # v' = v + 2w(u x v) + 2 u x (u x v)
    ux, uy, uz = x, y, z
    cx = uy * v[2] - uz * v[1]
    cy = uz * v[0] - ux * v[2]
    cz = ux * v[1] - uy * v[0]
    c2x = uy * cz - uz * cy
    c2y = uz * cx - ux * cz
    c2z = ux * cy - uy * cx
    return (v[0] + 2 * (w * cx + c2x), v[1] + 2 * (w * cy + c2y), v[2] + 2 * (w * cz + c2z))


def main():
    dat = find_case("Data/gta_vcs.dat")
    ides, ipls = [], []
    for s in lines(dat):
        tok = s.split(None, 1)
        if len(tok) != 2:
            continue
        kind, p = tok[0].upper(), tok[1].strip()
        if kind == "IDE":
            ides.append(p)
        elif kind == "IPL" and p.lower().endswith(".ipl"):
            ipls.append(p)
    extra = find_case("Data/default.ide")
    lights = {}  # model id -> list
    traffic_ids = {}  # model id -> colour table
    tfx = {}  # model id -> list of light offsets in file order
    for p in ides:
        fp = find_case(p)
        if not fp:
            print("missing", p)
            continue
        for sec, s in sections(fp):
            t = [x.strip() for x in s.split(",")]
            if sec in ("objs", "tobj") and len(t) > 2 and t[1].lower() in TRAFFIC:
                traffic_ids[int(t[0])] = TRAFFIC[t[1].lower()]
            if sec != "2dfx":
                continue
            if len(t) < 9 or int(float(t[8])) != 0 or len(t) < 20:
                continue
            mid = int(t[0])
            if int(float(t[16])) == 12:
                tfx.setdefault(mid, []).append((float(t[1]), float(t[2]), float(t[3]), float(t[13])))
                continue
            ox, oy, oz = float(t[1]), float(t[2]), float(t[3])
            r, g, b = int(t[4]), int(t[5]), int(t[6])
            dist, size, flash = float(t[11]), float(t[13]), int(float(t[16]))
            shad_size, shad_int = float(t[14]), float(t[15])
            if flash not in KEEP_FLASH or size <= 0.05:
                continue
            lights.setdefault(mid, []).append((ox, oy, oz, r, g, b, flash, size, dist, shad_size, shad_int))
    out = []
    used = {}
    for p in ipls:
        fp = find_case(p)
        if not fp:
            print("missing", p)
            continue
        for sec, s in sections(fp):
            if sec != "inst":
                continue
            t = [x.strip() for x in s.split(",")]
            if len(t) == 13:
                mid, area = int(t[0]), float(t[2])
                f = [float(v) for v in t[3:]]
            elif len(t) == 12:
                mid, area = int(t[0]), 0.0
                f = [float(v) for v in t[2:]]
            else:
                continue
            if area != 0:
                continue
            pos, q = f[0:3], f[6:10]
            if mid in traffic_ids and mid in tfx:
                fwd = rotate_conj(q, (0.0, 1.0, 0.0))
                ang = math.degrees(math.atan2(fwd[1], fwd[0])) % 360.0
                ttype = 1 if (60 < ang < 150 or 240 < ang < 330) else 2
                for idx, (ox, oy, oz, size) in enumerate(tfx[mid]):
                    col = traffic_ids[mid].get(idx)
                    if col is None:
                        continue
                    d = rotate_conj(q, (ox, oy, oz))
                    r, g, b = TRAFFIC_RGB[col]
                    flash = 0x80 | ((ttype - 1) << 2) | col
                    out.append((pos[0] + d[0], pos[1] + d[1], pos[2] + d[2], r, g, b, flash, size, 100.0, pos[2], 0.0, 0.0))
                    used[-mid] = used.get(-mid, 0) + 1
                continue
            if mid not in lights:
                continue
            for (ox, oy, oz, r, g, b, flash, size, dist, ss, si) in lights[mid]:
                d = rotate_conj(q, (ox, oy, oz))
                out.append((pos[0] + d[0], pos[1] + d[1], pos[2] + d[2], r, g, b, flash, size, dist, pos[2], ss, si))
                used[mid] = used.get(mid, 0) + 1
    # merge lights closer than 0.5 m (duplicated instances)
    seen, final = set(), []
    for L in out:
        k = (round(L[0] * 4), round(L[1] * 4), round(L[2] * 4), L[6])
        if k in seen:
            continue
        seen.add(k)
        final.append(L)
    dst = sys.argv[1] if len(sys.argv) > 1 else os.path.join(GAME, "plugins", "lodlights.dat")
    with open(dst, "wb") as f:
        f.write(b"VLL2" + struct.pack("<I", len(final)))
        for (x, y, z, r, g, b, flash, size, dist, gz, ss, si) in final:
            f.write(struct.pack("<fffBBBBfffff", x, y, z, r, g, b, flash, size, dist, gz, ss, si))
    print("models with lights:", len(lights), "instances used:", sum(used.values()), "lights:", len(final), "->", dst)
    top = sorted(used.items(), key=lambda kv: -kv[1])[:8]
    print("top models:", top)


if __name__ == "__main__":
    main()
