# Persona 3 FES (PS2) no Xbox 360: base do port

Camada big-endian para rodar no Xenon o código do
[P3FES-Decompilation](https://github.com/C-GBL/P3FES-Decompilation) (testado no commit `78bb577`).

**Ainda não é jogável:** não gera `.xex`. Hoje o núcleo da CPU do PS2 (EE) calcula certo em PowerPC big-endian e todo
o código do jogo compila para ele.

Aqui só há código nosso. O decomp não declara licença para o próprio código, então nada dele é copiado: o
`prepare.py` adapta os arquivos necessários a partir do **seu** checkout, na pasta de build. O jogo também vem da sua
própria cópia (SLUS_216.21, USA).

## Compilar e testar (Linux ou WSL)

```
sudo apt install g++-powerpc-linux-gnu qemu-user cmake ninja-build python3
git clone https://github.com/C-GBL/P3FES-Decompilation ~/p3fes
cd p3fes360
cmake -G Ninja -B build/ppc -DP3FES_DECOMP=$HOME/p3fes -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/ppc-linux.cmake
ninja -C build/ppc && ctest --test-dir build/ppc
ninja -C build/ppc p3_game      # o código do jogo inteiro; alguns minutos
```

Sem o toolchain file, os mesmos testes rodam no x86, para comparar.

## Como funciona

A RAM do jogo continua little-endian; os registradores guardam valores nativos.

- `overlay/p3fes/ee_types.h`: o registrador de 128 bits, com as lanes na ordem do PS2, e a conversão entre RAM e valor.
- `prepare.py`: aplica essa conversão nos loads e stores do decomp e usa o caminho escalar da MMI no lugar do SSE2. Se
  um trecho mudar no decomp, para com erro em vez de gerar código errado.
- `tests/guest_bytes.cpp`: 1 milhão de acessos aleatórios contra um modelo byte a byte da RAM.

## Resultados

| Medida | Resultado |
|---|---|
| Testes do EE do decomp, vetores do PCSX2 e o teste acima | 5 de 5 executáveis, no x86 e no PowerPC (qemu) |
| Código do jogo para PowerPC | 281 de 281 arquivos, cerca de 29 MB (`-Os`) |
| Runtime (fora D3D11 e ferramentas) | 85 de 117 arquivos compilam; compilar não prova que estão certos em big-endian |

Nada foi medido em velocidade, nem rodou no console ou no Xenia.

## O que falta, em ordem

1. **Kernel:** fibers em PowerPC (dá para usar o `rt_fiber.c` do gow360), arquivos e relógio sem Windows. Objetivo:
   dar boot sem vídeo no qemu e comparar a RAM com a do PC.
2. **GS, VIF, VU1, IOP e formatos em big-endian:** revisar cada leitura da RAM por ponteiro.
3. **xsdk:** `.xex`, controle, áudio e disco, a partir do host do gow360.
4. **Vídeo no Xenos:** o renderer do decomp usa D3D11 com rasterizer-ordered views, que o Xenos não tem. É preciso um
   renderer novo; o do gow360 serve de base, mas o GS do PS2 não é a GE do PSP.
5. **Velocidade:** o maior risco. O próprio decomp diz que o código do jogo na thread do EE é o gargalo no PC, e um
   núcleo do Xenon é bem mais lento.
