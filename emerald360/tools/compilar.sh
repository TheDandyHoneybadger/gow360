#!/bin/bash
# Compila o emerald360.xex do codigo: compilar.sh <pasta do emerald360> <.xex de saida>
# Na primeira vez monta a toolchain (30 a 90 minutos); depois, so o que mudou (segundos).
set -euo pipefail
HERE="$1"
XEX="$2"
WORK="${WORK:-$HOME/emerald360-work}"
XSDK="$WORK/xsdk"
XGCC="${XGCC:-$HOME/xsdk-gcc}"  # o mesmo lugar dos outros ports: se ja existe, serve
JOBS=$(nproc)
clone() {
	[ "$(git -C "$1" rev-parse HEAD 2>/dev/null)" = "$3" ] && return
	rm -rf "$1"
	git init -q "$1"
	git -C "$1" fetch -q --depth 1 "$2" "$3"
	git -C "$1" checkout -q FETCH_HEAD
}
mkdir -p "$WORK"

clone "$XSDK" https://github.com/xenosworks/xsdk.git 6fc921789543ca47eb869419dfef9fac35912999
if [ ! -x "$XGCC/bin/powerpc-xsdk-elf-g++" ]; then
	rm -rf "$WORK/gcc/build/gcc"
	MEMJ=$(awk '/MemAvailable/ {printf "%d", $2 / 1500000}' /proc/meminfo)
	TJOBS=$JOBS; [ "$MEMJ" -ge 1 ] && [ "$MEMJ" -lt "$TJOBS" ] && TJOBS=$MEMJ
	(cd "$XSDK" && PREFIX="$XGCC" WORK="$WORK/gcc" JOBS=$TJOBS bash tools/toolchain/build.sh)
	rm -rf "$WORK/gcc"
fi
if [ ! -x "$XGCC/bin/glslang" ]; then
	clone "$WORK/glslang" https://github.com/xenosworks/glslang-xenon.git d2f00185cf5feaa449f6e15c1894fb232b2b6bcd
	cmake -S "$WORK/glslang" -B "$WORK/glslang/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DENABLE_OPT=OFF \
		-DGLSLANG_TESTS=OFF -DENABLE_HLSL=ON
	cmake --build "$WORK/glslang/build"
	cp "$WORK/glslang/build/StandAlone/glslang" "$XGCC/bin/"
fi
# O Xenia nao emula o preenchimento da LUT de cor: a espera vira aviso. No console ele termina normalmente.
python3 - "$XSDK/src/display.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = 'xsdk_log_write("display: the LUT autofill didn\'t finish: 0x%08X", (unsigned)status);\n\t\treturn status;'
if old in s:
    s = s.replace(old, 'xsdk_log_write("display: the LUT autofill didn\'t finish: 0x%08X (Xenia?), going on", (unsigned)status);')
    open(p, "w").write(s)
PY
make -C "$XSDK" -j"$JOBS" TOOLCHAIN="$XGCC/bin/powerpc-xsdk-elf-"

MGBA="$WORK/mgba-0.10.5"
if [ ! -d "$MGBA" ]; then
	curl -fsSL --retry 5 -o "$WORK/mgba.tar.gz" https://github.com/mgba-emu/mgba/archive/refs/tags/0.10.5.tar.gz
	echo "91d6fbd32abcbdf030d58d3f562de25ebbc9d56040d513ff8e5c19bee9dacf14  $WORK/mgba.tar.gz" | sha256sum -c -
	tar -xzf "$WORK/mgba.tar.gz" -C "$WORK"
fi
cmake -S "$HERE" -B "$WORK/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DMGBA="$MGBA" \
	-DCMAKE_TOOLCHAIN_FILE="$XSDK/cmake/xsdk.cmake" -DXSDK_TOOLCHAIN="$XGCC"
cmake --build "$WORK/build"
cp "$WORK/build/emerald360.xex" "$XEX"
