# Pokémon Emerald em 3D no Xbox 360

A ideia do [superdream](https://github.com/achimala/superdream), sem o aplicativo de iOS: o cartucho do Pokémon Emerald
roda por baixo, num emulador de GBA, e por cima se desenha o mesmo mundo em 3D. O programa lê da memória do jogo onde
estão o herói e as outras pessoas, e os desenha nos mapas 3D do superdream, convertidos para o Xbox 360.

## Como usar

1. Arraste o `.gba` (ou `.zip`) do **Pokémon Emerald americano** para cima do `emerald360.bat`.
   Se houver um `.sav` de mesmo nome ao lado, ele vai junto.
2. Na primeira vez são baixados 661 MB de arte do superdream. É preciso ter uns 7 GB livres durante a conversão.
3. Copie a pasta `saida_emerald360` inteira (1,3 GB) para o HD do Xbox 360 (RGH/JTAG) e abra o `emerald360.xex`.

Da segunda vez em diante só é refeito o que mudou. O `.xex` já vem pronto em `pronto/`, sem compilar nada.
Cartuchos de outras línguas guardam tudo em outros endereços e não servem; uma tradução feita sobre o americano
costuma servir.

| Controle | No jogo |
| --- | --- |
| Analógico esquerdo ou direcional | andar |
| A / B (ou X) | A / B |
| Start / Back | Start / Select |
| LB / RB | L / R |
| Gatilho direito | acelera enquanto apertado |
| Y | troca entre o mundo 3D e a imagem do GBA |
| Apertar o analógico esquerdo | mostra os tempos da GPU e da CPU |
| Start + Back + LB + RB | sai |

`opcoes.txt`, ao lado do `.xex`: `suavizacao=1` tira o serrilhado suavizado (2x) e `sombras=0` tira as sombras; os dois
aliviam a GPU. Sem nenhum `.gba` na pasta, o programa vira um passeio pelos mapas: o analógico anda, A muda de lugar e X
troca a pessoa.

## O que é 3D e o que não é

Em 3D: os 521 mapas do pacote, por dentro e por fora, com as 131 pessoas que têm modelo. Por cima ficam os textos e menus
do próprio jogo. Quem não tem modelo (Pokémon no mapa, bolas, pedras) aparece com o desenho do GBA, de pé no lugar certo.
Quando um telhado ou uma árvore tampa o herói, aparece a silhueta dele.

Ainda na imagem do GBA: batalhas, bolsa, Pokédex, equipe e a abertura, além dos mapas que o pacote não tem. O
superdream tem batalhas em 3D com modelos próprios; são o próximo passo natural.

## O que foi testado

No Xenia, com um cartucho de teste feito para isto, que preenche a memória como o Emerald: andar, pessoas, caixa de
texto, escurecimento da tela e a volta para a imagem do GBA. **Ainda não rodou com o Emerald de verdade nem num Xbox 360
de verdade.** O som e o save estão prontos, mas também só vão ser postos à prova aí.

O pior lugar medido tem uns 420 mil triângulos na cena e 290 mil nas sombras; a maioria fica bem abaixo disso. O jogo
segue o relógio do som numa thread própria, então um quadro 3D demorado não deixa o jogo lento.

## Para mexer no código

`COMPILAR=1 bash emerald360_build.sh <rom.gba>` compila o `.xex` do código. Na primeira vez monta a toolchain (30 a 90
minutos); depois, só o que mudou. `tools/compilar.sh <esta pasta> <saida.xex>` faz só essa parte.

| Arquivo | O que faz |
| --- | --- |
| `src/emu.c` | o mGBA: emulação, som e save, cada um na sua thread |
| `src/emerald.c` | lê a memória do Emerald: pessoas, mapa, texto e escurecimento |
| `src/assets.c` | carrega mapas e pessoas do HD, e larga os que ficaram para trás |
| `src/render.c` | desenha: sombras, mundo, silhueta e a camada de texto |
| `src/viewer.c` | o passeio sem cartucho |
| `tools/pack360.cpp` | converte o pacote do superdream ([FORMATO.md](FORMATO.md)) |

## Créditos e licenças

Os mapas e as pessoas são de Anshu Chimala e dos artistas do superdream, sob **CC BY-NC 4.0**: uso não comercial e com
crédito. Por isso a arte não está aqui; o `.bat` a baixa de onde eles a publicam. A luz dos shaders é adaptada da parte
MIT do superdream; nada foi copiado da parte dele que é PolyForm Noncommercial. O mGBA é MPL 2.0 e entra sem mudanças.
A lista completa está em `pronto/CREDITOS.txt`. O jogo, os saves e a arte convertida nunca entram no repositório.
