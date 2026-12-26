# Faire tenir un grand modèle d'IA dans moins de mémoire vidéo

## 1. Où part la mémoire vidéo

Un modèle occupe la carte graphique de deux façons : ses **poids** (ce qu'il sait) et son **cache KV** (ce qu'il a déjà lu
de la conversation). Les poids ne changent pas ; le cache grossit avec la longueur du texte. Un jeton vaut à peu près
trois quarts de mot.

Exemple : Qwen3 8B, poids en 4 bits (4,4 Gio), texte de 32 768 jetons.

| Cache KV | Taille du cache | Total sur la carte, calculs compris |
|---|---|---|
| f16, réglage d'origine de llama.cpp | 4,5 Gio | 9,0 Gio |
| 8 bits | 2,4 Gio | 7,0 Gio |
| 4 bits | 1,3 Gio | 5,9 Gio |
| Baobab : clés 4 bits, valeurs 3 bits | 1,1 Gio | 5,7 Gio |
| Baobab : 3 bits | 0,9 Gio | 5,5 Gio |

Vu autrement : sur une carte de 6 Gio, ce modèle passe d'environ 7 500 à 27 000 jetons de texte (calculé à partir de ces tailles,
en laissant 0,5 Gio libre, et si rien d'autre n'occupe la carte).

## 2. Ce qui existe déjà, et que Baobab réutilise

| | Ce que ça fait |
|---|---|
| **llama.cpp**, poids quantifiés | Poids en 2 à 8 bits. Le choix des bits par tenseur est déjà automatisé. |
| **llama.cpp**, `--fit` et cache d'experts | Répartit seul un modèle trop gros entre la carte et le processeur. |
| **llama.cpp**, `-ctk` / `-ctv` | Cache KV en 8, 5 ou 4 bits, précédé d'une rotation de Hadamard qui étale les valeurs extrêmes. |
| **KIVI**, **KVQuant** [1, 2] | Cache en 2 à 4 bits. KVQuant pondère déjà l'erreur par sa conséquence sur le modèle, et montre que les clés ont des canaux extrêmes. |
| **DFloat11** [3] | Poids 16 bits compressés sans perte, décompressés par la carte. |

Baobab ne refait rien de tout cela : c'est un correctif d'environ 600 lignes pour llama.cpp, et un outil qui choisit les réglages.

## 3. Le problème trouvé, et ce que Baobab apprend

**Avec un cache 4 bits, llama.cpp (version b13719) rend les modèles Qwen 2.5 inutilisables.** Leur mot le plus probable ne
reste le même que dans 4 à 8 % des cas. Les clés en sont la cause : quelques canaux y sont énormes et presque
constants, et imposent leur échelle à tous les autres. La rotation de Hadamard ne suffit pas.

Baobab apprend donc, pour chaque tête d'attention, une moyenne `mu` et une échelle `s` par canal, puis stocke
`s × (K − mu)` et interroge le cache avec `q / s`. Retirer `mu` décale tous les scores d'une même quantité, que
l'attention ignore : **rien n'est à corriger à la lecture**. Le coût est de quelques additions par mot traité.

Trois détails comptent :

- **Pondérer par l'attention.** Une erreur sur un mot que le modèle ne regarde pas est sans effet. Chaque mot compte donc
  selon ce que son erreur changerait à la sortie. Sur SmolLM2 en 3 bits, la première version, sans ce poids, faisait
  pire que rien (erreur 0,258 contre 0,179) ; avec, elle tombe à 0,12.
- **Apprendre sur toute la longueur du contexte.** Les modèles font tourner les clés selon la position du mot. Une moyenne
  apprise sur 2 000 jetons devient fausse plus loin : à 8 192 jetons, l'erreur double. Baobab place ses textes
  d'apprentissage un peu partout dans le contexte visé, et la ramène de 0,039 à 0,024.
- **Ne rien apprendre pour les valeurs.** Elles n'ont pas ces canaux extrêmes ; l'apprentissage n'y change rien.

C'est de l'apprentissage statistique (une formule exacte sur des moyennes), pas un réseau de neurones de plus.

