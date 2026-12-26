#!/usr/bin/env python3
"""Copie les pages anonymes résidentes de processus vers un corpus (pages de 4 Kio).
usage: capture.py sortie.bin max_mo pid [pid...]   (root ; ne viser que ses propres processus)"""
import sys, struct, random
out, cap, pids = sys.argv[1], int(sys.argv[2]) << 20, sys.argv[3:]
chunks = []
for pid in pids:
    try:
        maps = open(f'/proc/{pid}/maps').read().splitlines()
        pm = open(f'/proc/{pid}/pagemap', 'rb', 0); mem = open(f'/proc/{pid}/mem', 'rb', 0)
    except OSError: continue
    for l in maps:
        f = l.split()
        if 'w' not in f[1] or 'p' not in f[1] or '[v' in l: continue
        a, b = (int(x, 16) for x in f[0].split('-'))
        for lo in range(a, b, 1 << 20):
            hi = min(b, lo + (1 << 20)); pm.seek(lo // 4096 * 8)
            data = b''
            for i, (e,) in enumerate(struct.iter_unpack('Q', pm.read((hi - lo) // 4096 * 8))):
                if e >> 63 and not (e >> 61) & 1:           # présente, anonyme
                    try: mem.seek(lo + i * 4096); data += mem.read(4096)
                    except OSError: pass
            if data: chunks.append(data)
random.Random(1).shuffle(chunks)                            # morceaux de 1 Mio, contigus en interne
n = 0
with open(out, 'wb') as o:
    for c in chunks:
        if n >= cap: break
        o.write(c); n += len(c)
print(out, n >> 20, 'Mio')
