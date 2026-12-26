#!/bin/bash
# Fabrique le dossier Windows prêt à l'emploi, depuis Ubuntu 24.04 ou plus récent (compilation croisée, environ 20 minutes) :
#   sudo apt install git cmake g++ g++-mingw-w64-x86-64-posix libvulkan-dev python3 npm curl zip unzip
#   windows/construire.sh DOSSIER_DE_TRAVAIL       donne DOSSIER_DE_TRAVAIL/Baobab-Windows.zip
set -euo pipefail
ici=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$1"; t=$(cd "$1" && pwd)
src=$t/llama.cpp mingw=x86_64-w64-mingw32
valeur() { sed -nE "s/^DEPOT, VERSION, COMMIT = '([^']*)', '([^']*)', '([^']*)'.*/\\$1/p" "$ici/vram/baobab-vram"; }
depot=$(valeur 1) version=$(valeur 2) commit=$(valeur 3)
python=3.13.17 python_sha256=dce409744b088f94c6e37ba41f8100c384c27e029e843237364c602d30d475e5

# llama.cpp et le correctif de Baobab
correctif=$ici/vram/llama.cpp-$version.patch
[ -d "$src" ] || git -c advice.detachedHead=false clone -q --depth 1 --branch "$version" "$depot" "$src"
[ "$(git -C "$src" rev-parse HEAD)" = "$commit" ]
git -C "$src" apply -R --check "$correctif" 2>/dev/null || git -C "$src" apply "$correctif"

# Vulkan : les en-têtes de Linux conviennent ; la bibliothèque d'appel est refaite pour vulkan-1.dll, fourni par le pilote de la carte
mkdir -p "$t/vulkan"
cp -r /usr/include/vulkan /usr/include/vk_video "$t/vulkan/"
{ printf 'LIBRARY vulkan-1.dll\nEXPORTS\n'
  nm -D --defined-only "$(ldconfig -p | awk '/libvulkan\.so\.1 .*x86-64/ {print $NF; exit}')" | awk '$3 ~ /^vk[A-Z]/ {print $3}'; } > "$t/vulkan/vulkan-1.def"
$mingw-dlltool -d "$t/vulkan/vulkan-1.def" -l "$t/vulkan/libvulkan-1.a"

cat > "$t/mingw.cmake" <<FIN
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER $mingw-gcc-posix)
set(CMAKE_CXX_COMPILER $mingw-g++-posix)
set(CMAKE_RC_COMPILER $mingw-windres)
set(CMAKE_FIND_ROOT_PATH /usr/$mingw)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
FIN
cat > "$t/compat.h" <<'FIN'
/* Définitions de Windows 10 absentes des en-têtes MinGW d'Ubuntu 24.04 */
#pragma once
#include <windows.h>
#ifndef THREAD_POWER_THROTTLING_CURRENT_VERSION
typedef struct { ULONG Version; ULONG ControlMask; ULONG StateMask; } THREAD_POWER_THROTTLING_STATE;
#define THREAD_POWER_THROTTLING_CURRENT_VERSION 1
#define THREAD_POWER_THROTTLING_EXECUTION_SPEED 0x1
#endif
FIN

# Une version du calcul par famille de processeurs, et Vulkan à part : le programme démarre même sans carte graphique
export npm_config_legacy_peer_deps=true
anonyme="-ffile-prefix-map=$t/="  # pas de chemin de la machine de construction dans les programmes
cmake -S "$src" -B "$t/build" -DCMAKE_TOOLCHAIN_FILE="$t/mingw.cmake" -DCMAKE_BUILD_TYPE=Release \
    "-DCMAKE_C_FLAGS=-include $t/compat.h $anonyme" "-DCMAKE_CXX_FLAGS=$anonyme" \
    -DBUILD_SHARED_LIBS=ON -DGGML_BACKEND_DL=ON -DGGML_CPU_ALL_VARIANTS=ON -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF \
    -DGGML_VULKAN=ON -DVulkan_INCLUDE_DIR="$t/vulkan" -DVulkan_LIBRARY="$t/vulkan/libvulkan-1.a" \
    -DLLAMA_BUILD_TESTS=OFF -DLLAMA_OPENSSL=OFF -DLLAMA_BUILD_UI="$(command -v npm > /dev/null && echo ON || echo OFF)"
