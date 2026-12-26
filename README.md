# Baobab

Faire tenir plus de choses dans la mémoire d'un PC. Trois outils, à utiliser ensemble ou séparément :

| Mémoire | Outil | Ce qu'il fait | Mesuré |
|---|---|---|---|
| **Mémoire vive (RAM)** | `baobab` | Compresse la RAM en direct ; un petit réseau de neurones choisit quoi compresser. | 16 Go de données tiennent dans 8 Go, et 32 Go dans 16 Go. |
| **Mémoire vidéo, modèles d'IA** | `vram/baobab-vram` | Compresse la mémoire de conversation (cache KV) des grands modèles, sur la carte graphique elle-même. | Cache réduit à un quart, 90 à 96 % des mots inchangés. |
| **Mémoire vidéo, jeux** | `jeux/` | Limite les textures des jeux, surtout Unreal Engine. | Textures d'une démo Unreal 4 : de 1 819 à 362 Mio. |

**État : prototype.** Développé et testé sous Linux, dans une machine virtuelle sans carte graphique : la mémoire est mesurée,
**la vitesse sur une vraie carte ne l'est pas**.

**Windows.** Les deux outils de mémoire vidéo existent aussi pour Windows. `windows/construire.sh` fabrique, depuis Linux, un dossier prêt à l'emploi : rien à
installer, deux fichiers à double-cliquer (discuter avec un modèle, alléger un jeu Unreal). Essayé avec Wine, qui imite Windows, pas encore sur
un vrai PC Windows.

## Mémoire vidéo : grands modèles d'IA

Un modèle d'IA garde en mémoire tout ce qu'il a lu. Pour Qwen3 8B et un texte de 32 768 jetons (environ 50 pages), cette mémoire prend
4,5 Gio, autant que le modèle. Baobab la ramène à 1,1 Gio : le total passe de 9,0 à 5,7 Gio, et tient dans une carte de 8 Gio.

