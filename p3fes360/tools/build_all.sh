#!/bin/bash
# Da ISO ao .xex, dentro do WSL ou do Linux. Chamado pelo p3fes360.bat:
#   build_all.sh <disco .iso ou .chd> <pasta de saida>
# Rodando de novo, pula o que ja esta pronto. PC_TEST=1 roda tambem o jogo no PC; SKIP_XEX=1 para antes do Xbox 360.
set -euo pipefail

DISC="${1:?uso: build_all.sh <disco> <pasta de saida>}"
OUT="${2:?uso: build_all.sh <disco> <pasta de saida>}"
SRC="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${P3FES360_WORK:-$HOME/p3fes360-build}"
MHTRI="${MHTRI360_WORK:-$HOME/mhtri360-build}"   # a toolchain do mhtri360 serve, se for da mesma receita
XSDK="$WORK/xsdk"
DECOMP_REV=78bb5776f701caebdcf802488effb385208a1442
XSDK_REV=6fc921789543ca47eb869419dfef9fac35912999
GLSLANG_REV=d2f00185cf5feaa449f6e15c1894fb232b2b6bcd

step() { printf '\n\033[1;36m==== %s\033[0m\n' "$*"; }
die() { printf '\n\033[1;31mERRO: %s\033[0m\n' "$*" >&2; exit 1; }
checkout() { # <pasta> <url> <commit>
	[ "$(git -C "$1" rev-parse HEAD 2>/dev/null || true)" = "$3" ] && return
	mkdir -p "$1"
	[ -d "$1/.git" ] || git -C "$1" init -q
	git -C "$1" fetch -q --depth 1 "$2" "$3"
	git -C "$1" checkout -q --force FETCH_HEAD
}
install_missing() {
	local missing
	missing=$(for p in "$@"; do dpkg-query -W -f='${Status}' "$p" 2>/dev/null | grep -q "install ok installed" || echo "$p"; done)
	[ -n "$missing" ] || return 0
	sudo apt-get update
	# shellcheck disable=SC2086
	sudo apt-get install -y $missing
}
left() { # <pasta> <alvo>: quantos passos faltam
	{ ninja -C "$1" -n "$2" 2>/dev/null || true; } | grep -c '^\[' || true
}
build() { # <pasta> <alvo>: o compilador pode cair sem o codigo ter erro (falta de memoria, PC instavel): faz o resto e volta
	# ao que faltou, com menos arquivos por vez, enquanto cada volta avancar (cinco sem avanco: nao e acaso)
	local jobs=$JOBS now before stuck=0
	while ! cmake --build "$1" --target "$2" -j "$jobs" -- -k 0; do
		now=$(left "$1" "$2")
		if [ "$now" = "${before:-}" ]; then stuck=$((stuck + 1)); else stuck=0; fi
		if [ "$stuck" -ge 4 ]; then
			echo "O mesmo trecho falhou cinco vezes seguidas; o motivo esta acima."
			echo "Se for 'internal compiler error' ou 'Segmentation fault', o que caiu foi o compilador, nao o codigo do jogo."
			return 1
		fi
		before=$now
		jobs=$((jobs > 3 ? jobs / 2 : 1))
		printf '\n\033[1;33mParte nao compilou; faltam %s passos. Tentando de novo so o que faltou, %s por vez\033[0m\n' "$now" "$jobs"
	done
}
same_source() { # <pasta de build>: feita de outra copia do codigo, o CMake a recusa; recomeca
	local from
	from=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$1/CMakeCache.txt" 2>/dev/null || true)
	if [ -n "$from" ] && [ "$from" != "$CODE_DIR" ]; then rm -rf "$1"; fi
}
[ -f "$DISC" ] || die "disco nao encontrado: $DISC"
SHARED="$SRC/runtime"   # no zip pronto vem junto; no repositorio, fica ao lado
[ -d "$SHARED" ] || SHARED="$SRC/../runtime"
for f in "$SHARED/rt_fiber.c" "$SRC/CMakeLists.txt" "$SRC/prepare.py" "$SRC/host/machine.cpp"; do
	[ -f "$f" ] || die "a pasta $SRC esta incompleta: falta $f. Extraia o zip inteiro numa pasta nova e use o .bat de dentro dela"
