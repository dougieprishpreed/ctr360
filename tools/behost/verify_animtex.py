"""Walk every AnimTex chain of a cooked (big-endian) image the way the game does.

    python tools/behost/verify_animtex.py COOKED.bin SOURCE.bin LEVEL_AUDIT.json ENDIAN_AUDIT.json

cook_disc.py writes the two audit reports beside its output (*.level-audit.json,
*.endian-audit.json). Cooking keeps every byte in place, so the BIGFILE entry
table comes from the source disc and the entry data from the cooked image. Each
level chain (Level word 8) and each model header chain (ModelHeader +0x3C) must
reach the word that points back at its first entry with every numFrames sane.
An uncooked numFrames (10 -> 2560) sends CTR_CycleTex_LEV through level memory:
CTR Unlimited's level 23 had 68 entries and the cooker used to stop at 64.
Exit status 1 when any chain fails.
"""
import json
import struct
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ctr360'))
from iso_bigfile import IsoImage, BigFile
img, disc, lvl_audit, end_audit = sys.argv[1:5]
big = BigFile(IsoImage(disc)); iso = IsoImage(img)
def entry(ei):
    off, size = big.entries[ei]
    return iso.read(big.lba + off, size)
bad = []; chains = 0; entries_walked = 0; maxlen = 0
def walk(raw, atx, where):
    global chains, maxlen
    if atx == 0:
        return
    n = len(raw); cur = atx
    for k in range(4097):
        if 4 + cur + 12 > n:
            bad.append((where, k, 'past end')); return
        if struct.unpack_from('>I', raw, 4 + cur)[0] == atx:
            chains += 1; maxlen = max(maxlen, k); return
        nf = struct.unpack_from('>h', raw, 4 + cur + 4)[0]
        fs = struct.unpack_from('>h', raw, 4 + cur + 8)[0]
        if not (1 <= nf <= 1024) or not (0 <= fs <= 15):
            bad.append((where, k, 'nf %d fs %d' % (nf, fs))); return
        cur += 12 + nf * 4
    bad.append((where, 4097, 'no terminator'))
for e in json.load(open(lvl_audit))['entries']:
    raw = entry(e['entry']); entries_walked += 1
    walk(raw, struct.unpack_from('>I', raw, 12)[0], 'level %d' % e['entry'])
models = 0
for e in json.load(open(end_audit))['entries']:
    if 'models' not in e:
        continue
    raw = entry(e['entry'])
    for m in e['models']:
        mf = m['offset']
        nm = m['name'].encode()[:12]
        if raw[mf:mf + len(nm)] != nm and raw[mf + 4:mf + 4 + len(nm)] == nm:
            mf += 4
        hrel_base = 4
        nh = struct.unpack_from('>h', raw, mf + 0x12)[0]
        hrel = struct.unpack_from('>I', raw, mf + 0x14)[0]
        if not (0 <= nh <= 64) or hrel == 0:
            bad.append(('entry %d model %s' % (e['entry'], m['name']), -1, 'header nh %d hrel %#x' % (nh, hrel))); continue
        models += 1
        for h in range(nh):
            hf = hrel_base + hrel + h * 0x40
            walk(raw, struct.unpack_from('>I', raw, hf + 0x3C)[0], 'entry %d model %s hdr %d' % (e['entry'], m['name'], h))
print(img, 'levels', entries_walked, 'models', models, 'chains', chains, 'longest', maxlen, 'bad', len(bad))
import collections
print('  kinds', collections.Counter(b[2].split()[0] for b in bad))
for b in bad[:12]: print('  ', b)
sys.exit(1 if bad else 0)
