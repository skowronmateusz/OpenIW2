#!/bin/sh
# The Enhanced graphics depth of field while aiming, end to end (docs/render-enhanced.md "Depth of field while aiming"): an ADS shot
# with r_enhDOF 2 against the same shot with it off. The eye is focused on the front sight, so
#   - the front sight (a small box on the crosshair) keeps its edge contrast,
#   - the near weapon (receiver, bolt, hand: a box below it) loses most of it,
#   - the far scene (a band of distant buildings at the horizon) keeps it: the target stays readable.
# The edge contrast is the sum of the luminance steps between neighbouring pixels in the box. Three weapons (a bolt-action rifle, a
# submachine gun, a pistol); boxes for 960x540 shots, the same view and sway in both shots of a pair (the shots are deterministic).
#   iw2view_dof.sh <iw2view> <main-dir> <mp map, e.g. mp/mp_toujane>
set -u
VIEW=$1 MAIN=$2 MAP=$3
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
fail() { echo "FAIL: $*"; for f in "$TMP"/*.out; do echo "--- $f"; grep -v '^\[script\]' "$f" | tail -8; done; exit 1; }

shot() { # shot <name> <weapon> <dof> <cvar options...>
  name=$1 weapon=$2 dof=$3; shift 3
  IW2_SHOT_SCRIPT="0:weapon=$weapon,0.1:ads+" IW2_SHOT_SECONDS=3 IW2_MP_AUTOJOIN=1 "$VIEW" "$MAIN" "$MAP" --home "$TMP/home" --god --no-audio --no-intro \
    --size 960x540 --sim-seconds 4 --cvar r_enhanced=1 "$@" --cvar "r_enhDOF=$dof" --shot "$TMP/${name}_$dof.png" >"$TMP/${name}_$dof.out" 2>&1 \
    || fail "$name dof $dof: iw2view exited with $?"
  grep -q "^shot-script t=.* weapon $weapon .* ads 1\$" "$TMP/${name}_$dof.out" || fail "$name dof $dof: not aiming down the sights"
}
# Weapons with TAA; then the rifle with MetalFX upscaling; and without TAA (and in the low preset, which has none) the option is ignored.
for w in kar98k_mp mp40_mp colt_mp; do
  for d in 0 2; do shot $w $w $d --cvar r_enhTAA=1 --cvar r_enhMetalFX=0 --cvar r_enhRenderScale=1; done
done
for d in 0 2; do
  shot notaa kar98k_mp $d --cvar r_enhTAA=0
  shot low kar98k_mp $d --cvar r_enhPreset=0
  shot mfx kar98k_mp $d --cvar r_enhTAA=1 --cvar r_enhMetalFX=1 --cvar r_enhRenderScale=0.67 --cvar r_enhDynRes=0
done

cmp -s "$TMP/notaa_0.png" "$TMP/notaa_2.png" || fail "no TAA: the depth of field changed the picture (needs TAA, docs/render-enhanced.md)"
cmp -s "$TMP/low_0.png" "$TMP/low_2.png" || fail "low preset: the depth of field changed the picture (needs TAA)"

python3 -I - "$TMP" <<'PY' || fail "depth of field blur placement"
import sys, zlib, struct

def load(path):
    d = open(path, 'rb').read()[8:]
    i = 0
    idat = b''
    while i < len(d):
        n, = struct.unpack('>I', d[i:i + 4])
        t, c = d[i + 4:i + 8], d[i + 8:i + 8 + n]
        i += 12 + n
        if t == b'IHDR':
            w, h, bd, ct = struct.unpack('>IIBB', c[:10])
        elif t == b'IDAT':
            idat += c
    assert bd == 8 and ct in (2, 6), 'unsupported PNG'
    bpp = 4 if ct == 6 else 3
    raw = zlib.decompress(idat)
    st = w * bpp
    rows, prev, p = [], bytearray(st), 0
    for y in range(h):
        ft = raw[p]
        line = bytearray(raw[p + 1:p + 1 + st])
        p += 1 + st
        for x in range(st):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if ft == 1: line[x] = (line[x] + a) & 255
            elif ft == 2: line[x] = (line[x] + b) & 255
            elif ft == 3: line[x] = (line[x] + (a + b) // 2) & 255
            elif ft == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else (b if pb <= pc else c))) & 255
        rows.append(line)
        prev = line
    return w, h, bpp, rows

def energy(im, box):
    w, h, bpp, rows = im
    x0, x1, y0, y1 = box
    def lum(x, y):
        r = rows[y]
        return 0.299 * r[x * bpp] + 0.587 * r[x * bpp + 1] + 0.114 * r[x * bpp + 2]
    e = 0.0
    for y in range(y0, y1):
        for x in range(x0, x1):
            e += abs(lum(x + 1, y) - lum(x, y)) + abs(lum(x, y + 1) - lum(x, y))
    return e

tmp = sys.argv[1]
FRONT = (468, 492, 254, 272)   # the sight on the crosshair
FAR = (150, 440, 240, 300)     # distant buildings at the horizon
NEAR = {'kar98k_mp': (410, 560, 330, 430), 'mp40_mp': (420, 540, 330, 430), 'colt_mp': (430, 560, 400, 500)}
bad = []
for w, name in (('kar98k_mp', 'kar98k_mp'), ('mp40_mp', 'mp40_mp'), ('colt_mp', 'colt_mp'), ('kar98k_mp', 'mfx')):
    off, on = load('%s/%s_0.png' % (tmp, name)), load('%s/%s_2.png' % (tmp, name))
    assert off[0] == 960 and off[1] == 540
    ratio = lambda box: energy(on, box) / max(energy(off, box), 1e-9)
    near, far = ratio(NEAR[w]), ratio(FAR)
    print('%s (%s): near weapon %.2f (blurred: at most 0.50), far scene %.2f (sharp: at least 0.95)' % (w, name, near, far), end='')
    if near > 0.50: bad.append('%s: near weapon not blurred' % name)
    if far < 0.95: bad.append('%s: far scene blurred' % name)
    if w != 'colt_mp':  # the pistol's sight is on the slide, whose box also holds the nearer, blurred slide
        front = ratio(FRONT)
        print(', front sight %.2f (sharp: at least 0.90)' % front)
        if front < 0.90: bad.append('%s: front sight blurred' % name)
    else:
        print()
if bad:
    print('\n'.join(bad))
    sys.exit(1)
PY
echo "iw2view depth of field: ok"
