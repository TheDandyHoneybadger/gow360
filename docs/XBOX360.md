# Port para Xbox 360

O jeito mais simples de compilar é o `xbox360-build/gow360.bat` (Windows + WSL): ver `xbox360-build/LEIA-ME.md`.

God of War: Chains of Olympus / Ghost of Sparta recompilados rodando como `.xex` nativo no
Xbox 360 com RGH/JTAG. O recompilador é o mesmo do PC; muda só o runtime.

Dois SDKs são suportados pelo mesmo código:

| | **xsdk** (recomendado) | XDK (Microsoft) |
|---|---|---|
| O que é | SDK homebrew de código aberto, MIT ([github.com/xenosworks/xsdk](https://github.com/xenosworks/xsdk)) | SDK oficial, nunca liberado ao público |
| Compilador | GCC 15 (C17/C++23), Linux ou WSL | Visual Studio 2010 |
| Saída | `gow360.xex` | `default.xex` |
| Vídeo | GPU do xsdk (quad texturizado, shaders GLSL → microcódigo Xenos) | Direct3D 9 |
| Áudio | `xsdk_audio` (6 canais float, 48 kHz) com reamostragem | XAudio2 |
| Fibers | troca de contexto em assembly PowerPC (`rt_fiber.c`) | `CreateFiber` |
| GE (listas de desenho) | thread própria (`rt_ge.c`, fila de listas e flips; `--ge-sync` desliga) | síncrona |

## O que o port muda no runtime

| Parte | PC | Xbox 360 |
|---|---|---|
| Memória guest | arena de 512 MB reservada | 32 MB RAM + 2 MB VRAM + 16 KB scratchpad |
| Endianness | LE nativo | guest continua LE na memória; 16/32 bits com `lwbrx`/`stwbrx` |
| Vídeo | SDL3 + renderer GPU | renderer de software → textura → quad 1280×720, vsync |
| Rasterização | threads do PC | 4 threads de hardware do Xenon |
| Controle | teclado + SDL | XInput/XAM, layout PSP |
| Disco | `.chd` ou `.iso` | só `.iso` |
| Vídeos (H.264) | OpenH264 | pulados (`--skip-movies`) |
| ATRAC3+ | at3_standalone | o mesmo, com leitura de bits neutra de endianness |
| PGD (GoS) | libkirk | libkirk com campos LE corrigidos |

## O que foi testado aqui (PowerPC big-endian no qemu)

- **Memória guest:** 2 milhões de operações aleatórias (todas as larguras, `lwl/lwr/swl/swr`) dão
  o mesmo resultado, byte a byte, no x86 e no PowerPC.
- **Fibers:** 50 fibers × 10 000 trocas, com recursão, ponto flutuante e VMX vivos: tudo certo.
- **Runtime inteiro** compilado para PowerPC: autoteste da VFPU 66/66 (achou e corrigiu um bug
  de endianness no próprio teste).
- **libkirk:** MAC + cifra DRM idênticos ao x86 com o patch (e diferentes sem ele).
- **ATRAC3/3+:** parsing do bitstream idêntico ao x86 em 15 000 frames.
- **Shaders** compilados para microcódigo Xenos pelo xost do xsdk.
- Tudo compila contra os headers reais do xsdk com `-mcpu=cell -mpowerpc64`.

Roda no Xenia (ver `xbox360-build/LEIA-ME.md`); ainda não rodou em console.

## Build com xsdk

Tudo dentro do Linux (no Windows: WSL com Debian).

### 1. xsdk e a toolchain (uma vez só)

Siga `docs/GETTING_STARTED.md` do xsdk, seções 1 a 5. Em resumo:

```
sudo apt install build-essential bison flex texinfo libgmp-dev libmpfr-dev libmpc-dev curl xz-utils patch python3 cmake ninja-build git
git clone https://github.com/xenosworks/xsdk.git ~/xsdk
cd ~/xsdk && tools/toolchain/build.sh          # GCC 15 para powerpc-xsdk-elf em ~/xsdk-gcc
# glslang-xenon (seção 4 do guia do xsdk), depois:
cd ~/xsdk && make -j$(nproc)                    # libxsdk.a e o compilador de shaders
```

### 2. O jogo no PC

O launcher do repo, com a sua ISO, botão **Build**. Isso gera `build/gen/<ID>_full/` (C
recompilado + `image.bin`) e baixa `build/deps/`. Se fizer isso no Windows, rode os passos
seguintes no WSL sobre o mesmo repo (`/mnt/c/...`) ou copie `build/gen` e `build/deps` para um
clone dentro do WSL.

### 3. O projeto do Xbox 360

```
python3 tools/make_x360_project.py --game coo     # ou --game gos
sh build/xenon/UCUS98653/build.sh rapido           # UCUS98737 para o GoS; perfil: padrao, rapido ou lto
```

Sai `build/xenon/<ID>/deploy/`, com `gow360.xex` e `image.bin`.

### 4. No console

Copie a pasta `deploy` para o HDD (ex.: `Hdd1:\Games\GoW360\`) e junte a ISO do UMD com o nome
`UCUS98653.iso` (ou `game.iso`). Se o dump for `.chd`:
`chdman extractdvd -i jogo.chd -o UCUS98653.iso` (ou `extractcd`, conforme o CHD).

Rode pelo Aurora / FSD / XeXMenu. O log fica em `gow360.log`, na mesma pasta. O xsdk também
manda o log pela rede para o PC: veja "Reading the log" no guia dele.

## Build com o XDK (alternativa)

```
python tools/make_x360_project.py --game coo --sdk xdk
```

Abra `build/x360/<ID>/gow360.sln` no VS2010 com o XDK, **Release | Xbox 360**. Sai
`default.xex`; o deploy é o mesmo, com `default.xex` no lugar de `gow360.xex`.

## Controles

| Xbox 360 | PSP |
|---|---|
| A / B / X / Y | ✕ / ○ / □ / △ |
| LB ou LT / RB ou RT | L / R |
| Start / Back | Start / Select |
| D-pad, analógico esquerdo | D-pad, analógico |
| Analógico direito | esquiva (L+R+direção) |
| Start ou A durante vídeo | pula o vídeo |
| Back+Start+LB+RB (2 s) | volta ao dashboard |

## Depuração

- Trava logo no boot: veja o log. `[x360]`/`[xenon]` avisam se falta `image.bin` ou a ISO.
- Imagem errada ou travamento com endereço estranho: quase sempre é endianness. Procure no
  runtime leituras de estruturas do jogo por ponteiro tipado (`*(uint32_t *)`, `memcpy` de/para
  `rt_ptr`) e troque por `rt_ld32`/`rt_st32`/`rt_r32`/`rt_w32`.
- Stack overflow numa fiber: aumente `FIBER_STACK`/`CO_STACK` (2 MB) em `rt_thread.c`/`rt_coro.c`.
- Lento: `RT_GE_THREADS=n` muda as threads de rasterização (padrão 4).

## Limitações

- Sem vídeos (cutscenes em H.264).
- Renderizador na GPU Xenos (`rt_gpu_xsdk.inc`) e T&L por hardware; `--renderer soft` volta ao de software.
- xsdk: console RGH/JTAG (o `.xex` não é assinado).

## Arquivos

- `runtime/psp_rt.h`: `RT_SPLIT_MEMORY` (memória do 360) e `RT_BIG_ENDIAN_HOST` (`rt_r*/rt_w*`, `rt_ld*/rt_st*`).
- `runtime/rt_fiber.c`: fibers do xsdk (assembly PowerPC) e do XDK (`CreateFiber`).
- `runtime/x360/xenon/`: host (`rt_host_xsdk.inc`), áudio (`rt_audio_xsdk.inc`), `main` e shaders do xsdk.
- `runtime/x360/rt_host_x360.inc`, `rt_audio_x360.inc`, `rt_x360_main.c`, `include/`: XDK.
- `runtime/x360/at3/intreadwrite.h`: leitura de bits neutra de endianness para o ATRAC.
- `tools/make_x360_project.py`: gera o projeto (xsdk: CMake + `build.sh`; XDK: `.sln`) e a pasta de deploy.
