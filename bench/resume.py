#!/usr/bin/env python3
"""Résume un fichier .jsonl produit par matrice.sh"""
import json, sys, collections, statistics as st
g = collections.defaultdict(list); autres = []
for l in open(sys.argv[1]):
    d = json.loads(l)
    (g[(d.get('essai', 'fluidite'), d.get('config'))] if d.get('essai', 'fluidite') in ('fluidite', 'reference') and 'graine' in d and d.get('ok') and d.get('config') != 'journal' else autres).append(d)
k = ['total_mo', 'remplissage_s', 'bascule_moy_ms', 'bascule_p50_ms', 'bascule_p95_ms', 'action_p99_ms', 'action_max_ms', 'cpu_coeurs', 'pages_corrompues']
for c, r in g.items():
    print(*c, f'(n={len(r)})'); [print(f'   {x:18s} moyenne {st.mean(d[x] for d in r):8.2f}   ', [d[x] for d in r]) for x in k]
for d in autres: print({x: d[x] for x in d if x in ('essai','config','demande_mo','ok','mort_a_mo','graine','auc_ia','auc_age','stocke_mb','occupe_mb','ratio','cpu_pct','zram_occupe_mo_max','pages_verifiees','pages_corrompues','bascule_moy_ms','remplissage_s')})
