#!/bin/bash
# Da ISO ao .xex, dentro do WSL ou do Linux. Chamado pelo persona4.bat:
#   build_all.sh <disco .iso ou .chd> <pasta de saida>
# Rodando de novo, pula o que ja esta pronto. PC_TEST=0 pula o teste do jogo no PC; SKIP_XEX=1 para antes do Xbox 360.
# O port do Persona 3 FES, de onde vem o console emulado, fica em p3fes360 aqui dentro, ou onde P3FES360 disser.
set -euo pipefail

DISC="${1:?uso: build_all.sh <disco> <pasta de saida>}"
OUT="${2:?uso: build_all.sh <disco> <pasta de saida>}"
SRC="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${P4360_WORK:-$HOME/p4360-build}"
P3WORK="${P3FES360_WORK:-$HOME/p3fes360-build}"   # o que o p3fes360 e o mhtri360 ja compilaram ou copiaram serve aqui
MHTRI="${MHTRI360_WORK:-$HOME/mhtri360-build}"
XSDK="$WORK/xsdk"
P3_REV=78bb5776f701caebdcf802488effb385208a1442
P4_REV=88a61dbb8cbb09eff7a8f8fbaa10734838a84f84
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
	if [ -n "$from" ] && [ "$from" != "$GAME/src" ]; then rm -rf "$1"; fi
}
[ -f "$DISC" ] || die "disco nao encontrado: $DISC"
for f in port.py tools/recompile.py tools/program.py tools/vu1.py tools/split_iso.py; do
	[ -f "$SRC/$f" ] || die "a pasta $SRC esta incompleta: falta $f. Extraia o zip inteiro numa pasta nova e use o .bat de dentro dela"
done
P3PORT=
for d in "${P3FES360:-}" "$SRC/p3fes360" "$SRC/../p3fes360" "$P3WORK/src"; do
	if [ -n "$d" ] && [ -f "$d/host/machine.cpp" ] && [ -f "$d/runtime/rt_fiber.c" ]; then P3PORT="$(cd "$d" && pwd)"; break; fi
done
[ -n "$P3PORT" ] || die "falta o port do Persona 3 FES: ponha a pasta p3fes360 dentro de $SRC"
echo "Base: $P3PORT"
mkdir -p "$WORK" "$OUT"
GAME="$WORK/game"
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
	rm -f "$OUT/.disco_ok" "$OUT"/persona4.iso.[0-9][0-9][0-9]
	python3 "$SRC/tools/split_iso.py" "$ISO" "$OUT" || die "o disco nao serve, ou faltou espaco (o motivo esta acima)"
	echo "$MARK" >"$OUT/.disco_ok"
fi

step "3/7 Recompilando o programa do jogo para C++"
checkout "$WORK/p3" https://github.com/C-GBL/P3FES-Decompilation "$P3_REV"
checkout "$WORK/p4" https://github.com/Raikaru/Persona4-Decompilation "$P4_REV"
ELF="$WORK/SLUS_217.82"
python3 "$SRC/tools/split_iso.py" --elf "$ISO" "$ELF.new"
if cmp -s "$ELF.new" "$ELF"; then rm "$ELF.new"; else mv "$ELF.new" "$ELF"; fi
python3 -I "$SRC/tools/recompile.py" --elf "$ELF" --p3fes360 "$P3PORT" --p3 "$WORK/p3" --p4 "$WORK/p4" --out "$GAME" || die "a recompilacao parou (o motivo esta acima)"
cp "$GAME/program/report.txt" "$OUT/relatorio.txt"
OPTIONS=(-G Ninja -DP3FES_DECOMP="$WORK/p3" -DP4_PROGRAM="$GAME/program" -DP3FES_VU1_DUMPS="$GAME/vu1")

step "4/7 Teste no PC -> diagnostico.txt e tela_pc.png"
if [ "${PC_TEST:-1}" = 0 ]; then
	echo "Pulado (PC_TEST=0)"
else
	# Uma falha aqui nao impede o .xex: o que aparecer fica no diagnostico
	rm -rf "$WORK/pc-saida" "$OUT/tela_pc.png" "$OUT/tela_gpu.png"
	same_source "$WORK/pc"
	if cmake -S "$GAME/src" -B "$WORK/pc" "${OPTIONS[@]}" >/dev/null && build "$WORK/pc" p4boot; then
		CODE=0
		timeout -k 5 300 "$WORK/pc/p4boot" --disc "$ISO" --vblanks 1800 --gpu --out "$WORK/pc-saida" >"$WORK/diagnostico" 2>&1 || CODE=$?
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
for d in "$P3WORK" "$MHTRI"; do
	if [ ! -x "$XGCC/bin/powerpc-xsdk-elf-g++" ] && [ -x "$d/xsdk-gcc-$RECIPE/bin/powerpc-xsdk-elf-g++" ] && [ ! -d "$d/xsdk-gcc-work-$RECIPE" ]; then
		XGCC="$d/xsdk-gcc-$RECIPE"
		echo "usando a toolchain que ja estava em $d"
	fi
done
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
if [ ! -x "$GLSLANG" ] && [ -x "$P3WORK/glslang-$GLSLANG_REV" ]; then GLSLANG="$P3WORK/glslang-$GLSLANG_REV"; fi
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
cmake -S "$GAME/src" -B "$WORK/x360" "${OPTIONS[@]}" -DCMAKE_TOOLCHAIN_FILE="$XSDK/cmake/xsdk.cmake" \
	-DXSDK_TOOLCHAIN="$XGCC" -DXSDK_GLSLANG="$GLSLANG" >/dev/null
build "$WORK/x360" persona4
cp "$WORK/x360/persona4.xex" "$OUT/"

printf '\n\033[1;32mPRONTO: %s\033[0m\n' "$OUT"
echo "Copie a pasta inteira para o HDD do Xbox 360 (RGH/JTAG) e abra o persona4.xex."
echo "Ela tem arquivos do seu jogo: nao distribua."
