#!/bin/bash
# God of War (PSP) -> Xbox 360, tudo de uma vez, dentro do WSL/Linux. Chamado pelo gow360.bat:
#   gow360_build.sh <ISO ou CHD do UMD> <pasta do .bat>
# Rodando de novo, pula o que ja esta pronto (toolchain, glslang, xsdk, recompilacao).
set -euo pipefail

DISC="$1"
HERE="${2:-$(cd "$(dirname "$0")" && pwd)}"
GOW="$HOME/gow-psp-recomp"
XSDK="$HOME/xsdk"
XGCC="$HOME/xsdk-gcc"
GLS="$HOME/glslang-xenon"
BASE=63f16a04065bf21ac1d444fda1324af38a0194f9   # o commit em que os patches foram feitos
JOBS=$(nproc)

step() { printf '\n\033[1;36m==== %s\033[0m\n' "$*"; }
die() { printf '\n\033[1;31mERRO: %s\033[0m\n' "$*" >&2; exit 1; }
[ -f "$DISC" ] || die "disco nao encontrado: $DISC"

step "1/8 Pacotes do Linux (pede a senha do Debian uma vez)"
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

step "6/8 gow-psp-recomp com os patches do Xbox 360"
[ -d "$GOW/.git" ] || git clone https://github.com/DrummingBird1/gow-psp-recomp "$GOW"
cd "$GOW"
git config user.name gow360; git config user.email gow360@local  # git am precisa de uma identidade
git am --abort >/dev/null 2>&1 || true  # um "git am" que ficou pela metade numa execucao anterior
if git rev-parse -q --verify xbox360 >/dev/null; then
	git checkout -q xbox360
else
	git checkout -q -b xbox360 "$BASE"
fi
ls "$HERE"/patches/[0-9][0-9][0-9][0-9]-*.patch >/dev/null 2>&1 || die "faltam os patches em $HERE/patches"
for p in "$HERE"/patches/[0-9][0-9][0-9][0-9]-*.patch; do  # so os que ainda nao entraram (pacotes novos trazem correcoes)
	subj=$(sed -n 's/^Subject: \[PATCH[^]]*\] //p' "$p" | head -n1)
	DONE=$(git log --format=%s)  # numa variavel: "git log | grep -q" falha com pipefail (SIGPIPE)
	if grep -qF -- "$subj" <<<"$DONE"; then continue; fi
	echo "aplicando $(basename "$p")"
	git am -q "$p" || { git am --abort; die "patch $(basename "$p") nao aplicou"; }
done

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
if [ ! -x "$TOOLS/gow_disc" ]; then
	cmake -S . -B "$TOOLS" -G Ninja -DGOW_TOOLS_ONLY=ON -DCMAKE_BUILD_TYPE=Release
	cmake --build "$TOOLS" --target gow_disc
fi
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
if [ ! -f "$GEN/image.bin" ]; then
	python3 -I recomp/recomp.py --elf "$EBOOT" --ghidra "re/out/recomp/${US}_EBOOT.BIN.recomp.json" \
		--nids re/out/psp_nids_ppsspp.tsv --out "$GEN" --difftest 0 --boot 0 --all
fi

step "8/8 Compilando o .xex"
python3 tools/make_x360_project.py --id "$ID"
XSDK="$XSDK" XSDK_GCC="$XGCC" sh "build/xenon/$ID/build.sh"

OUT="$HERE/saida_xbox360/$ID"
mkdir -p "$OUT"
cp "build/xenon/$ID/deploy/"* "$OUT/"
if [ ! -f "$OUT/$ID.iso" ] || [ "$(stat -c %s "$ISO")" != "$(stat -c %s "$OUT/$ID.iso")" ]; then
	echo "copiando a ISO..."
	cp "$ISO" "$OUT/$ID.iso"
fi
printf '\n\033[1;32mPRONTO: %s\033[0m\n' "$OUT"
echo "Copie essa pasta para o HDD do Xbox 360 (RGH/JTAG) e rode o gow360.xex pelo Aurora."
