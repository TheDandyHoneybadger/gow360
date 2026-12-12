# Port para Xbox 360 (branch `xbox360`)

Roda o God of War: Chains of Olympus / Ghost of Sparta recompilados como `default.xex` nativo
no Xbox 360 (RGH/JTAG ou devkit). O recompilador é o mesmo do PC; muda só o runtime.

## O que muda em relação ao PC

| Parte | PC | Xbox 360 |
|---|---|---|
| Memória guest | arena de 512 MB reservada | 32 MB RAM + 2 MB VRAM + 16 KB scratchpad (`XPhysicalAlloc`) |
| Endianness | LE nativo | guest continua LE na memória; loads/stores de 16/32 bits com `lwbrx`/`stwbrx` (`rt_r32`, `rt_ld32`...) |
| Vídeo | SDL3 (janela) + renderer GPU | renderer de software → textura `LIN_A8R8G8B8` → quad D3D9 em 1280×720 |
| Rasterização | threads com SRW lock | 4 threads de hardware com eventos (`RT_GE_THREADS` muda) |
| Áudio | SDL3 | XAudio2, mesma latência (50 ms) e controle de drift |
| Controle | teclado + SDL gamepad | XInput, layout PSP |
| Fibers (threads do PSP) | 16 MB reservados cada | 2 MB comprometidos cada |
| Disco | `.chd` ou `.iso` | só `.iso` |
| Vídeos (H.264) | OpenH264 | pulados (`--skip-movies`) |
| ATRAC3+ | at3_standalone | o mesmo, com `intreadwrite.h` neutro de endianness |
| PGD (GoS) | libkirk | libkirk com campos LE corrigidos |

## Pré-requisitos

- Windows com **Visual Studio 2010** e o **Xbox 360 SDK (XDK)** instalados (a plataforma
  "Xbox 360" precisa aparecer no Configuration Manager).
- Python 3.
- O jogo já compilado **no PC** pelo launcher (botão Build). Isso gera
  `build/gen/<ID>_full/` (C recompilado + `image.bin`) e baixa `build/deps/`.

## Build

```
git checkout xbox360
python tools/make_x360_project.py --game coo     (ou --game gos)
```

Abra `build/x360/UCUS98653/gow360.sln` (CoO) ou `build/x360/UCUS98737/gow360.sln` (GoS),
escolha **Release | Xbox 360** e compile. Sai `build/x360/<ID>/Release/default.xex`.

Tudo é compilado como C++ (`/TP`): o compilador do XDK é C89 no modo C.

## Deploy

Monte uma pasta no HDD do console (ex.: `Hdd1:\Games\GoW360\`) com:

```
default.xex        <- build\x360\<ID>\Release\default.xex
image.bin          <- build\x360\<ID>\deploy\image.bin
UCUS98653.iso      <- a ISO do seu UMD (ou game.iso)
```

Se o seu dump é `.chd`, converta antes: `chdman extractdvd -i jogo.chd -o UCUS98653.iso`
(ou `extractcd`, conforme o modo em que o CHD foi criado).

Rode pelo Aurora / FSD / XeXMenu. A pasta precisa ser gravável (HDD/USB), por causa dos saves
(`ms0\PSP\SAVEDATA`) e do log.

## Controles

| Xbox 360 | PSP |
|---|---|
| A / B / X / Y | ✕ / ○ / □ / △ |
| LB ou LT / RB ou RT | L / R |
| Start / Back | Start / Select |
| D-pad, analógico esquerdo | D-pad, analógico |
| Analógico direito | esquiva (L+R+direção) |
| Start ou A durante vídeo | pula o vídeo |
| Back+Start+LB+RB (2 s) | sai para o dashboard |

## Depuração

- `game:\gow_log.txt` e `gow_log_err.txt`: toda a saída do runtime (boot, HLE, áudio, fps a cada 5 s).
- No Xenia funciona igual; o log fica na pasta do XEX.
- Travou num `rt_ptr`/load com endereço estranho: quase sempre é endianness. Procure no
  runtime leituras de estrutura do jogo por ponteiro tipado (`*(uint32_t *)`, `memcpy` de/para
  `rt_ptr`) e troque por `rt_ld32`/`rt_st32`/`rt_r32`/`rt_w32`.
- Stack overflow numa fiber: aumente `FIBER_STACK`/`CO_STACK` (2 MB) em `rt_thread.c`/`rt_coro.c`.

## Limitações conhecidas

- Sem vídeos (cutscenes em H.264). Próximo passo: compilar o decoder do OpenH264 para PPC ou
  decodificar no XMV.
- Só o renderer de software. Um backend D3D9/Xenos para o `rt_gpu` é o ganho de performance
  seguinte.
- Nada disso foi rodado em hardware ainda: compila nos dois lados (PC e um mock do XDK), mas
  APIs do XDK podem pedir ajustes no primeiro build real.

## Arquivos

- `runtime/psp_rt.h`: mapa de memória do 360, `rt_r*/rt_w*` byte-reversed, `rt_ld*/rt_st*`.
- `runtime/rt_xbox_compat.h`: `inline`, `stdint`, `isnan`/`isinf` para o compilador do XDK.
- `runtime/x360/rt_host_x360.inc`: vídeo D3D9, XInput, pacing (incluído por `rt_host.c`).
- `runtime/x360/rt_audio_x360.inc`: XAudio2 (incluído por `rt_audio.c`).
- `runtime/x360/rt_x360_main.c`: `main()`, caminhos `game:\`, stubs.
- `runtime/x360/include/`: `windows.h`, `direct.h`, `libchdr/chd.h` substitutos.
- `runtime/x360/at3/intreadwrite.h`: leitura de bits neutra de endianness para o ATRAC.
- `tools/make_x360_project.py`: gera o `.sln`/`.vcxproj` e a pasta de deploy.
