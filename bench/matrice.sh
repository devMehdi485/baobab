#!/bin/bash
# matrice.sh corpus.bin modele_preentraine sortie.jsonl — avant/après complet (~15 min, root)
cd "$(dirname "$0")/.."; C=$1 M=$2 O=$3; : >$O; T=$(mktemp -d)
un(){ cp $M $T/m; JOURNAL=$T/j bench/essai.sh $1 $2 $3 $4 $5 $C $T/m | sed "s/^{/{\"essai\":\"$6\",\"demande_mo\":$3,/" >>$O
  [ $1 = ia ] && { echo -n "{\"essai\":\"journal\",\"graine\":$5,"; grep -v '"dispo_mb":[67]...,' $T/j | tail -1 | cut -c2-; } >>$O; }
for g in 4 5 6; do un sans 99999 12288 20 $g reference; for c in zram age ia; do un $c 8192 16384 25 $g fluidite; done; done
for t in 7680 8192 16384; do un sans 8192 $t 5 1 capacite; done
for t in 17408 18432; do un zram 8192 $t 5 1 capacite; done
VERIF=100 un ia 8192 16384 5 1 integrite
rm -r $T; echo '{"essai":"fin"}' >>$O
