# L'existant, et ce que l'IA apporte vraiment

## 1. Ce qui existe

| | Principe | À retenir |
|---|---|---|
| **zram** (Linux) | Un disque de swap compressé, en RAM. | Algorithmes au choix, dictionnaire zstd possible, recompression des pages froides avec un algorithme plus fort [1]. Activé d'office dans Fedora [2]. |
| **zswap** (Linux) | Un cache compressé devant le vrai swap. | Quand il est plein, les pages les plus anciennes partent sur disque [3]. Demande donc un swap sur disque. |
| **Windows 10/11** | Les pages destinées au fichier d'échange sont d'abord compressées en RAM [4]. | Déjà actif : un PC Windows de 8 Go en profite déjà. |
| **macOS** (depuis 10.9) | Compresse les pages les moins récemment utilisées. | Apple annonce « environ la moitié » de la taille [5]. |
| **Google** (g-swap) | Compression proactive des pages froides, avec réglages choisis par apprentissage automatique. | En production depuis 2016 ; accès en 6 µs [6]. |
| **Meta** (TMO) | Compression proactive guidée par les ralentissements mesurés, sans IA. | 20 à 32 % de mémoire économisée [7]. |

La compression en direct est donc un problème résolu et largement déployé. La question ouverte est de choisir les bonnes pages.

## 2. Où l'IA pourrait servir : trois pistes mesurées

### Compresser mieux avec un réseau de neurones : non

Vraies pages mémoire de 4 Kio, compressées séparément (`results/codecs.txt`). Taux, puis temps de décompression :

| | Chromium | Node | Python | Décompression d'une page |
|---|---|---|---|---|
| lz4 | 3,58 | 3,04 | 2,53 | 1 à 6 µs |
| zstd-1 | 5,52 | 4,70 | 4,94 | 5 à 6 µs |
| Neuronal (petit mélange logistique) | 5,88 | 4,92 | 6,01 | **≈ 1 700 µs** |

Le neuronal gagne 5 à 22 % sur zstd, pour une décompression environ 300 fois plus lente. Ramener 50 Mo prendrait plus de
20 secondes. Les grands modèles sont bien pires : NNCP tourne à environ 4 Ko/s [8]. Un accélérateur ne change pas
l'ordre de grandeur utile, car chaque page doit être décompressée seule et tout de suite.

**Passer de lz4 à zstd rapporte plus que toute l'IA de ce projet.** Le noyau de test n'ayant pas zstd dans zram,
ce gain est mesuré hors noyau seulement.

### Apprendre un dictionnaire : seulement s'il est propre à l'application

| zstd-1 | Chromium | Node | Python |
|---|---|---|---|
| Dictionnaire appris sur d'autres applications (contre sans dictionnaire) | 5,12 (5,52) | 4,31 (4,70) | 3,95 (4,94) |
| Appris sur la même application, autre moitié de sa mémoire | 5,63 (5,44) | 5,16 (4,88) | 3,87 (4,40) |

Un dictionnaire général fait perdre 7 à 20 %. Un dictionnaire par application gagne au mieux 6 %. Piste abandonnée.

### Choisir quelles pages compresser : oui, un peu

C'est ce que fait Baobab. Pour chaque bloc de 128 Kio, un perceptron (10 entrées, 16 neurones, 193 paramètres) estime
la probabilité qu'il resserve dans les 20 secondes, à partir de l'ancienneté, du rythme et de l'activité de l'application.
Il s'entraîne en continu : 20 secondes plus tard, on sait s'il avait raison.

Qualité de la prédiction (AUC : 0,5 = hasard, 1 = parfait), chaque exemple étant évalué avant de servir à l'apprentissage :

| Essai | IA | Ancienneté seule |
|---|---|---|
| 14 Go, graines 1 / 2 / 3 | 0,717 / 0,671 / 0,684 | 0,691 / 0,645 / 0,640 |
| 16 Go, graines 4 / 5 / 6 | 0,642 / 0,622 / 0,603 | 0,595 / 0,595 / 0,575 |
| 32 Go avec 16 Go de RAM, graines 1 / 2, essais très courts | 0,651 / 0,680 | 0,753 / 0,674 |

Avec 8 Go de RAM, l'avantage est constant mais petit. Avec 16 Go, il n'y en a pas : l'IA fait moins bien dans un essai et jeu égal dans
l'autre (relevé avant la relecture complète des pages, qui fausserait la mesure). Le modèle livré a été pré-entraîné avec 8 Go seulement. Sans pré-entraînement, l'IA faisait un peu *moins* bien que l'ancienneté.

La **compressibilité**, elle, n'est pas prédite : compresser 2 pages témoins prend quelques microsecondes et donne la réponse.

## 3. Fonctionnement

```
DAMON (noyau) ── zones utilisées ──┐
/proc/*/pagemap ── où est chaque page ─┴─> état par bloc ─> modèle ─> process_madvise(PAGEOUT) ─> zram
                                              ^                │
                                              └─ « a-t-il resservi ? » (20 s après)
```

Baobab ne touche jamais aux données : une erreur du modèle coûte du temps, jamais une corruption.

## 4. Ce que les essais ont appris

- **La version 1 gênait le noyau.** À 14 Go elle évinçait trop : 8,2 ms par bascule contre 5,6 pour zram seul.
  Le noyau voit chaque page ; nous, des zones. La version 2 n'agit que pendant les montées de charge.
- **La proactivité rapporte sans IA** : pour le remplissage, la règle simple fait même mieux (18,7 s contre 20,3).
- **La marge est étroite.** À 14 Go, zram seul bascule en moins de 10 ms : imperceptible.
- Référence « vrai 16 Go » : mesurée à 12 Go de données, car le bac à sable tue les processus à 14.
- Le préchargement est codé mais ne s'est pratiquement jamais déclenché : rien ne montre qu'il serve.

## 5. Suite, par ordre d'intérêt

1. Mesurer sur un vrai PC de 8 Go, avec zstd dans zram et de vraies applications. Refaire les essais de fluidité avec 16 Go.
2. zram à deux niveaux : lz4 pour ce qui va resservir, zstd pour le reste, au choix du modèle.
3. Réduire le coût processeur (DAMON surtout) et couper le modèle quand il n'aide pas.
4. Windows : la compression y est interne au système et sans réglage fin documenté à ma connaissance. À étudier avant toute promesse.

## Sources

1. https://docs.kernel.org/_sources/admin-guide/blockdev/zram.rst.txt
2. https://www.fedoraproject.org/wiki/Changes/SwapOnZRAM
3. https://kernel.org/doc/html/latest/admin-guide/mm/zswap.html
4. https://www.tenforums.com/windows-10-news/17993-windows-10-memory-compression.html
5. https://appleinsider.com/articles/13/06/13/compressed-memory-in-os-x-109-mavericks-aims-to-free-ram-extend-battery-life
6. https://research.google/pubs/software-defined-far-memory-in-warehouse-scale-computers/
7. https://www.pdl.cmu.edu/PDL-FTP/NVM/tmo_asplos22.pdf
8. https://mattmahoney.net/dc/text.html (241 871 ns par octet)
