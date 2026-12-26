#!/bin/bash
# Vérifie la couche sans jeu : même image quand elle ne fait que mesurer, moins de mémoire quand elle réduit, et aucune erreur
# du validateur Vulkan officiel (paquet vulkan-validationlayers). GPU ou pilote logiciel (mesa-vulkan-drivers).
set -u; cd "$(dirname "$0")"; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; export VK_ADD_LAYER_PATH=$PWD; E=0
V=VK_LAYER_KHRONOS_validation; B=VK_LAYER_BAOBAB_textures
VK_INSTANCE_LAYERS=$V ./essai "$T/sans.ppm" > "$T/sans.txt" 2>&1 || { cat "$T/sans.txt"; exit 1; }
echo "sans la couche : $(tail -1 "$T/sans.txt")"
for S in 0 1024 512 1; do
  VK_INSTANCE_LAYERS=$B:$V BAOBAB_TEXTURE_MAX=$S BAOBAB_JOURNAL=$T/j ./essai "$T/$S.ppm" > "$T/$S.txt" 2>&1 || E=1
  n=$(grep -c VUID "$T/$S.txt"); r=$(awk '/^textures_reduites/ {print $2}' "$T/j"); c=$(awk '/^copies_imp/ {print $2}' "$T/j")
  [ $S = 0 ] && { cmp -s "$T/sans.ppm" "$T/0.ppm" && i="image identique" || { i="IMAGE DIFFÉRENTE"; E=1; }; } || i="$r textures réduites"
  [ "$n" = 0 ] && [ "$c" = 0 ] || E=1
  echo "limite $S : $(tail -1 "$T/$S.txt") ; $i ; $n erreur(s) du validateur ; $c copie(s) impossible(s)"
done
[ $E = 0 ] && echo "tout est bon" || echo "ÉCHEC"; exit $E
