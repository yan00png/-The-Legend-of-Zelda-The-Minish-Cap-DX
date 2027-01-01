#!/usr/bin/env python3
"""Gera port/ps2/ps2_song_table.h: songId -> posição do SongHeader no ROM USA.

Mesma fonte de dados do backend do PC (assets/sounds.json + port/port_song_midi_table.inc),
mas calculada uma vez, em tempo de build, em vez de interpretar 100 KB de JSON no console.
Uso: tools/gen_song_offsets.py <raiz-do-picori> [tmc.gba]   (o ROM é opcional: só valida os offsets)
"""
import json, re, struct, sys

root = sys.argv[1]
rom = open(sys.argv[2], 'rb').read() if len(sys.argv) > 2 else None

# 1) enum de IDs (include/sound.h): valores sequenciais com "= N" explícito quando houver
src = open(f'{root}/include/sound.h').read()
body = src[src.index('typedef enum {'):]
body = body[:body.index('}')]
ids, nxt = {}, 0
for line in body.splitlines()[1:]:
    line = line.split('//')[0].strip().rstrip(',')
    if not line:
        continue
    m = re.match(r'(\w+)\s*(?:=\s*(\w+))?$', line)
    if not m:
        continue
    if m.group(2):
        nxt = int(m.group(2), 0)
    ids[m.group(1)] = nxt
    nxt += 1
last = ids['SFX_221']

# 2) id -> rótulo
labels = {}
for m in re.finditer(r'\[(\w+)\]\s*=\s*"([^"]+)"', open(f'{root}/port/port_song_midi_table.inc').read()):
    labels[ids[m.group(1)]] = m.group(2)

# 3) rótulo -> posição do header (variante USA = base, sem rebase)
pos = {}
for e in json.load(open(f'{root}/assets/sounds.json')):
    if 'path' not in e:
        continue
    if 'variants' in e and 'USA' not in e['variants']:
        continue
    start = e['starts'].get('USA') if 'starts' in e else e.get('start')
    hdr = e.get('options', {}).get('headerOffset')
    if start is None or hdr is None:
        continue
    pos[e['path'][len('sounds/'):-len('.bin')]] = start + hdr

table = [0] * (last + 1)
missing = []
for i in range(last + 1):
    lab = labels.get(i)
    if lab in pos:
        table[i] = pos[lab]
    elif lab:
        missing.append((i, lab))

bad = 0
if rom:
    for i, p in enumerate(table):
        if not p:
            continue
        n, _, _, _ = rom[p:p + 4]
        vg = struct.unpack_from('<I', rom, p + 4)[0]
        tr = struct.unpack_from('<%dI' % n, rom, p + 8) if 1 <= n <= 16 else ()
        ok = 1 <= n <= 16 and 0x08000000 <= vg < 0x09000000 and all(0x08000000 <= t < 0x09000000 for t in tr)
        if not ok:
            bad += 1
            print('header suspeito: id', i, labels.get(i), hex(p), file=sys.stderr)

print('/* Gerado por tools/gen_song_offsets.py (ROM USA). NÃO editar à mão. */')
print('#ifndef PS2_SONG_TABLE_H\n#define PS2_SONG_TABLE_H\n#include <stdint.h>')
print(f'#define PS2_SONG_COUNT {last + 1}')
print('/* songId -> posição (offset no ROM) do SongHeader; 0 = id sem música */')
print('static const uint32_t kPs2SongHeaderPos[PS2_SONG_COUNT] = {')
for i in range(0, last + 1, 8):
    print('    ' + ' '.join(f'0x{p:X},' for p in table[i:i + 8]))
print('};\n#endif')
print(f'songs com offset: {sum(1 for p in table if p)}/{last + 1}; sem offset (rótulo ausente no JSON): {len(missing)}; headers suspeitos: {bad}', file=sys.stderr)
for i, lab in missing[:10]:
    print('  sem offset:', i, lab, file=sys.stderr)