done
mkdir -p "$WORK" "$OUT"
# Compila de uma copia que so muda onde o conteudo mudou: um zip novo, ou outra pasta, nao faz recompilar tudo
CODE_DIR="$WORK/src"
python3 -I - "$SRC" "$SHARED" "$CODE_DIR" <<'PYEOF' || die "nao consegui copiar o codigo para $CODE_DIR"
import pathlib
import sys

source, shared, to = map(pathlib.Path, sys.argv[1:])
want = {}
for name in ("CMakeLists.txt", "prepare.py", "cmake", "compat", "host", "overlay", "tests", "tools", "botoes"):
    top = source / name
    for f in [top] if top.is_file() else top.rglob("*"):
        if f.is_file() and "__pycache__" not in f.parts:
            want[to / f.relative_to(source)] = f
want.update({to / "runtime" / f.relative_to(shared): f for f in shared.rglob("*") if f.is_file()})
for old in list(to.rglob("*")) if to.is_dir() else []:
    if old.is_file() and old not in want:
        old.unlink()
for new, f in want.items():
    data = f.read_bytes()
    if not new.is_file() or new.read_bytes() != data:
        new.parent.mkdir(parents=True, exist_ok=True)
        new.write_bytes(data)
PYEOF
MEMJ=$(awk '/MemAvailable/ {printf "%d", $2 / 1500000}' /proc/meminfo)   # ~1,5 GB por processo
JOBS=$(nproc)
if [ "$MEMJ" -lt "$JOBS" ]; then JOBS=$((MEMJ > 0 ? MEMJ : 1)); fi

step "1/7 Pacotes do Linux (pode pedir a sua senha)"
install_missing build-essential bison flex texinfo libgmp-dev libmpfr-dev libmpc-dev curl ca-certificates xz-utils patch python3 cmake ninja-build git
python3 -c 'import sys; sys.exit(sys.version_info < (3, 11))' && dpkg --compare-versions "$(cmake --version | awk 'NR == 1 {print $3}')" ge 3.25 ||
	die "este Linux e antigo (precisa de CMake 3.25 e Python 3.11). No Windows: wsl --install -d Debian ; wsl --set-default Debian"

step "2/7 Conferindo e extraindo o disco"
MARK="$(stat -c '%s %Y' "$DISC") $(basename "$DISC")"
ISO="$DISC"
case "$DISC" in
*.chd | *.CHD)
	ISO="$WORK/disco.iso"
	if [ "$(cat "$WORK/.chd_ok" 2>/dev/null || true)" != "$MARK" ]; then
		install_missing mame-tools
		rm -f "$WORK/.chd_ok"
		chdman extractdvd -f -i "$DISC" -o "$ISO" || die "nao consegui converter o CHD; converta para .iso e rode de novo"
		echo "$MARK" >"$WORK/.chd_ok"
	fi ;;
esac
if [ "$(cat "$OUT/.disco_ok" 2>/dev/null || true)" != "$MARK" ]; then
	rm -f "$OUT/.disco_ok" "$OUT"/p3fes.iso.[0-9][0-9][0-9]
	python3 "$SRC/tools/split_iso.py" "$ISO" "$OUT" || die "o disco nao serve, ou faltou espaco (o motivo esta acima)"
	echo "$MARK" >"$OUT/.disco_ok"
fi
# Os botoes do Xbox 360 (pasta botoes) tomam o lugar dos do PlayStation, e os arquivos da pasta mods entram nos pedacos do
# disco; o que sair das duas pastas volta a ser o original. A ISO nao muda
PYTHONDONTWRITEBYTECODE=1 python3 "$SRC/tools/mods.py" "$ISO" "$OUT" "$SRC/mods" "$SRC/botoes" || echo "Os botoes e os mods nao entraram (o motivo esta acima); sigo sem eles"