Baobab ajoute aussi un format **3 bits** (`q3_0`, 26 octets pour 64 valeurs), avec ses programmes de compression et de lecture
exécutés **par la carte graphique elle-même** (Vulkan) et par le processeur.

## 4. Mesures

Part des mots pour lesquels le modèle garde le même premier choix qu'avec le cache d'origine (f16), sans calibration → avec.
Calibration apprise pour 32 768 jetons (8 192 pour SmolLM2), mesure sur un texte absent de l'apprentissage.

| Modèle (poids) | 8 bits | 4 bits | Clés 4 bits, valeurs 3 bits | 3 bits |
|---|---|---|---|---|
| Qwen3 8B (4 bits) | 97,6 % | 93,4 → **96,2 %** | 93,0 → **95,1 %** | 82,3 → **92,2 %** |
| Mistral 7B (4 bits) | 98,8 % | 95,5 → **96,8 %** | 95,4 → **95,7 %** | 93,2 → 93,2 % |
| Qwen2.5 7B (4 bits) | 96,9 % | 7,7 → **94,9 %** | 7,9 → **94,0 %** | 3,3 → **88,3 %** |
| SmolLM2 1.7B (8 bits) | 96,8 % | 90,4 → **91,6 %** | 89,4 → **91,0 %** | 81,5 → **84,4 %** |
| Qwen2.5 1.5B (8 bits) | 98,3 % | 3,9 → **94,3 %** | 4,3 → **92,0 %** | 2,0 → **87,3 %** |
| Llama 3.2 1B (16 bits) | 99,5 % | 88,9 → **93,9 %** | 89,0 → **91,9 %** | 75,1 → **83,5 %** |
| Gemma 3 1B (8 bits) | 98,7 % | 90,6 → **93,9 %** | 89,8 → **91,7 %** | 79,9 → **89,4 %** |
| Qwen3 0.6B (8 bits) | 98,5 % | 55,1 → **92,8 %** | 58,8 → **90,5 %** | 10,1 → **85,1 %** |
| *Taille du cache* | *53 %* | *28 %* | *24 %* | *20 %* |

**Pour comparer** : passer les poids eux-mêmes de 16 à 4 bits (Q4_K_M), ce que presque tout le monde fait, change déjà 13 % des mots
de Qwen3 0.6B et 8 % de ceux de Llama 3.2 1B. Le cache en 4 bits de Baobab en change 7 % et 6 %.

Un premier choix différent n'est pas forcément une faute : c'est souvent un synonyme, ou une autre tournure. Les erreurs
exactes (divergence de Kullback-Leibler) sont dans [results/cache-kv.txt](../results/cache-kv.txt).

### Retrouver une information dans un long texte

Essai plus concret : 40 phrases comme « The secret code of Paris is 27611 » sont réparties dans un livre (*Opticks*, de Newton), puis on
demande les codes un par un. Nombre de codes retrouvés, sur 40 :

| Modèle, longueur lue | Cache d'origine | llama.cpp seul, 4 bits | Baobab, 4 bits | Baobab, clés 4 bits, valeurs 3 bits | Baobab, 3 bits |
|---|---|---|---|---|---|
| Qwen2.5 1.5B, 15 652 jetons | 37 | **0** | **39** | 38 | 33 |
| Qwen3 8B, 7 446 jetons | 40 | 39 | 40 | 40 | **40** |

- Sans calibration, Qwen2.5 ne répond même plus par un nombre. Qwen3 8B, lui, se débrouille sans Baobab en 4 bits : la calibration est
  indispensable à certains modèles, et un simple plus pour d'autres.
- Deux ou trois codes d'écart ne veulent rien dire : le cache d'origine en manque lui-même trois. En 3 bits, Qwen2.5 confond surtout les
  codes entre eux.

À refaire chez vous avec n'importe quel long texte : `python3 vram/aiguille.py modele.gguf livre.txt --ctx 16384`.
Résultats bruts : [results/codes-caches.txt](../results/codes-caches.txt).