[llama.cpp](https://github.com/ggml-org/llama.cpp), le logiciel sur lequel Baobab s'appuie, sait déjà compresser ce cache en 4 bits,
mais cela rend certains modèles inutilisables. Baobab apprend pour chaque modèle comment préparer ses données avant de les
compresser, et descend jusqu'à 3 bits :

| Mots inchangés | llama.cpp seul, 4 bits | Baobab, 4 bits | Baobab, 4 et 3 bits |
|---|---|---|---|
| *Taille du cache* | *28 %* | *28 %* | *24 %* |
| Qwen3 8B | 93,4 % | **96,2 %** | 95,1 % |
| Mistral 7B | 95,5 % | **96,8 %** | 95,7 % |
| Qwen2.5 7B | 7,7 % | **94,9 %** | 94,0 % |

**Exemple concret** : 40 codes secrets cachés dans environ 25 pages d'un livre, que le modèle doit retrouver. Qwen2.5 1.5B en retrouve 37 avec
le cache d'origine, **0 avec llama.cpp seul en 4 bits, 39 avec Baobab en 4 bits**. L'apport dépend du modèle : Qwen3 8B supporte déjà bien
les 4 bits de llama.cpp seul (39 sur 40, dans 12 pages) ; Baobab lui permet de descendre à 3 bits, un cache cinq fois plus petit que
l'original, en retrouvant les 40.

```sh
sudo apt install git cmake build-essential libvulkan-dev
python3 vram/baobab-vram installer                 # télécharge et compile llama.cpp avec le correctif, 10 à 20 min
python3 vram/baobab-vram calibrer modele.gguf      # une fois par modèle
python3 vram/baobab-vram plan modele.gguf          # ce qui tient dans votre carte
python3 vram/baobab-vram lancer modele.gguf        # discuter, dans le navigateur
```

Méthode, mesures sur huit modèles et limites : [docs/vram.md](docs/vram.md).

## Mémoire vidéo : jeux

Dans un gros jeu, une bonne part de la mémoire vidéo sert aux textures en très haute définition, utiles seulement de très près. Baobab les
limite, sans modifier le jeu. Sur un quartier de démonstration Unreal 4, garder les textures jusqu'à 1024 pixels fait passer la mémoire
vidéo d'environ 3,7 à 2,3 Gio, avec une image presque identique en 1280 × 720 (sauf de très près).

```sh
python3 jeux/baobab-unreal lister                  # jeux Unreal, sous Windows ou Linux
python3 jeux/baobab-unreal regler NOM --vram 8     # réglages pour une carte de 8 Gio
make jeux && make installer-jeux                   # couche Vulkan, Linux seulement
```

Jeux en solo seulement : certains anti-triche refusent ce genre de modification. Détails : [docs/jeux.md](docs/jeux.md).

## Mémoire vive (RAM)

Le noyau compresse (zram) ; un petit réseau de neurones, entraîné en continu sur la machine, choisit **quelles** pages compresser pendant
les montées de charge. Linux seulement.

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

**Avec 16 Go de RAM, 32 Go de données tiennent aussi**, sans rien régler. Un essai court par colonne, même scénario,
5 secondes d'utilisation :

| 32 Go de données dans 16 Go | zram seul | Baobab, IA |
|---|---|---|
| Remplir les 32 Go | 46,5 s | **37,0 s** |
| Revenir sur une application, moyenne de 4 bascules | 56 ms | 43 ms |
| Mémoire encore disponible | 86 Mo | 534 Mo |
| Processeur utilisé, en cœurs | **0,16** | 0,61 |

Un second essai avec Baobab a relu les 8 388 608 pages : toutes sont intactes. C'est assez pour dire que ça tient, pas pour juger la
fluidité. L'IA n'y prédit pas mieux que la règle simple ([docs/etude.md](docs/etude.md)).
Données brutes : [results/v2-32go.jsonl](results/v2-32go.jsonl).

À savoir avant d'y croire trop :

- **L'essentiel du gain vient de zram, pas de l'IA.** L'IA retire environ 20 % du temps de bascule, et coûte 0,2 cœur.
- **À 14 Go, Baobab est moins bon que zram seul** : 8,2 ms contre 5,6 ms (version 1). La version actuelle, corrigée
  pour n'agir que pendant les montées de charge, n'a été réessayée à 14 Go que sur un scénario : 12,1 ms contre 9,3 ms.
- **Le double de la RAM est la limite, pas une zone de confort** : avec 16 Go de données dans 8 Go, il ne restait que quelques dizaines de Mo
  disponibles. Au-delà de 32 Go dans 16 Go, rien n'a été essayé.
- Le taux (≈ 2,4) dépend du contenu. Photos, vidéos et données chiffrées ne se compressent pas.
- Le banc simule un bureau avec de vraies pages mémoire (Chromium, Node, Python) et 15 % de données incompressibles,
  mais les pages web et les gestes de l'utilisateur sont fabriqués. Trois scénarios, c'est peu.

L'étude de l'existant et de ce que l'IA apporte : [docs/etude.md](docs/etude.md).

### Utiliser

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

### Refaire les mesures

À faire sur une machine de test d'au moins 16 Go : les essais provoquent volontairement des manques de mémoire.

```sh
sudo study/corpus/capturer.sh /tmp/corpus
study/codecs /tmp/corpus/chromium.bin /tmp/corpus/node.bin /tmp/corpus/python.bin
sudo bench/matrice.sh /tmp/corpus/corpus.bin modeles/bureau.model results/essai.jsonl   # ~15 min
python3 bench/resume.py results/essai.jsonl

cp modeles/bureau.model /tmp/essai.model    # copie : un essai modifie le modèle
sudo env VERIF=100 bench/essai.sh ia 16384 32768 5 2 /tmp/corpus/corpus.bin /tmp/essai.model   # 32 Go dans 16 Go, 2 min
```
