#!/bin/bash
# God of War (PSP) -> Xbox 360, tudo de uma vez, dentro do WSL/Linux. Chamado pelo gow360.bat:
#   gow360_build.sh <ISO ou CHD do UMD> [pasta do .bat] [perfil]
# perfil: padrao (-O2, o build de sempre), rapido (-O3 no runtime) ou lto (rapido + LTO); cada um tem sua
# pasta de build, entao trocar de perfil e voltar nao recompila nada. Tambem pela variavel GOW360_PERFIL.
# Rodando de novo, pula o que ja esta pronto (toolchain, glslang, xsdk, recompilacao do jogo).
#
# O codigo vem da pasta onde esta pasta xbox360-build esta (o zip extraido ou um clone do gow360), copiado
# para ~/gow-psp-recomp: no disco do Linux o build e muitas vezes mais rapido que em /mnt/c.
set -euo pipefail

DISC="${1:-}"
HERE="${2:-$(cd "$(dirname "$0")" && pwd)}"
PERFIL="${3:-${GOW360_PERFIL:-padrao}}"
GOW="$HOME/gow-psp-recomp"  # o mesmo nome de antes: aproveita o jogo ja recompilado (build/gen)
XSDK="$HOME/xsdk"
XGCC="$HOME/xsdk-gcc"
GLS="$HOME/glslang-xenon"
REPO_URL=https://github.com/TheDandyHoneybadger/gow360.git
JOBS=$(nproc)
T0=$(date +%s)

step() { printf '\n\033[1;36m==== %s\033[0m  (%ds)\n' "$*" $(( $(date +%s) - T0 )); }
warn() { printf '\033[1;33maviso: %s\033[0m\n' "$*"; }
die() { printf '\n\033[1;31mERRO: %s\033[0m\n' "$*" >&2; exit 1; }
[ -n "$DISC" ] || die "uso: gow360_build.sh <ISO ou CHD> [pasta do .bat] [padrao|rapido|lto]"
[ -f "$DISC" ] || die "disco nao encontrado: $DISC"
case "$PERFIL" in padrao|rapido|lto) ;; *) die "perfil desconhecido: $PERFIL (padrao, rapido ou lto)" ;; esac
echo "perfil: $PERFIL"

step "1/8 Pacotes do Linux (pede a senha do Linux uma vez)"
PKGS="build-essential bison flex texinfo libgmp-dev libmpfr-dev libmpc-dev curl xz-utils patch python3 cmake ninja-build git mame-tools"
MISSING=$(for p in $PKGS; do dpkg-query -W -f='${Status}' "$p" 2>/dev/null | grep -q "install ok installed" || echo "$p"; done)
if [ -n "$MISSING" ]; then
	sudo apt-get update
	sudo apt-get install -y $MISSING
fi

step "2/8 xsdk"
[ -d "$XSDK/.git" ] || git clone --depth 1 https://github.com/xenosworks/xsdk.git "$XSDK"

