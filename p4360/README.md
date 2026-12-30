# Persona 4 (PS2) no Xbox 360

Port do Persona 4 americano (SLUS_217.82) para o Xbox 360, por recompilação estática: o programa do PlayStation 2 é
convertido para C++ e compilado para o console.

**Está no começo: o jogo de verdade ainda não rodou.** Tudo aqui foi testado com um programa pequeno feito para o teste.

De onde vem cada parte:

| Parte | De onde |
|---|---|
| kernel, disco, som, controle, cartão, GS, VU1, vídeo e o programa do console | o port do Persona 3 FES (`p3fes360`), adaptado pelo `port.py` |
| o recompilador e parte do PS2 emulado | [P3FES-Decompilation](https://github.com/C-GBL/P3FES-Decompilation), baixado no build |
| onde fica cada função do jogo, e o nome dela | [Persona4-Decompilation](https://github.com/Raikaru/Persona4-Decompilation), baixado no build |
| o código do jogo | a **sua** cópia do disco, no seu PC |

Nada do jogo está neste repositório, e o que o build gera contém o jogo: não distribua.

## Como usar (Windows 10 ou 11)

1. Extraia o zip inteiro numa pasta nova. A pasta `p3fes360` tem de estar dentro dela (no zip do `tools/make_zip.sh` já está).
2. Arraste a sua ISO em cima do `persona4.bat`. Serve `.iso` ou `.chd`.
3. O resultado sai em `saida_xbox360`:

| Arquivo | O que é |
|---|---|
| `persona4.xex` e `persona4.iso.000` a `.004` | o port: vão juntos para o console ou para o Xenia |
| `relatorio.txt` | o que o recompilador achou no programa e o que ainda não sabe converter |
| `diagnostico.txt`, `tela_pc.png`, `tela_gpu.png` | 1.800 quadros do jogo rodados sozinhos no PC, sem controle |

Se parar, rode de novo: ele continua de onde estava. Na primeira vez o SDK do Xbox 360 leva de 30 a 90 minutos; se o
`p3fes360.bat` ou o `mhtri360.bat` já o compilou, ele é aproveitado. Reserve uns 20 GB livres.

No Linux: `tools/build_all.sh <iso> <pasta>`. `PC_TEST=0` pula o teste no PC, `SKIP_XEX=1` para antes do SDK.

As opções do `persona4.txt`, ao lado do `.xex`, são as do `p3fes.txt`. A diferença é o 16:9, que vem desligado: `wide=1` abre
as câmeras 3D, mas os menus e os diálogos ainda saem esticados.

## Como funciona

- `port.py` monta o código-fonte a partir do `p3fes360` e do P3FES-Decompilation. Cada mudança é conferida: se um trecho não
  estiver como se espera, ele para. O `p3fes360` não é alterado.
- `tools/program.py` lê o programa do jogo a partir das 13.102 funções do decomp: segue todos os desvios, acha as tabelas dos
  `switch`, as funções que só são chamadas por ponteiro e os dados no meio do código.
- `tools/vu1.py` tira do programa os programas do VU1 (a geometria em 3D). Um que seja igual, byte a byte, a um do Persona 3 FES
  fica com o endereço que tinha lá, e assim usa as malhas já refeitas para ele.
- `tools/recompile.py` faz tudo isso em ordem e gera o C++. Uma instrução que o recompilador não conhece vira uma parada com
  mensagem, só quando o jogo chega nela, e aparece no `relatorio.txt`.

## Teste

```
sudo apt install gcc-mipsel-linux-gnu g++-powerpc-linux-gnu qemu-user cmake ninja-build
python3 tests/whole_way.py --p3fes360 ../p3fes360 --p3 ~/p3fes --work /tmp/p4 --ppc
```

Compila um programa de PS2 inventado (`tests/program.c` e `.S`), grava num disco, passa por todo o caminho acima, inicia no
kernel do port e compara o que ele calcula com o mesmo C compilado para o PC, no x86 e no PowerPC.

## O que falta

1. **Rodar com o programa de verdade** e resolver o que o `relatorio.txt` e o `diagnostico.txt` mostrarem.
2. **Velocidade:** no Persona 3, partes do jogo foram refeitas à mão (ossos, animação, matrizes, filmes). Aqui elas ainda
   rodam como no PS2; o nome das funções no decomp do P4 deve ajudar a achá-las.
3. O que no Persona 3 depende de endereços do jogo: 2D na proporção certa em 16:9, textos do cartão de memória, botões do Xbox 360 e mods.
