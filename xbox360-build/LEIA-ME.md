# gow360 — God of War: Chains of Olympus / Ghost of Sparta (PSP) no Xbox 360

Port do [gow-psp-recomp](https://github.com/DrummingBird1/gow-psp-recomp) (recompilação estática MIPS → C) para o
Xbox 360, usando o SDK aberto [xsdk](https://github.com/xenosworks/xsdk). Nada do jogo está neste repositório: você
precisa da sua própria ISO (UCUS98653 ou UCUS98737).

## O que tem aqui

- O repositório é o gow-psp-recomp com os commits `xbox360:` por cima (runtime big-endian, host Xbox 360,
  renderizador na GPU Xenos, T&L por hardware, áudio, fibers).
- `xbox360-build/gow360.bat` + `gow360_build.sh`: fazem tudo no Windows (via WSL): toolchain do xsdk, glslang,
  libxsdk, recompilação do jogo e o `.xex` em `saida_xbox360\<ID>`. O código vem do próprio repositório onde esta
  pasta está (só o que está commitado), espelhado em `~/gow-psp-recomp` no disco do Linux, que compila bem mais
  rápido que `/mnt/c`. Não há mais patches para manter em dia.

## Como compilar

1. Coloque a ISO ao lado do `gow360.bat` (ou arraste-a sobre ele).
2. Escolha o perfil (ou passe como segundo argumento: `gow360.bat jogo.iso rapido`):

   | Perfil | O que muda |
   |---|---|
   | `padrao` | `-O2` em tudo: o build de sempre |
   | `rapido` | `-O3` no runtime e nos decodificadores (renderizador, vértices, áudio); o jogo fica em `-O2` |
   | `lto` | `rapido` + otimização no link (inlining entre arquivos); compila mais devagar e usa mais RAM |

   Cada perfil tem sua pasta de build (`build-<perfil>`): trocar de perfil e voltar não recompila nada.
3. Na primeira vez ele instala o WSL/Debian e compila o toolchain (demora). Depois, só recompila o que mudou; o
   jogo (MIPS → C) só é recompilado quando o recompilador, a análise do Ghidra ou o EBOOT mudam.
4. O resultado sai em `xbox360-build\saida_xbox360\UCUS98653\`: `gow360.xex` (o último build),
   `gow360_<perfil>.xex` (para comparar perfis), `image.bin`, a ISO e um `gow360_args.txt` de modelo.

## Opções de teste (`gow360_args.txt` ao lado do .xex)

| Opção | Efeito |
|---|---|
| `--renderer soft` | renderizador por software (sem GPU) |
| `--gpu-show-memory` | a GPU desenha, mas o frame volta para a memória e é mostrado de lá (diagnóstico) |
| `--gpu-no-rtt` | alvos usados como textura passam pela memória, em vez de serem lidos direto da GPU (diagnóstico) |
| `--gpu-dump N` | no frame N, salva cada alvo da GPU como `gow360_dump_*.bmp` (no Xenia, com `readback_resolve = true`) |
| `--no-tl` | transformação de vértices na CPU (sem T&L por hardware) |
| `--no-tl-join` | não junta draws com a paleta de ossos |
| `--no-tl-cache` | sem cache de vértices na GPU |
| `--gpu-sync` | draws de T&L na própria thread da GE, sem a thread de renderização (se a v12 travar ou mostrar lixo) |
| `--gpu-hwthread N` | hardware thread (0-5) da thread de renderização (padrão 4) |
| `--no-tl-memo` | refaz o hash de todas as malhas a cada draw (se aparecer geometria errada ou atrasada) |
| `--prof-every N` | mede os tempos do log em 1 de cada N frames (padrão 8; 1 = todo frame, mais lento) |
| `--no-xf` | transformação na CPU numa thread só |
| `--mute` | sem áudio |
| `--ge-hwthread N` | a thread de hardware do Xenon (0-5) onde rodam as listas de desenho (padrão 2: o núcleo 1; o jogo fica no núcleo 0) |
| `--ge-sync` | as listas de desenho rodam na thread do jogo (por padrão rodam numa thread própria, ao lado do jogo, como a GE do PSP) |
| `--fiber-spin N` | Xenia: voltas de espera ativa numa troca de thread antes de dormir no semáforo (padrão 20000; `0` = o comportamento antigo) |

No `gow360_args.txt`, `#` começa um comentário.

O log vai para `gow360.log` ao lado do .xex (ou `cache:\gow360.log` no Xenia).

## Desempenho

A cada 5 s o log mostra o FPS e onde vai o tempo de cada frame (números de exemplo):

```
[host] 28.7 fps (frame 1234)
[host] ms per frame: 9.10 display lists (geometry on the CPU + renderer), 2.30 present, 23.40 the rest (game code, waits)
[host] fiber switches per frame: 850
```

Com a GE na thread própria (o padrão), a segunda linha fica
`ms per frame: GE thread X display lists + Y present; game thread waits Z for the GE`. O frame dura o maior dos
dois lados: a thread da GE (X + Y) ou a do jogo (o frame menos Z). Z alto quer dizer que a GE é o gargalo.

- **display lists** alto: geometria e renderizador (teste `--no-tl`, `--no-tl-join`, `--no-tl-cache`).
- **the rest** alto: código do jogo ou trocas de thread. No Xenia, as fibers são threads do host que se revezam,
  e cada troca custava um semáforo emulado; com `--fiber-spin` (ligado por padrão) uma troca de ida e volta fica
  ~40x mais barata. Compare com `--fiber-spin 0` olhando o "fiber switches per frame".
- O Xenia não mede o console: o desempenho final tem que ser visto num Xbox 360 de verdade.

## Estado

Roda no Xenia: intro a 60 FPS, menu a ~50 FPS com T&L por hardware; no jogo, abaixo de 30 FPS. Há erros de
desenho com o T&L ainda sendo isolados (ver opções acima). Ainda não testado em console real.