step "3/8 Toolchain GCC 15 para o Xbox 360 (so na primeira vez: 30 a 90 minutos)"
if [ ! -x "$XGCC/bin/powerpc-xsdk-elf-g++" ]; then  # a ultima etapa (C++); as anteriores ficam marcadas e sao puladas
	TW="$HOME/xsdk-gcc-work"
	rm -rf "$TW/build/gcc"  # uma etapa final interrompida no meio nao recomeca limpa
	# o GCC com C++ usa ~1.5 GB por job; o WSL so tem metade da RAM do PC
	MEMJ=$(awk '/MemAvailable/ {printf "%d", $2 / 1500000}' /proc/meminfo)
	TJOBS=$JOBS; [ "$MEMJ" -ge 1 ] && [ "$MEMJ" -lt "$TJOBS" ] && TJOBS=$MEMJ
	echo "compilando com $TJOBS jobs"
	if ! (cd "$XSDK" && PREFIX="$XGCC" WORK="$TW" JOBS=$TJOBS bash tools/toolchain/build.sh); then
		LOG=$(ls -t "$TW"/logs/*.log 2>/dev/null | head -n1)
		[ -n "$LOG" ] && { echo; echo "--- fim de $LOG ---"; tail -n 40 "$LOG"; }
		die "a toolchain nao compilou (o motivo esta no log acima)"
	fi
	rm -rf "$TW"
fi

step "4/8 glslang-xenon (compilador de shaders)"
if [ ! -x "$XGCC/bin/glslang" ]; then
	[ -d "$GLS/.git" ] || git clone --depth 1 --branch xenon https://github.com/xenosworks/glslang-xenon.git "$GLS"
	# sem o otimizador de SPIR-V (so o HLSL usa; os shaders daqui sao GLSL): nada mais para baixar
	rm -rf "$GLS/build"
	cmake -S "$GLS" -B "$GLS/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DENABLE_OPT=OFF \
		-DGLSLANG_TESTS=OFF -DENABLE_HLSL=ON
	cmake --build "$GLS/build"
	cp "$GLS/build/StandAlone/glslang" "$XGCC/bin/"
fi

step "5/8 libxsdk"
# O Xenia nao emula o preenchimento da LUT de cor (registrador 0x1928): o xsdk espera 100 ms e desiste de abrir
# a tela. No console ele termina; aqui o timeout vira aviso, para o titulo rodar tambem no Xenia.
python3 - "$XSDK/src/display.c" <<'PYEOF'
import sys
p = sys.argv[1]
s = open(p).read()
old = 'xsdk_log_write("display: the LUT autofill didn\'t finish: 0x%08X", (unsigned)status);\n\t\treturn status;'
if old in s:
    s = s.replace(old, 'xsdk_log_write("display: the LUT autofill didn\'t finish: 0x%08X (Xenia?), going on", (unsigned)status);')
    open(p, "w").write(s)
    print("xsdk: LUT autofill timeout is now a warning")
PYEOF
make -C "$XSDK" -j"$JOBS" TOOLCHAIN="$XGCC/bin/powerpc-xsdk-elf-"

step "6/8 Codigo do gow360"
# o codigo da pasta acima desta (o zip extraido ou um clone do gow360); so sem ela, o do GitHub.
# safe.directory: o git do WSL recusa um repositorio em /mnt/c (dono: o Windows) por "dubious ownership"
G="git -c safe.directory=*"
TOP=$(cd "$HERE/.." && pwd)
SRC=$($G -C "$TOP" rev-parse --show-toplevel 2>/dev/null || true)
[ "$SRC" = "$TOP" ] || SRC=""
mkdir -p "$GOW"
if [ -n "$SRC" ] && [ -f "$SRC/tools/make_x360_project.py" ]; then
	# um clone do git: so o que esta commitado
	echo "fonte: $SRC (git: $($G -C "$SRC" log -1 --format='%h %s'))"
	[ -z "$($G -C "$SRC" status --porcelain --untracked-files=no)" ] \
		|| warn "ha mudancas nao commitadas em $SRC: o build usa so o que esta commitado"
	[ -d "$GOW/.git" ] || git init -q "$GOW"
	cd "$GOW"
	git am --abort >/dev/null 2>&1 || true  # sobra do script antigo, que aplicava patches
	$G fetch -q "$SRC" HEAD || die "nao consegui ler o git de $SRC"
	git checkout -q -f --detach FETCH_HEAD  # o espelho e substituido; o build/ fica (ignorado pelo git)
elif [ -f "$TOP/tools/make_x360_project.py" ]; then
	# uma pasta comum (o zip extraido): copia os arquivos, mantendo as datas (o build so refaz o que mudou)
	echo "fonte: $TOP (pasta)"
	tar -C "$TOP" --exclude=./build --exclude=./.git --exclude=./xbox360-build/saida_xbox360 -cf - . \
		| tar -C "$GOW" -xf - || die "nao consegui copiar o codigo de $TOP"
	cd "$GOW"
else
	echo "fonte: $REPO_URL"
	[ -d "$GOW/.git" ] || git init -q "$GOW"
	cd "$GOW"
	git fetch -q "$REPO_URL" HEAD || die "nao consegui baixar o codigo de $REPO_URL"
	git checkout -q -f --detach FETCH_HEAD
fi
[ -f tools/make_x360_project.py ] || die "o codigo em $GOW esta incompleto"
echo "espelho em $GOW"

step "7/8 Disco, EBOOT e recompilacao"
case "$DISC" in
*.chd|*.CHD)
	mkdir -p build/disc
	ISO="build/disc/$(basename "${DISC%.*}").iso"
	if [ ! -s "$ISO" ]; then
		echo "convertendo CHD para ISO (o Xbox le so .iso)..."
		chdman extractdvd -f -i "$DISC" -o "$ISO" || chdman extractraw -f -i "$DISC" -o "$ISO" \
			|| die "nao consegui converter o CHD; converta para .iso e rode de novo"
	fi ;;
*) ISO="$DISC" ;;
esac
TOOLS=build/cmake_tools_linux
cmake -S . -B "$TOOLS" -G Ninja -DGOW_TOOLS_ONLY=ON -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$TOOLS" --target gow_disc  # incremental: so recompila se o codigo dele mudou
ID=$("$TOOLS/gow_disc" --disc "$ISO" --id | head -n1 | tr -d '\r')
case "$ID" in
UCUS98653|UCES00842) US=UCUS98653 ;;
UCUS98737|UCES01401|UCES01473) US=UCUS98737 ;;
*) die "disco $ID nao e God of War: Chains of Olympus nem Ghost of Sparta" ;;
esac
echo "jogo: $ID"
mkdir -p build/eboot
EBOOT="build/eboot/${ID}_EBOOT.BIN"
"$TOOLS/gow_disc" --disc "$ISO" --id --decrypt-eboot "$EBOOT" >/dev/null
GEN="build/gen/${ID}_full"
# recompila quando o recompilador, a analise do Ghidra ou o EBOOT mudam (antes: so se faltasse o image.bin)
STAMP=$(cat recomp/*.py recomp/*.json "re/out/recomp/${US}_EBOOT.BIN.recomp.json" re/out/psp_nids_ppsspp.tsv "$EBOOT" \
	| sha256sum | cut -c1-16)
if [ ! -f "$GEN/image.bin" ] || [ "$(cat "$GEN/.gow360_stamp" 2>/dev/null)" != "$STAMP" ]; then
	echo "recompilando o jogo (MIPS -> C)..."
	python3 -I recomp/recomp.py --elf "$EBOOT" --ghidra "re/out/recomp/${US}_EBOOT.BIN.recomp.json" \
		--nids re/out/psp_nids_ppsspp.tsv --out "$GEN" --difftest 0 --boot 0 --all
	echo "$STAMP" > "$GEN/.gow360_stamp"
else
	echo "jogo ja recompilado (nada mudou)"
fi

step "8/8 Compilando o .xex (perfil $PERFIL)"
python3 tools/make_x360_project.py --id "$ID"
XSDK="$XSDK" XSDK_GCC="$XGCC" sh "build/xenon/$ID/build.sh" "$PERFIL"

OUT="$HERE/saida_xbox360/$ID"
mkdir -p "$OUT"
for f in "build/xenon/$ID/deploy/"*; do  # so o que mudou (o image.bin e grande)
	cmp -s "$f" "$OUT/$(basename "$f")" || cp "$f" "$OUT/"
done
if [ ! -f "$OUT/gow360_args.txt" ]; then
	cat > "$OUT/gow360_args.txt" <<'EOF'
# Opcoes extras do gow360 (uma por linha; "#" comeca um comentario). Tire o "#" da frente para ligar.
# Desempenho no Xenia: espera ativa antes de dormir numa troca de thread (padrao 20000; 0 = so o semaforo)
#--fiber-spin 20000
# Listas de desenho na thread do jogo (o padrao e numa thread propria, ao lado do jogo)
#--ge-sync
#--gpu-sync
# Para isolar erros de desenho:
#--renderer soft
#--gpu-show-memory
#--gpu-no-rtt
# Salva cada alvo da GPU como .bmp no frame N (no Xenia: readback_resolve = true na config):
#--gpu-dump 1000
#--no-tl
#--no-tl-join
#--no-tl-cache
#--no-tl-memo
#--prof-every 1
#--no-xf
#--mute
EOF
fi
if [ ! -f "$OUT/$ID.iso" ] || [ "$(stat -c %s "$ISO")" != "$(stat -c %s "$OUT/$ID.iso")" ]; then
	echo "copiando a ISO..."
	cp "$ISO" "$OUT/$ID.iso"
fi
printf '\n\033[1;32mPRONTO (%s, %d s): %s\033[0m\n' "$PERFIL" $(( $(date +%s) - T0 )) "$OUT"
echo "gow360.xex e o ultimo build; gow360_$PERFIL.xex fica para comparar perfis."
echo "Xbox 360 (RGH/JTAG): copie a pasta para o HDD e rode pelo Aurora. Xenia: abra o .xex."
