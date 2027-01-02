#!/bin/bash
# Pokemon Emerald -> Xbox 360 em 3D, tudo de uma vez, no WSL ou Linux. Chamado pelo emerald360.bat:
#   emerald360_build.sh <.gba ou .zip> [pasta do .bat]
# O que ja esta pronto e pulado. Com COMPILAR=1, compila o .xex do codigo em vez de usar o de pronto/.
set -euo pipefail

ROM="$1"
HERE="${2:-$(cd "$(dirname "$0")" && pwd)}"
WORK="${EMERALD360_WORK:-$HOME/emerald360-work}"
OUT="$HERE/saida_emerald360"
COMPILAR="${COMPILAR:-0}"
JOBS=$(nproc)

step() { printf '\n\033[1;36m==== %s\033[0m\n' "$*"; }
die() { printf '\n\033[1;31mERRO: %s\033[0m\n' "$*" >&2; exit 1; }
# clone <pasta> <url> <commit>: so aquele commit
clone() {
	[ "$(git -C "$1" rev-parse HEAD 2>/dev/null)" = "$3" ] && return
	rm -rf "$1"
	git init -q "$1"
	git -C "$1" fetch -q --depth 1 "$2" "$3"
	git -C "$1" checkout -q FETCH_HEAD
}
[ -f "$ROM" ] || die "arquivo nao encontrado: $ROM"
mkdir -p "$WORK" "$OUT"

step "1/5 Pacotes do Linux (pede a senha do Linux uma vez)"
PKGS="g++ curl git ca-certificates python3 python3-numpy python3-brotli"
[ "$COMPILAR" = 1 ] && PKGS="$PKGS build-essential bison flex texinfo libgmp-dev libmpfr-dev libmpc-dev xz-utils patch cmake ninja-build"
MISSING=$(for p in $PKGS; do dpkg-query -W -f='${Status}' "$p" 2>/dev/null | grep -q "install ok installed" || echo "$p"; done)
if [ -n "$MISSING" ]; then
	sudo apt-get update
	sudo apt-get install -y $MISSING
fi

step "2/5 Cartucho"
python3 -I "$HERE/tools/cartucho.py" "$ROM" "$OUT"

step "3/5 Programa do Xbox 360"
if [ "$COMPILAR" = 1 ]; then
	WORK="$WORK" bash "$HERE/tools/compilar.sh" "$HERE" "$OUT/emerald360.xex"
else
	cp "$HERE/pronto/emerald360.xex" "$OUT/"
fi
[ -f "$OUT/opcoes.txt" ] || cp "$HERE/pronto/opcoes.txt" "$OUT/"

step "4/5 Conversor e mapas 3D do superdream (661 MB, so na primeira vez)"
# Marca o que gerou os mapas: muda o conversor ou o pacote, converte de novo.
STAMP=$(cat "$HERE/tools/pack360.cpp" "$HERE/tools/pacote.json" | sha256sum | cut -d' ' -f1)
if [ "$(cat "$OUT/mapas.versao" 2>/dev/null)" = "$STAMP" ]; then
	echo "os mapas ja estao convertidos"
else
	FREE=$(df -Pk "$WORK" | awk 'NR==2 {print int($4 / 1048576)}')
	[ -d "$WORK/base" ] || [ "$FREE" -ge 7 ] || die "faltam 7 GB livres no Linux (ha $FREE)"
	clone "$WORK/meshoptimizer" https://github.com/zeux/meshoptimizer.git f098fa617d9e063e47b1729a05bd15ba6e1db9e7
	clone "$WORK/stb" https://github.com/nothings/stb.git 21866938dc8288aec83f31bb02e655a0d3847cd7
	g++ -std=c++20 -O3 -I"$WORK/meshoptimizer/src" -I"$WORK/stb" -I"$WORK/stb/deprecated" \
		"$HERE/tools/pack360.cpp" "$WORK"/meshoptimizer/src/*.cpp -pthread -o "$WORK/pack360"
	python3 -I "$HERE/tools/pacote.py" "$WORK"

	step "5/5 Convertendo para o console"
	rm -rf "$WORK/convertido"
	"$WORK/pack360" "$WORK/base" "$WORK/convertido"
	rm -rf "$OUT/maps" "$OUT/people" "$OUT/tex" "$OUT/mapas.versao"
	echo "copiando 1,2 GB para a pasta de saida..."
	cp -r "$WORK/convertido/." "$OUT/"
	echo "$STAMP" > "$OUT/mapas.versao"
	rm -rf "$WORK/convertido" "$WORK/base"  # as partes baixadas ficam, para uma proxima conversao
fi
cp "$HERE/pronto/CREDITOS.txt" "$OUT/"
printf '\n\033[1;32mPRONTO: %s\033[0m\n' "$OUT"
echo "Copie essa pasta inteira para o HD do Xbox 360 (RGH/JTAG) e abra o emerald360.xex pelo Aurora."
