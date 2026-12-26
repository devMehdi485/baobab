# Faire tourner un gros jeu avec moins de mémoire vidéo

## 1. Où part la mémoire vidéo d'un jeu

Surtout dans les **textures**, les images collées sur les objets. Chacune est stockée en plusieurs tailles : 4096 pixels,
2048, 1024, etc. La plus grande prend à elle seule les trois quarts de la place, et ne sert que si l'objet est vu de très près.

Baobab retire ou limite ces grandes tailles. Le jeu n'a pas à être modifié, et les tailles gardées sont identiques à l'original.

## 2. Deux outils, selon le jeu

| | Pour quels jeux | Comment |
|---|---|---|
| **`jeux/baobab-unreal`** | Jeux Unreal Engine 4 et 5, sous Windows ou Linux | Écrit dans la configuration du jeu les limites de mémoire que le moteur sait déjà respecter. |
| **Couche Vulkan** (`make jeux`) | Jeux Linux, et jeux Windows lancés par Steam sous Linux | S'intercale entre le jeu et la carte, et crée les textures sans leurs plus grandes tailles. |

La couche ne marche pas sous Windows : les gros jeux Unreal y utilisent DirectX 12, qu'elle ne voit pas. Là, il faut `baobab-unreal`.

Sous Windows, le dossier prêt à l'emploi (`windows/construire.sh`) en fait un menu à double-cliquer. Sinon, avec Python :

```sh
python3 jeux/baobab-unreal lister                    # les jeux Unreal déjà lancés une fois
python3 jeux/baobab-unreal regler NOM --vram 8       # réglages pour une carte de 8 Gio
python3 jeux/baobab-unreal retirer NOM               # remettre comme avant
```

```sh
sudo apt install build-essential libvulkan-dev
make jeux && make installer-jeux                      # Linux, sans droits d'administrateur
BAOBAB_TEXTURES=1 lejeu                               # réduit seulement quand la carte se remplit
BAOBAB_TEXTURES=1 BAOBAB_TEXTURE_MAX=1024 lejeu       # limite fixe
make retirer-jeux
```

Dans Steam : *Propriétés du jeu > Options de lancement*, écrire `BAOBAB_TEXTURES=1 %command%`.

## 3. Mesures

### Couche Vulkan

Quartier de démonstration AirSim (Unreal 4.27), toutes les textures chargées, image de 1280 × 720 :

| Plus grande taille gardée | Textures | Total |
|---|---|---|
| d'origine (4 passages) | 1 819 Mio | 3 710 à 3 970 Mio |
| 1024 pixels | **362 Mio** | 2 309 Mio |
| 512 pixels | **94 Mio** | 2 054 Mio |
| 256 pixels | **24 Mio** | 2 021 Mio |
| automatique, budget de 3 000 Mio | 1 291 Mio | 3 334 Mio |

- Les 2 Gio restants (ombres, géométrie, images de travail) ne sont pas des textures : descendre sous 1024 n'apporte presque plus rien.
- Le mode automatique dépasse son budget de 11 %. Il ne réduit que les textures créées après l'alerte, et cette démonstration
  charge tout d'un coup. C'est pourquoi le budget par défaut est de 80 % de la carte, pas de 100 %.
- SuperTuxKart, un petit jeu : textures de 54 à 34 Mio (512 pixels), mais le total ne bouge pas. La couche ne sert qu'aux gros jeux.

Vue normale, sans Baobab puis limitée à 1024 pixels :

![Rue du quartier, original et 1024 pixels](images/rue.jpg)

De très près (caméra à 70 cm du sol), la perte se voit : 1024 adoucit un peu, 512 floute, 256 efface le grain.

![Gros plan sur la route, original, 1024, 512 et 256 pixels](images/gros-plan.jpg)

`make essai-jeux` vérifie la couche sans jeu : image identique quand elle ne fait que mesurer, et aucune erreur du validateur
Vulkan officiel quand elle réduit.

### Réglages du moteur (`baobab-unreal`)

Même quartier, chargement à la volée d'origine, moteur forcé à demander des textures très fines, 6 minutes de parcours :

| Limite des textures | Textures à la fin | Total |
|---|---|---|
| d'origine (1 000 Mio) | 821 Mio | 1 753 Mio |
| `--textures 300` | **451 Mio** | 1 246 Mio |

Le moteur allège bien, mais ne respecte pas le chiffre à la lettre : il garde ce qu'il juge indispensable à l'image. Sans ce forçage, la
démonstration demande peu de textures et le réglage ne change rien.

## 4. Et l'IA ?

Il n'y en a pas dans cette partie. La vraie compression de textures par IA existe (NVIDIA Neural Texture Compression [2]), mais
elle doit être intégrée par le studio qui fait le jeu : elle remplace les textures livrées et la façon de les lire. Aucun
outil extérieur ne peut l'ajouter à un jeu déjà sorti.

## 5. Limites

- **Jeux en solo seulement.** Certains systèmes anti-triche refusent les fichiers de configuration modifiés ou les couches Vulkan.
- **Aucun essai sur une vraie carte graphique ni sur un jeu du commerce.** Les mesures viennent d'un pilote logiciel, qui compte
  exactement la mémoire des textures mais ne dit rien de la vitesse.
- **Le total est surestimé.** Ce pilote n'a qu'une seule sorte de mémoire : il compte aussi les zones de transfert, qui sont en mémoire
  ordinaire avec une vraie carte.
- Les ombres, la géométrie et les images de travail ne sont pas réduites. Baisser la résolution ou la qualité des ombres dans le jeu reste utile.
- La couche ne touche qu'aux textures compressées, en deux dimensions. Les autres restent intactes.
- Unreal 5 : `baobab-unreal` écrit aussi deux limites propres à cette version, non essayées : Nanite, et les ombres virtuelles si le jeu
  est réglé en ombres maximales.
- Si le jeu était déjà réglé plus bas, `--vram` peut relever la limite des textures. Dans ce cas, baissez-la avec `--textures`.

## Sources

[1] Réglages de mémoire des textures d'Unreal, <https://dev.epicgames.com/documentation/en-us/unreal-engine/texture-streaming-configuration-in-unreal-engine> ·
[2] NVIDIA Neural Texture Compression, <https://github.com/NVIDIA-RTX/RTXNTC>
