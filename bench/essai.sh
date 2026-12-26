#!/bin/bash
# Un essai : essai.sh <config> <ram_mo> <total_mo> <duree_s> <graine> <corpus> [modele]
# config : sans | zram | age | ia. La RAM en trop est retirée au système via des pages géantes réservées.
set -u; cd "$(dirname "$0")/.."; cfg=$1 ram=$2 tot=$3 dur=$4 seed=$5 corpus=$6 modele=${7:-}
[ "$(cat /proc/sys/vm/nr_hugepages)" = 0 ] || { echo "pages geantes deja reservees" >&2; exit 1; }
D=; fin(){ [ -n "$D" ] && kill $D 2>/dev/null && wait $D; [ "$cfg" != sans ] && ./baobab stop >/dev/null; echo 0 >/proc/sys/vm/nr_hugepages; }
trap fin EXIT
sync; echo 3 >/proc/sys/vm/drop_caches; echo 1 >/proc/sys/vm/compact_memory
mt=$(awk '/MemTotal/{print int($2/1024)}' /proc/meminfo); n=$(( ram<mt ? (mt-ram)/2 : 0 ))
echo $n >/proc/sys/vm/nr_hugepages; [ "$(cat /proc/sys/vm/nr_hugepages)" = $n ] || { echo "reservation incomplete" >&2; exit 1; }
if [ "$cfg" != sans ]; then ./baobab setup >/dev/null || exit 1; fi
J=${JOURNAL:-/dev/null}
case $cfg in age) ./baobab run --sans-ia --journal $J & D=$!;; ia) ./baobab run ${modele:+--modele $modele} --journal $J ${OPTS:-} & D=$!;; esac
r=$(bench/bureau $corpus $tot $dur $seed ${VERIF:-5})
z=$(awk '{printf "\"zram_stocke_mo\":%d,\"zram_occupe_mo_max\":%d",$1/1048576,$5/1048576}' /sys/block/zram0/mm_stat)
echo "{\"config\":\"$cfg\",\"ram_mo\":$ram,\"graine\":$seed,$z,${r#\{}"
