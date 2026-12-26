# Baobab

Compression de RAM en direct pour Linux. Le noyau compresse (zram) ; un petit réseau de neurones, entraîné en continu
sur la machine, choisit **quelles** pages compresser pendant les montées de charge.

**État : prototype.** Linux seulement (pas Windows ni macOS), testé dans une machine virtuelle, pas sur un PC de bureau réel.

## Résultat

Machine limitée à 8 Go de RAM (le reste est réservé, donc inutilisable), noyau 6.18, 4 cœurs, zram en lz4.

| | 8 Go sans compression | 8 Go + zram seul | 8 Go + Baobab |
|---|---|---|---|
| Données tenues en mémoire | 7,5 Go (processus tués à 8) | 16 Go (tués à 17) | 16 Go (17 non essayé) |

Avec **16 Go de données dans 8 Go** (moyenne de 3 scénarios absents de l'entraînement) :

| | zram seul | Baobab, règle simple (`--sans-ia`) | Baobab, IA | *Pour comparer : 12 Go de données, sans limite de RAM* |
|---|---|---|---|---|
| Revenir sur une application, moyenne | 34,7 ms | 29,2 ms | **27,6 ms** | 3,8 ms |
| … 95e centile | 77,9 ms | 70,2 ms | **55,0 ms** | 28,4 ms |
| Remplir les 16 Go | 25,9 s | **18,7 s** | 20,3 s | 2,9 s (12 Go) |
| Processeur utilisé, en cœurs | **0,11** | 0,31 | 0,31 | 0,02 |

Intégrité : les 4 194 304 pages relues après un essai à 16 Go sont intactes.

À savoir avant d'y croire trop :

- **L'essentiel du gain vient de zram, pas de l'IA.** L'IA retire environ 20 % du temps de bascule, et coûte 0,2 cœur.
- **À 14 Go, Baobab est moins bon que zram seul** : 8,2 ms contre 5,6 ms (version 1). La version actuelle, corrigée
  pour n'agir que pendant les montées de charge, n'a été réessayée à 14 Go que sur un scénario : 12,1 ms contre 9,3 ms.
- **16 Go est la limite, pas une zone de confort** : il ne restait que quelques dizaines de Mo disponibles.
- Le taux (≈ 2,4) dépend du contenu. Photos, vidéos et données chiffrées ne se compressent pas.
- Le banc simule un bureau avec de vraies pages mémoire (Chromium, Node, Python) et 15 % de données incompressibles,
  mais les pages web et les gestes de l'utilisateur sont fabriqués. Trois scénarios, c'est peu.

L'étude de l'existant et de ce que l'IA apporte : [docs/etude.md](docs/etude.md).

## Utiliser

Il faut un noyau avec zram et DAMON (`CONFIG_DAMON_SYSFS`, `CONFIG_DAMON_PADDR`), et root.

```sh
sudo apt install build-essential liblz4-dev libzstd-dev
make
sudo ./baobab setup --algo zstd        # ou lz4 ; zstd compresse mieux si le noyau le propose
cp modeles/bureau.model mon.model      # point de départ ; il s'adapte ensuite à la machine
sudo ./baobab run --modele mon.model &
sudo ./baobab status
sudo pkill -x baobab ; sudo ./baobab stop    # tout remettre comme avant
```

`setup` refuse de toucher à un zram déjà actif (cas de Fedora). `stop` échoue sans dégât s'il n'y a pas assez de
RAM pour tout décompresser. Baobab ne lit que 2 pages par bloc pour mesurer leur compressibilité ; rien ne sort de la machine.

## Refaire les mesures

À faire sur une machine de test d'au moins 16 Go : les essais provoquent volontairement des manques de mémoire.

```sh
sudo study/corpus/capturer.sh /tmp/corpus
study/codecs /tmp/corpus/chromium.bin /tmp/corpus/node.bin /tmp/corpus/python.bin
sudo bench/matrice.sh /tmp/corpus/corpus.bin modeles/bureau.model results/essai.jsonl   # ~15 min
python3 bench/resume.py results/essai.jsonl
```
