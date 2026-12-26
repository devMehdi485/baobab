#!/usr/bin/env python3
"""Apprend la calibration des clés à partir des moments collectés : apprendre_kv.py stats.bin sortie.bkv"""
import struct, sys
from array import array

def lire(chemin):
    A = {}
    with open(chemin, 'rb') as f:
        while (h := f.read(24)):
            il, est_k, d, H, n = struct.unpack('<4iq', h)
            m1 = array('d'); m1.frombytes(f.read(8*d*H)); m2 = array('d'); m2.frombytes(f.read(8*d*H))
            A[il, est_k] = (d, H, n, m1, m2)
    return A

def apprendre(A, eps=1e-2):
    """Le bruit ajouté aux scores vaut ~ somme(s²·var K) · somme(E[q²]/s²) : minimal pour s = (E[q²]/var K)^(1/4)."""
    for il in sorted({k[0] for k in A}):
        d, H, n, k1, k2 = A[il, 1]; _, Hq, nq, _, q2 = A[il, 0]
        mu, s = array('f'), array('f')
        for h in range(H):
            r = range(h*d, (h+1)*d)
            m = [k1[i]/n for i in r]; v = [max(0., k2[i]/n - x*x) for i, x in zip(r, m)]; q = [q2[i]/nq for i in r]
            ev, eq = eps*sum(v)/d, eps*sum(q)/d                 # plancher : évite de surestimer un canal rare
            mu.extend(m); s.extend(((b+eq)/(a+ev))**.25 for a, b in zip(v, q))
        yield il, d, H, mu, s

if __name__ == '__main__':
    n = 0
    with open(sys.argv[2], 'wb') as o:
        o.write(b'BAOKV01\0')
        for il, d, H, mu, s in apprendre(lire(sys.argv[1])):
            o.write(struct.pack('<3i', il, d, H)); mu.tofile(o); s.tofile(o); n += 1
    print(f'{n} couches -> {sys.argv[2]}')
