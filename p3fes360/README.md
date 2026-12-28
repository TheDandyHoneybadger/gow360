# Persona 3 FES (PS2) no Xbox 360: base do port

Camada big-endian para rodar no Xenon o código do
[P3FES-Decompilation](https://github.com/C-GBL/P3FES-Decompilation) (testado no commit `78bb577`).

**Ainda não é jogável:** não gera `.xex`. Hoje o programa inteiro (jogo, kernel, IOP, GS por software, VU1 e IPU) linka
em PowerPC big-endian e passa nos testes. O boot com a sua cópia do jogo ainda não foi testado.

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
```

Sem o toolchain file (`-B build/x86`), os mesmos testes rodam no x86.

Para comparar cada função do jogo entre os dois alvos (compila o jogo duas vezes; alguns minutos cada):

```
ninja -C build/x86 game_diff && ninja -C build/ppc game_diff
tests/game_diff.sh build/x86 build/ppc
```

## Boot com a sua cópia

O `p3boot` roda o jogo sem vídeo, som nem controle. Precisa da sua ISO e do `SLUS_216.21`, que está na raiz dela.

```
7z e jogo.iso SLUS_216.21
ninja -C build/x86 p3boot && ninja -C build/ppc p3boot
build/x86/p3boot --elf SLUS_216.21 --disc jogo.iso --vblanks 600 --out x86 --trace x86.txt
qemu-ppc build/ppc/p3boot --elf SLUS_216.21 --disc jogo.iso --vblanks 600 --out ppc --trace ppc.txt
cmp x86.txt ppc.txt
```

`x86/frame.png` e `ppc/frame.png` são a imagem na tela ao parar. Os `.txt` têm uma linha por quadro com o hash da RAM e
da memória de vídeo; a primeira linha diferente é onde o PowerPC se separou do x86. Não publique as pastas geradas: elas
contêm dados do jogo. Com `--smoke` no lugar de `--elf` e `--disc`, só confere se os dois param no mesmo ponto sem o jogo.

## Como funciona

A RAM do jogo continua little-endian; os registradores guardam valores nativos.

- `overlay/p3fes/ee_types.h`: o registrador de 128 bits, com as lanes na ordem do PS2, e a conversão entre RAM e valor.
- `prepare.py`: aplica essa conversão nos loads e stores do decomp e usa o caminho escalar da MMI no lugar do SSE2. Se
  um trecho mudar no decomp, para com erro em vez de gerar código errado.
- `overlay/p3fes360/words.h`: o que os dispositivos leem uns dos outros. Um quadword é sempre valor nativo; bytes são
  sempre little-endian. O DMA converte na entrada e na saída.
- `compat/`: fibers do kernel sobre o `runtime/rt_fiber.c` do gow360, arquivos sem Windows.
- Despacho: todas as funções do jogo já são C++ no decomp, então o `prepare.py` o gera das listas de endereços, sem o ELF.
- `host/`: o `p3boot` e o `game_diff`.

## Resultados

| Medida | Resultado |
|---|---|
| Testes do decomp (EE, kernel, disco, IOP, áudio, GS, VIF, VU1, IPU) e os nossos | 12 de 12 executáveis, no x86 e no PowerPC (qemu) |
| Cada função do jogo com estado aleatório, x86 contra PowerPC | 929.472 execuções idênticas (64 sementes) |
| Alcance dessa comparação | 12.272 de 14.523 entradas foram até o fim ao menos uma vez; as outras param antes nos dois |
| `p3boot --smoke` | os dois param no mesmo ciclo, com a mesma RAM |

Os testes que montam dados com `memcpy` rodam em cópias adaptadas, porque supõem um PC little-endian. Casos que precisam
dos arquivos do jogo se pulam sozinhos. Ficam de fora: as camadas `--native` do decomp, os mods e os estados salvos.

Nada foi medido em velocidade, nem rodou no console ou no Xenia.

## O que falta, em ordem

1. **Boot com o jogo:** rodar o `p3boot` acima e corrigir o que aparecer.
2. **Memória e tamanho:** o executável passa de 30 MB de código e o jogo usa 32 MB de RAM, nos 512 MB do console.
3. **xsdk:** `.xex`, controle, áudio e disco, a partir do host do gow360.
4. **Vídeo no Xenos:** o renderer do decomp usa D3D11 com rasterizer-ordered views, que o Xenos não tem. É preciso um
   renderer novo; o do gow360 serve de base, mas o GS do PS2 não é a GE do PSP.
5. **Velocidade:** o maior risco. O próprio decomp diz que o código do jogo na thread do EE é o gargalo no PC, e um
   núcleo do Xenon é bem mais lento.