programmes=(llama-server llama-cli llama-perplexity llama-fit-params llama-bench llama-imatrix llama-quantize)
cmake --build "$t/build" -j "$(nproc)" --target "${programmes[@]}"
[ -f "$t/build/ui/apps/chat/dist/index.html" ] || { echo 'la page web de discussion manque (npm absent, et téléchargement impossible)' >&2; exit 1; }

# Python pour Windows, version officielle publiée sur NuGet
if [ ! -d "$t/python" ]; then
    curl -fsS -o "$t/python.nupkg" "https://api.nuget.org/v3-flatcontainer/python/$python/python.$python.nupkg"
    echo "$python_sha256  $t/python.nupkg" | sha256sum -c --quiet
    unzip -q "$t/python.nupkg" 'tools/*' -d "$t/python"
fi

# Assemblage
z=$t/Baobab-Windows
rm -rf "$z" "$z.zip"
mkdir -p "$z/programmes" "$z/baobab/vram" "$z/baobab/jeux" "$z/licences"
for p in "${programmes[@]}"; do cp "$t/build/bin/$p.exe" "$z/programmes/"; done
cp "$t"/build/bin/*.dll "$z/programmes/"
rm "$z/programmes/ggml-cpu-sapphirerapids.dll"  # processeurs de serveur (AMX) : plante si le système n'active pas ces instructions
for d in libstdc++-6.dll libgcc_s_seh-1.dll libwinpthread-1.dll; do cp "$($mingw-g++-posix -print-file-name=$d)" "$z/programmes/"; done
$mingw-strip "$z"/programmes/*
cp -r "$t/python/tools" "$z/python"
rm -rf "$z"/python/{include,libs,Lib/{ensurepip,idlelib,lib2to3,pydoc_data,site-packages,tkinter,turtledemo,test}}
cp -r "$ici/vram/baobab-vram" "$ici/vram/textes" "$z/baobab/vram/"
cp "$ici/jeux/baobab-unreal" "$z/baobab/jeux/"
cp "$ici/windows/lanceur.py" "$z/baobab/"
tiers=$t/build/vk-shaderc/_deps
for x in "llama.cpp:$src/LICENSE" "json:$src/licenses/LICENSE-jsonhpp" "cpp-httplib:$src/vendor/cpp-httplib/LICENSE" "wuffs:$src/vendor/wuffs/LICENSE" \
         "sha256:$src/vendor/hash/sha256/LICENSE" "rotate-bits:$src/vendor/hash/rotate-bits/LICENSE.md" "xxhash:$src/vendor/hash/xxhash/LICENSE" \
         "shaderc:$tiers/shaderc-src/LICENSE" "glslang:$tiers/glslang-src/LICENSE.txt" "spirv-tools:$tiers/spirv-tools-src/LICENSE" \
         "gcc:/usr/share/doc/gcc-mingw-w64-x86-64-posix-runtime/copyright" "mingw-w64:/usr/share/doc/mingw-w64-common/copyright" \
         "python:$t/python/tools/LICENSE.txt"; do
    cp "${x#*:}" "$z/licences/${x%%:*}.txt"
done
crlf() { sed 's/$/\r/' > "$z/$1"; }
crlf LISEZ-MOI.txt < "$ici/windows/LISEZ-MOI.txt"
for x in 'modele:Discuter avec un modele' 'jeux:Alleger un jeu Unreal'; do
    printf '@echo off\nchcp 65001 > nul\nset PYTHONUTF8=1\n"%%~dp0python\\python.exe" "%%~dp0baobab\\lanceur.py" %s "%%~1"\npause\n' "${x%%:*}" | crlf "${x#*:}.bat"
done
cd "$t" && zip -qr9 Baobab-Windows.zip Baobab-Windows
ls -l "$z.zip"