step "3/7 Codigo do jogo (P3FES-Decompilation)"
checkout "$WORK/decomp" https://github.com/C-GBL/P3FES-Decompilation "$DECOMP_REV"
# Os programas do VU1 (a geometria em 3D) vao compilados no .xex: saem do programa do jogo, na sua ISO
VU1="$WORK/vu1"
if [ "$(cat "$VU1/.ok" 2>/dev/null || true)" != "$MARK" ]; then
	rm -rf "$VU1"
	mkdir -p "$VU1"
	python3 "$SRC/tools/split_iso.py" --elf "$ISO" "$WORK/SLUS_216.21"
	python3 -I "$WORK/decomp/tools/ours/vu1/vu1_dump.py" --elf "$WORK/SLUS_216.21" --repo "$WORK/decomp" --out "$VU1" >"$WORK/vu1.log" ||
		{ tail -n 5 "$WORK/vu1.log"; die "nao consegui tirar os programas do VU1 do disco (o motivo esta acima)"; }
	echo "$MARK" >"$VU1/.ok"
fi

step "4/7 Teste no PC -> diagnostico.txt e tela_pc.png"
if [ -z "${PC_TEST:-}" ]; then
	echo "Pulado: so serve para diagnostico (PC_TEST=1 o liga)"
else
	# Uma falha aqui nao impede o .xex: o que aparecer fica no diagnostico
	rm -rf "$WORK/pc-saida" "$OUT/tela_pc.png" "$OUT/tela_gpu.png"
	same_source "$WORK/pc"
	if cmake -S "$CODE_DIR" -B "$WORK/pc" -G Ninja -DP3FES_DECOMP="$WORK/decomp" -DP3FES_VU1_DUMPS="$VU1" >/dev/null && build "$WORK/pc" p3boot; then
		CODE=0
		timeout -k 5 300 "$WORK/pc/p3boot" --disc "$ISO" --vblanks 1800 --gpu --out "$WORK/pc-saida" >"$WORK/diagnostico" 2>&1 || CODE=$?
		{ head -c 1000000 "$WORK/diagnostico"; echo; echo "== fim do registro:"; tail -n 15 "$WORK/diagnostico"
		  echo "== codigo de saida $CODE (0: rodou os 1800 quadros; 124: passou de 5 minutos)"; } >"$OUT/diagnostico.txt"
		if [ -f "$WORK/pc-saida/frame.png" ]; then cp "$WORK/pc-saida/frame.png" "$OUT/tela_pc.png"; fi
		if [ -f "$WORK/pc-saida/frame_gpu.png" ]; then cp "$WORK/pc-saida/frame_gpu.png" "$OUT/tela_gpu.png"; fi
		tail -n 6 "$OUT/diagnostico.txt" | cut -c1-300
	else
		echo "O teste do PC nao compilou; sigo para o Xbox 360." | tee "$OUT/diagnostico.txt"
	fi
fi
[ -z "${SKIP_XEX:-}" ] || { echo "SKIP_XEX: paro aqui"; exit 0; }