### Réduire aussi les poids

`baobab-vram reduire` choisit le nombre de bits de chaque partie du modèle pour que le tout tienne dans une mémoire donnée. Le choix est fait par
llama.cpp ; Baobab calcule la place disponible et enchaîne les étapes. Sur Llama 3.2 1B :

| | Poids | Erreur | Mots inchangés |
|---|---|---|---|
| Format ordinaire Q4_K_M | 770 Mio | 0,033 | 91,8 % |
| `reduire`, même taille | 770 Mio | **0,016** | **94,9 %** |
| Format ordinaire Q3_K_S | 611 Mio | 0,395 | 73,1 % |
| `reduire`, plus petit encore | 576 Mio | **0,120** | **81,0 %** |

Il faut partir du modèle en 16 bits. Compter 4 minutes pour ce petit modèle, bien plus pour un grand.

### Autres vérifications

- Les 192 tests du format 3 bits sur la carte (pilote logiciel) passent, et 47 d'entre eux ont été refaits avec les unités matricielles.
- Validateur officiel de Vulkan, qui repère ce qu'un pilote logiciel tolère et qu'une vraie carte peut refuser : aucune erreur pendant
  l'apprentissage, la lecture d'un texte et une génération plus longue que le contexte. En surveillant aussi chaque accès mémoire : aucune
  erreur sur 188 des 192 tests ; les 4 autres dépassent ce que le pilote logiciel sait compiler sous surveillance, avec ou sans Baobab.
- Conversation plus longue que le contexte : après effacement des plus anciens mots, l'erreur ne bouge presque pas (0,018 puis 0,019).
- Session sauvegardée : relue à l'identique avec la même calibration, refusée avec une autre ou sans.
- Mémoire réelle : le cache de Qwen3 8B en 4 et 3 bits prend 1 118 Mio, la valeur annoncée par `plan`.

## 5. Ce qui n'a pas marché

| Piste | Résultat |
|---|---|
| Matrice complète par tête au lieu d'une échelle par canal | Même qualité (erreur 0,033 contre 0,034 en 4 bits, en simulation). |
| Deuxième passe d'apprentissage | Aucun gain mesurable. |
| Plus de bits pour les couches les plus sensibles | 12 à 15 % d'erreur en moins à mémoire égale, mais 56 mesures par modèle. Abandonné. |
| Compresser sans perte des poids déjà quantifiés | 3 à 4 % de gagné en Q8_0 ou Q4_K. Utile seulement pour des poids 16 bits (15 à 34 %). |

## 6. Limites

- **Aucune mesure de vitesse sur une vraie carte graphique.** Les programmes Vulkan ont tourné sur un pilote logiciel, qui
  vérifie les calculs et la mémoire, pas la vitesse. `baobab-vram vitesse` la mesure chez vous.
- Le format 3 bits n'existe que pour Vulkan et le processeur, pas pour CUDA ni Metal. Il profite des unités matricielles des
  cartes récentes par l'extension commune à tous les fabricants ; celle propre à NVIDIA, plus rapide, n'est pas programmée.
- La qualité est mesurée sur un seul texte par ligne (1 023 jetons) : un écart d'un point entre deux cases ne veut rien dire.
- Une calibration vaut pour un modèle et une longueur de contexte. Une session sauvegardée ne peut être relue qu'avec
  la même calibration ; llama.cpp refuse les autres.
- Certaines architectures ne sont pas gérées (clés et valeurs fusionnées, comme DeepSeek). L'outil le dit.
- Sous Windows : compilé et essayé avec Wine, qui imite Windows sous Linux (calibration, carte graphique logicielle, discussion, modèle de
  5 Go : mêmes résultats, aux arrondis près). Jamais essayé sur un vrai PC Windows.

## Sources

[1] KIVI, <https://arxiv.org/abs/2402.02750> · [2] KVQuant, <https://arxiv.org/abs/2401.18079> ·
[3] DFloat11, <https://arxiv.org/abs/2504.11651> · llama.cpp, <https://github.com/ggml-org/llama.cpp>