step "5/7 SDK do Xbox 360 (na primeira vez compila o GCC: 30 a 90 minutos)"
checkout "$XSDK" https://github.com/xenosworks/xsdk "$XSDK_REV"
RECIPE=$(cat "$XSDK"/tools/toolchain/* | sha256sum | cut -c1-12)
XGCC="$WORK/xsdk-gcc-$RECIPE"
if [ ! -x "$XGCC/bin/powerpc-xsdk-elf-g++" ] && [ -x "$MHTRI/xsdk-gcc-$RECIPE/bin/powerpc-xsdk-elf-g++" ] && [ ! -d "$MHTRI/xsdk-gcc-work-$RECIPE" ]; then
	XGCC="$MHTRI/xsdk-gcc-$RECIPE"
	echo "usando a toolchain que o mhtri360 ja compilou"
fi
TW="$WORK/xsdk-gcc-work-$RECIPE"
if [ ! -x "$XGCC/bin/powerpc-xsdk-elf-g++" ] || { [ -d "$TW" ] && [ "$XGCC" = "$WORK/xsdk-gcc-$RECIPE" ]; }; then
	rm -rf "$TW/build/gcc"   # uma etapa interrompida no meio nao recomeca limpa
	# Os fontes antes, com novas tentativas: o script do xsdk para na primeira queda de conexao (e confere os SHA-256)
	mkdir -p "$TW/src"
	grep -oE 'https://[^ ]+\.tar\.(xz|gz)' <(sed -e "$(sed -nE 's/^(BINUTILS|GCC|NEWLIB)=(.*)/s|\\$\1|\2|g/p' "$XSDK/tools/toolchain/build.sh")" "$XSDK/tools/toolchain/build.sh") |
		xargs -P 3 -I{} sh -c 'f="$1/${2##*/}"; [ -f "$f" ] || { curl -fsSL --retry 8 --retry-all-errors --retry-delay 5 -C - -o "$f.part" "$2" && mv "$f.part" "$f"; }' _ "$TW/src" {} ||
		die "nao consegui baixar os fontes da toolchain; rode de novo"
	(cd "$XSDK" && PREFIX="$XGCC" WORK="$TW" JOBS=$JOBS bash tools/toolchain/build.sh) || {
		LOG=$(ls -t "$TW"/logs/*.log 2>/dev/null | head -n1 || true)
		[ -n "$LOG" ] && tail -n 40 "$LOG"
		die "a toolchain nao compilou"
	}
	rm -rf "$TW"
fi

step "6/7 Compilador de shaders e libxsdk"
GLSLANG="$WORK/glslang-$GLSLANG_REV"
if [ ! -x "$GLSLANG" ]; then
	checkout "$WORK/glslang-src" https://github.com/xenosworks/glslang-xenon "$GLSLANG_REV"
	# Sem o otimizador de SPIR-V: so o HLSL usa, e os shaders daqui sao GLSL
	cmake -S "$WORK/glslang-src" -B "$WORK/glslang-src/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF >/dev/null
	cmake --build "$WORK/glslang-src/build" -j "$JOBS"
	cp "$WORK/glslang-src/build/StandAlone/glslang" "$GLSLANG"
fi
# O Xenia nao termina o preenchimento da LUT de cor, e o xsdk desiste de abrir a tela; aqui vira um aviso no log
python3 - "$XSDK/src/display.c" <<'PYEOF'
import sys
old = '(unsigned)status);\n\t\treturn status;'
start = 'xsdk_log_write("display: the LUT autofill didn\'t finish: 0x%08X", '
text = open(sys.argv[1]).read()
if start + old in text:
    open(sys.argv[1], "w").write(text.replace(start + old, start + "(unsigned)status);"))
PYEOF
make -C "$XSDK" -j "$JOBS" TOOLCHAIN="$XGCC/bin/powerpc-xsdk-elf-" build/libxsdk.a build/host/libxsc.so

step "7/7 Compilando o jogo e o .xex"
same_source "$WORK/x360"
cmake -S "$CODE_DIR" -B "$WORK/x360" -G Ninja -DP3FES_DECOMP="$WORK/decomp" -DP3FES_VU1_DUMPS="$VU1" -DCMAKE_TOOLCHAIN_FILE="$XSDK/cmake/xsdk.cmake" \
	-DXSDK_TOOLCHAIN="$XGCC" -DXSDK_GLSLANG="$GLSLANG" >/dev/null
build "$WORK/x360" p3fes
cp "$WORK/x360/p3fes.xex" "$OUT/"

printf '\n\033[1;32mPRONTO: %s\033[0m\n' "$OUT"
echo "Copie a pasta inteira para o HDD do Xbox 360 (RGH/JTAG) e abra o p3fes.xex."
echo "Ela tem arquivos do seu jogo: nao distribua."
