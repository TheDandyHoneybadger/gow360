# Persona 3 FES (PS2) no Xbox 360: base do port

Camada big-endian para rodar no Xenon o código do
[P3FES-Decompilation](https://github.com/C-GBL/P3FES-Decompilation) (testado no commit `78bb577`).

**Ainda não é jogável.** O `p3fes.xex` compila (39 MB: jogo, kernel, IOP, GS, VU1, IPU, vídeo, som e controle), e o jogo
inicia com a cópia do usuário no PC e no Xenia. Com o desenho pela GPU, a abertura e os menus rodaram a 100% da velocidade
no Xenia; depois os filmes também chegaram a 100%, e o 3D da tela inicial foi a 28 a 30 dos 30 quadros por segundo. Já no
dormitório ele caiu para 23, com metade do tempo do jogo à espera do VU1. Contra isso vieram as malhas sem o VU1
(`compat/meshes.cpp`, abaixo) e, depois, o jogo deixou de esperar o VU1 a cada quadro. Na partida longa mais recente
no Xenia ele ficou quase sempre em 95 a 100% da velocidade, e o que sobrou de travadas era quase tudo leitura do disco, que parava o
jogo. A leitura saiu da thread do jogo (`compat/disc_async.cpp`, abaixo), o que ainda não foi medido nele. Num console ainda não foi testado.

Aqui só há código nosso. O decomp não declara licença para o próprio código, então nada dele é copiado: o
`prepare.py` adapta os arquivos necessários a partir do **seu** checkout, na pasta de build. O jogo também vem da sua
própria cópia (SLUS_216.21, USA).

## Jeito fácil (Windows 10 ou 11)

1. Extraia o zip do port, inteiro, numa pasta nova (`tools/make_zip.sh` o gera), ou baixe o repositório inteiro.
2. Arraste a sua ISO em cima do `p3fes360.bat`. Serve `.iso` ou `.chd` da versão americana, SLUS-21621.
3. O resultado sai em `saida_xbox360`: o `p3fes.xex` e o disco em pedaços. Copie a pasta para o console.

O `.bat` instala o WSL com Debian se faltar, confere e corta o disco, baixa o decomp, e compila o
SDK e o `.xex`. Na primeira vez o SDK leva de 30 a 90 minutos, a menos que o `mhtri360.bat` já o tenha compilado. Se
parar, rode de novo: ele continua de onde estava. Com um zip novo, em qualquer pasta, só o que mudou é recompilado. Reserve uns 20 GB livres. No Linux, é `tools/build_all.sh <iso> <pasta>`.

Se aparecer `internal compiler error` ou `Segmentation fault` no compilador, quem caiu foi ele, não o código do jogo. O script refaz
só o que faltou, com menos arquivos por vez, até acabar. Se isso for comum no seu PC, cada vez num arquivo diferente, o normal é
memória ou processador instável: tire o XMP/EXPO e o overclock e teste a memória.

Com `PC_TEST=1` antes de `tools/build_all.sh`, ele também roda o jogo sozinho no PC por 1.800 quadros e deixa na mesma pasta o `diagnostico.txt`, a `tela_pc.png` e a
`tela_gpu.png` (a mesma imagem desenhada pelo caminho da GPU, num modelo dela). Se algo falhar, são eles que dizem onde.

O código principal do jogo não sai da ISO: o decomp já o traz convertido para C++. Da ISO vêm os dados, o programa
original, que o port carrega na memória, e os 114 programas do VU1 (a geometria em 3D), que o build converte e compila.

### 16:9

É o mesmo ajuste do patch conhecido do PCSX2: a proporção que o jogo usa nas câmeras passa de 4:3 para 16:9, e a imagem ocupa
a tela toda. O 3D mostra mais dos lados, sem distorcer, também no Shuffle Time, que usa uma câmera própria.

Os filmes em CG ocupam a tela toda, sem esticar: perdem 4% em cima e 4% embaixo, ou 12,5% em cima e embaixo os poucos que
não têm as barras pretas. Com `movies=whole` no `p3fes.txt`, aparecem inteiros, com barras dos lados.

Também mantêm a forma original, embora sejam 2D:

- os diálogos inteiros: janela, nome, texto e escolhas;
- os textos e quase todos os números do jogo, também nos menus e nas lojas;
- nas batalhas: o painel do grupo, a roda de comandos, as mensagens, as perguntas, a análise do inimigo, as placas com
  nome e vida, os números de dano, as marcas sobre cada um e o resultado;
- na exploração: a data com a lua, o grupo, o nome do lugar e os sinais sobre as pessoas;
- os retratos, as figuras de corpo inteiro, a persona ao fundo do menu e os rostos que cruzam a tela nos ataques (ocupam
  a largura toda e perdem um pouco em cima e embaixo);
- o logo da tela de título.

Continuam mais largos as molduras e os fundos dos menus, das lojas e das telas de salvar e de dar nome, o mapa da cidade, o
minimapa e as figuras dos andares do Tartarus. Com `wide=0` no `p3fes.txt`, tudo volta a 4:3.

### Serrilhado

O jogo desenha em 640x448. O port desenha as mesmas telas em 1280x896 e faz a média ao levar para a TV: o 3D ganha detalhe e perde
o serrilhado, e textos e menus ficam como eram. (Na primeira versão isso nunca ligava no jogo: ele limpa a tela com um recorte
de 1024x1024, e o port tomava a tela por grande demais. O `gpu_test` agora limpa como o jogo.) Quem paga é a GPU, que tinha folga; o processador faz o mesmo trabalho. Com
`scale=1` no `p3fes.txt`, volta à resolução do PS2.

### Botões do Xbox 360

O controle responde assim: A é ×, B é ○, X é □, Y é △, LB e RB são L1 e R1, LT e RT são L2 e R2. Os desenhos na tela são os
mesmos ícones do mhtri360, os do Xelu (pasta `botoes/xelu`).

No jogo, esses desenhos fazem parte das imagens e da fonte, e não há lista de onde ficam. O passo 2 do `.bat` procura no disco
os símbolos ○ × △ □ (e L1, R1, L2, R2 escritos num botão) pela forma e pela cor, e põe os ícones no lugar. Na fonte, que tem uma
cor só, entra um círculo com a letra recortada. A procura leva alguns minutos e só é feita na primeira vez. No fim, ficam em
`saida_xbox360`:

* `botoes_trocados.txt`: o que foi trocado, arquivo por arquivo;
* `botoes_trocados.png`: cada imagem antes e depois.

O △ do RUSH, na roda de comandos da batalha, é um caso à parte: está sozinho na imagem e colado à palavra. Ele é achado pelo
sprite que o jogo usa ali (o 14 do primeiro conjunto de `BTL/SND_BENC/PANEL/*BP_ALL.BIN`). Outros △ que comecem uma palavra
são trocados do mesmo jeito.

**Isso foi testado com imagens feitas para o teste, não com o disco de verdade.** Um botão que o jogo desenhe de outro jeito, ou menor que uns
18 pixels, pode ficar como era. Start, Select e o direcional não são trocados.

* Para usar os seus ícones, ponha os `.png` na pasta `botoes` (o `LEIA-ME.txt` de lá explica os nomes).
* Para voltar aos do PlayStation, tire a pasta `botoes` e rode o `.bat` de novo.
* Depois de qualquer troca, copie os `p3fes.iso.*` outra vez. A sua ISO nunca é alterada.

Ícones: "FREE Controller & Keyboard Prompts" de Nicolae (Xelu) Berbece, [Those Awesome Guys](https://thoseawesomeguys.com/prompts/), licença CC0.

### Textos do cartão de memória

As mensagens sobre o cartão de memória do PS2 falam agora do "Xbox 360 Storage": ao abrir, "Checking Xbox 360 Storage"; ao
salvar, "Saving to Xbox 360 Storage". A troca é feita na memória quando o programa é carregado (`host/wording.h`), sem mexer na
sua ISO. Os textos novos cabem no lugar dos antigos, e se algo não estiver onde se espera, nada muda e o log avisa.

### Mods

1. Ao lado do `p3fes360.bat`, crie a pasta `mods` e ponha nela a pasta do mod, já descompactada.
2. Rode o `.bat` de novo. O passo 2 diz quantos arquivos entraram; copie os `p3fes.iso.*` outra vez.

O mod precisa trazer arquivos do jogo, numa pasta `DATA`, `BTL` ou `BGM` como no disco (`DATA/CAMP/X.SPR`), ou de dentro de um
pacote (`DATA/CAMP/Y.PAK/z.tmx`). Um arquivo maior que o original não entra. Se um mod e os botões mexem no mesmo arquivo, vale o
mod. Pacotes de texturas do PCSX2 (`.png` ou `.dds` com nomes de letras e números) não servem. Tirando o mod da pasta e rodando
de novo, os originais voltam.

## Compilar e testar à mão (Linux ou WSL)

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

## O `.xex` à mão, e as opções

Precisa do [xsdk](https://github.com/xenosworks/xsdk) (testado no commit `6fc9217`) com a toolchain dele e o
glslang-xenon: `docs/GETTING_STARTED.md` do xsdk, ou o resumo em [`../docs/XBOX360.md`](../docs/XBOX360.md).

```
cmake -G Ninja -B build/xex -DP3FES_DECOMP=$HOME/p3fes -DCMAKE_TOOLCHAIN_FILE=$HOME/xsdk/cmake/xsdk.cmake -DXSDK_TOOLCHAIN=$HOME/xsdk-gcc
ninja -C build/xex p3fes
python3 tools/split_iso.py jogo.iso pasta
```

Assim o VU1 é interpretado, o que é muito lento em 3D. Para compilar os programas dele, acrescente ao `cmake` a opção
`-DP3FES_VU1_DUMPS=$HOME/vu1`, depois de criar essa pasta:

```
python3 tools/split_iso.py --elf jogo.iso ~/SLUS_216.21
python3 ~/p3fes/tools/ours/vu1/vu1_dump.py --elf ~/SLUS_216.21 --repo ~/p3fes --out ~/vu1
```

Num console RGH/JTAG, ponha `p3fes.xex` e os pedaços `p3fes.iso.000`, `.001`... na mesma pasta (o disco do console não
aceita arquivos acima de 4 GB). O `.xex` contém o código do jogo: não o publique.

O cartão de memória é `p3fes.ps2`, criado sozinho. O log é `p3fes.log`; a cada 5 segundos ele diz a velocidade e
o que ocupou cada thread (`[time]`: `ee` é o código do jogo, `ipu` o vídeo, `gs_raster` o desenho, `gs_wait` espera; `vu1 runs`: quantos programas do VU1 rodaram compilados e quantos interpretados). A linha `[ee] called from:` diz em que parte do código do jogo
o tempo foi gasto, por endereço.

CPU e GPU são medidas em separado. `[profile] at work:` dá a porcentagem do tempo em que cada thread e a GPU tiveram trabalho:
quem está mais perto de 100% é quem segura os quadros. `[gpu time]` divide a GPU em sombras e telas pequenas, opacos, misturados,
cópias e montagem da tela final, e conta os desenhos, as trocas de shader e as cópias. A GPU avisa o que começou por uma
palavra na memória, olhada a cada 2 ms. No Xenia, isso mede a thread que traduz os comandos do console, que é
onde os desenhos custam CPU, e não a placa de vídeo do PC. `[late]` conta os quadros que levaram mais de 33 ms, os que se veem como queda de FPS. `[stall]` aponta cada quadro que levou mais de 100 ms, o que cada
thread fazia e o programa do VU1 em uso. A linha `vu1 runs` também conta ossos e quadros-chave, entre parênteses os que o código original do jogo teve de calcular. `[disc]` diz quantas leituras de disco houve, o total e a mais longa. `[gpu]` diz quantos lotes, triângulos e vértices cada imagem levou.

Back+Start+LB+RB por 2 segundos sai do jogo. Um `p3fes.txt` opcional, com uma opção por linha, muda o resto:

| Opção | Efeito |
|---|---|
| `disc=ARQ`, `card=ARQ` | outros nomes para o disco e o cartão |
| `gpu=0` ou `1` | desenha por software (exato e lento) ou pela GPU (padrão 1) |
| `threads=0`, `1` ou `2` | threads que executam o VU1 e o GS (padrão 2) |
| `raster=0` a `3` | com `gpu=0`, threads que ajudam a desenhar (padrão 3) |
| `wide=1` ou `0` | 16:9, com as câmeras 3D mais abertas (padrão), ou 4:3 com barras dos lados |
| `movies=fill` ou `whole` | no 16:9, os filmes ocupam a tela, cortados em cima e embaixo (padrão), ou aparecem inteiros, com barras dos lados |
| `meshes=1` ou `0` | desenha as malhas sem o VU1 (padrão), ou tudo pelo VU1, para comparar |
| `scale=2` ou `1` | desenha as telas do jogo com o dobro de pontos em cada direção (padrão), ou com os do PS2 |
| `mute` | sem som |
| `unpaced` | sem limite de velocidade, para medir |
| `vblanks=N` | sai depois de N quadros |
| `smoke` | roda sem disco até o programa sentir falta dos dados; confere só a base |
| `fibers=0` ou `1` | como trocar entre as threads do jogo (escolhido sozinho) |

O Xenia pula, sem avisar, algumas instruções (`rldic`, `mcrf`, multiplicações de 16 bits do VMX). O `compat/crt.h` e o
código daqui as evitam; sobram 38 lugares nas bibliotecas C e C++ e um ajuste de modo por programa do VU1. O build lista quais.

`ctest --test-dir build/xex` roda os testes compilados para o console no qemu (`sudo apt install qemu-system-ppc`), sobre
um kernel substituto (`tests/xenon`): arquivos em memória, threads que se revezam, sem vídeo nem som.

## Boot com a sua cópia, no PC

O `p3boot` roda o jogo sem vídeo, som nem controle. Só precisa da sua ISO.

```
ninja -C build/x86 p3boot && ninja -C build/ppc p3boot
build/x86/p3boot --disc jogo.iso --vblanks 600 --out x86 --trace x86.txt
qemu-ppc build/ppc/p3boot --disc jogo.iso --vblanks 600 --out ppc --trace ppc.txt
cmp x86.txt ppc.txt
```

`x86/frame.png` e `ppc/frame.png` são a imagem na tela ao parar. Os `.txt` têm uma linha por quadro com o hash da RAM e
da memória de vídeo; a primeira linha diferente é onde o PowerPC se separou do x86. Não publique as pastas geradas: elas
contêm dados do jogo. Com `--smoke` no lugar de `--disc`, só confere se os dois param no mesmo ponto sem o jogo.

## Como funciona

A RAM do jogo continua little-endian; os registradores guardam valores nativos.

- `overlay/p3fes/ee_types.h`: o registrador de 128 bits, com as lanes na ordem do PS2, e a conversão entre RAM e valor.
- `prepare.py`: aplica essa conversão nos loads e stores do decomp e usa o caminho escalar da MMI no lugar do SSE2. Se
  um trecho mudar no decomp, para com erro em vez de gerar código errado.
- `overlay/p3fes360/words.h`: o que os dispositivos leem uns dos outros. Um quadword é sempre valor nativo; bytes são
  sempre little-endian. O DMA converte na entrada e na saída.
- `compat/`: fibers do kernel sobre o `runtime/rt_fiber.c` do gow360, arquivos sem Windows.
- Despacho: todas as funções do jogo já são C++ no decomp, então o `prepare.py` o gera das listas de endereços, sem o ELF.
- `host/`: a máquina montada (`machine.cpp`), os textos do cartão (`wording.h`), o `p3boot` e o `game_diff`; em `host/xenon`, o programa do console.
- `compat/xenon_tls.cpp`: na toolchain do console, a memória `thread_local` era liberada antes de seus destrutores
  rodarem, o que quebrava o fim das threads do vídeo. O arquivo acerta a ordem.
- `compat/draws.cpp`: as primitivas do GS com o mesmo estado são desenhadas juntas e, quando nada se sobrepõe na memória
  de vídeo, por várias threads, uma faixa de linhas cada. O `draws_test` compara com o desenho original, pixel a pixel.
- `overlay/p3fes360/spans.inc`: os estados que o jogo mais usa são desenhados por trechos de linha, não pixel a pixel;
  `compat/compose.cpp`: a imagem da tela, linha a linha. Resultado igual ao original, conferido pelo mesmo teste.
- `host/gpu/renderer.cpp`: o GS pela GPU. Texturas e telas são achadas pela página de memória de vídeo que ocupam; o que o
  jogo desenha fica na eDRAM do Xenos, e o que ele lê de volta como textura é copiado de lá. `model.cpp` é uma GPU em C++
  para os testes, `host/xenon/xenos.cpp` a de verdade, e `host/xenon/shaders` os shaders. Uma tela que não cabe mais na eDRAM
  vai para a memória e volta quando o jogo a usa; por isso a imagem final é montada em faixas de 128 linhas. O teste do alfa de
  destino (DATE) lê uma cópia da tela: é ele que limita as sombras ao contorno do personagem. Aproximações: alfa acima de 1 não
  se guarda, máscaras de escrita só por canal, primitivas de um mesmo lote não veem o alfa umas das outras, e o que o jogo lê da
  memória de vídeo pela CPU não inclui o que a GPU desenhou. O log conta cada caso na linha `[gpu]`.
  - Menos desenhos: até 16 lotes ficam abertos ao mesmo tempo, e uma malha entra no lote do seu material mesmo que outras
    tenham vindo depois, se a ordem não faz diferença: não tocam os mesmos pixels, ou são todas opacas e a profundidade decide.
    O jogo deixa mistura e teste de alfa ligados para tudo; quando a textura e a cor não têm transparência, a malha é desenhada
    como opaca, numa passada em vez de duas. Na sala cheia do `gpu_test`, 287 desenhos viraram 88, sem um pixel de diferença.
  - Geometria com índices: um vértice que vários triângulos usam vai uma vez só para a memória da GPU.
  - Shaders: um só com o que o caso pede. O geral tem 30 instruções por pixel; o de quase todo o 3D, 14, e sem descartar pixels.
    A redução da imagem com antisserrilhado lê os quatro pontos numa passada, em vez de quatro passadas misturadas.
- `compat/movies.cpp`: os filmes são decodificados sem emular o IPU, pelo decodificador do próprio decomp, com as contas
  pesadas refeitas em vetores do Xenon. Compensação de movimento, soma e cor dão os mesmos bytes; a IDCT difere em 1 em
  uma amostra a cada 5.500, no teste. As fatias de cada imagem e a conversão de cor são divididas entre as threads que
  ficam livres durante um filme; o resultado é igual ao de uma thread só, e fatias que se sobrepõem voltam a ser feitas em ordem.
- `compat/vu0.cpp`: as matrizes e vetores do jogo (VU0 em modo macro) em vetores do Xenon, com os mesmos bits do decomp.
  Os flags MAC e STATUS não são mantidos, porque o jogo não os lê.
- `compat/bytes.h` e `overlay/p3fes360/words.h`: comparações e cópias de blocos inteiros em vetores.
- `compat/vu1/vu1_aot_rt.h`: o que os programas do VU1 convertidos pelo gerador do decomp chamam, em vetores do Xenon. Ele
  arredonda ao mais próximo, e o PS2 trunca: o último bit pode diferir. Com essa parte trocada pela aritmética exata, o
  `vu1_aot_test` compara programas inventados com o interpretador, bit a bit; os do jogo não podem estar aqui.
  Cada bloco de um programa tem duas versões: a rápida não desvia a cada conta, só junta os sinais de resultado fora da faixa
  e pergunta uma vez no fim; se houve algum, desfaz o que gravou, e a cuidadosa refaz o bloco. Em cinco dos programas
  inventados, com 134 blocos, isso são 33% menos instruções e 57% menos comparações com desvio. `operations out of range`
  no log conta as contas refeitas uma a uma, e a linha `[vu1] programs:` diz quais programas ocuparam o VU1 e quantos blocos
  foram desfeitos.
- `compat/vu1/generator.h`: o que muda no gerador. Um laço do programa vira uma função só, em vez de uma por bloco; ao sair
  de um bloco só se grava o que alguém ainda vai ler; e um resultado que entra em outro já conferido não é conferido de novo.
  A ideia de manter os registradores em variáveis locais, e não na memória, é a mesma do mhtri360. O `vu1_bench` roda um programa
  típico escrito à mão (vértices com quatro ossos, três luzes, projeção e recorte): eram 11,9 instruções do Xenon por par do VU1,
  agora são 6,4. O `vu1_looks_test` procura resultados fora da faixa que passariam sem ser vistos.
- `compat/meshes.cpp`: os dois programas do VU1 que desenham quase todo o 3D (as malhas do RenderWare, com e sem ossos) e o
  das sombras, refeitos em C++, quatro vértices por vez. O resultado vai direto para a memória da GPU, sem passar pelo VU1,
  pelo GIF e pela fila do GS. No JIT do Xenia, num PC de teste, um lote de 60 vértices leva de 4 a 7 microssegundos, ou 12
  quando é recortado pela borda da tela. O `meshes_test` compara com um modelo do decomp: posição, cor, profundidade e
  textura iguais. A thread do VU1 lê os vértices e aplica os ossos; luz, projeção e recorte ficam com a do GS, que tinha
  folga, quase metade do trabalho para cada uma. Uma sombra que precise de recorte continua no VU1, e a linha `[mesh]` do log conta quantas.
- `overlay/p3fes360/flat.h`: a proporção do que o jogo desenha em 2D, no 16:9. Cada função que desenha uma figura ou um painel diz em
  volta de que ponto ele se estreita, e as chamadas do RenderWare movem os cantos ao copiá-los.
- `compat/disc_async.cpp`: a leitura do disco fora da thread do jogo. O PS2 lia enquanto o jogo seguia; aqui cada leitura parava
  tudo, até 18 segundos seguidos. Agora uma thread na thread de hardware 1 lê, e o jogo recebe o aviso de fim quando os dados
  chegam. `compat/host_file.cpp` pede ao sistema até 1 MB por vez: pela biblioteca C, iam pedidos de 1 KB.
- `overlay/p3fes360/own.h`: valores por thread. No console, `thread_local` chama o kernel a cada acesso, e cada pedaço de DMA
  fazia vários.
- Fila do VU1: o jogo lê um registrador do GS a cada quadro e, ali, esperava o VU1 terminar tudo, caso um programa dele
  tivesse avisado algo. Nenhum programa do jogo avisa, então ele segue em frente. Se algum avisar, o log diz (`[gs]`) e a espera volta.
  O jogo também parava quando a fila enchia; ela agora tem 12 MB, e a linha `[time]` diz quanto ele esperou e por quê.
- `host/gpu/renderer.cpp`, sombras: o jogo põe paletas nos últimos blocos antes de uma sombra. O port via a página inteira
  como reescrita e jogava a sombra fora; e, se ela ainda estava na fila, procurava-a na memória, onde só havia restos: as
  listras coloridas que piscavam no chão. A última cena do `gpu_test` repete os dois casos.
- `compat/skin.cpp`: as matrizes dos ossos de um modelo, a multiplicação de matrizes do RenderWare, a passagem dos ossos de um
  quadro-chave da animação ao próximo e a matriz de cada um, que ocupavam até um terço do código do jogo numa cena cheia. Os ossos
  de um modelo vão todos numa chamada, menos o último, que deixa os registradores como o jogo os deixaria. No JIT do Xenia, num
  PC de teste, 64 ossos levam 7 microssegundos; pelas instruções do jogo, 242. Uma versão anterior já fazia isso, mas recusava toda matriz
  com um número minúsculo, e as do jogo têm um: as marcas guardadas ao lado da primeira linha. Também só cobria um formato de
  animação que os modelos quase não usam. Arredonda ao mais próximo, então os últimos bits diferem do PS2 (até 3 em um milhão, no teste).
- `cmake/ends.py`: o Xenia traduz uma função do console na primeira vez que ela roda, e acha o fim dela lendo adiante. Um salto
  para outra função ele toma por um interno, e traduz tudo o que há no meio: os programas do VU1, feitos de funções que saltam umas para
  as outras, davam uns 10 segundos de tradução cada um, sempre ao aparecer pela primeira vez, numa mudança de tela. Uma palavra de zeros depois de
  cada função o faz parar ali. Com programas inventados do mesmo tamanho, no JIT do Xenia, quatro caíram de 42,8 para 1 segundo.
- `compat/vu1/ahead.cpp`: no console, uma thread na thread de hardware 1 passa por todos os blocos dos programas mais usados logo no
  início, sem executar nada, para que o Xenia já os tenha traduzidos quando o jogo os pedir. Se o jogo pede outro, prepara esse.
  O `vu1_looks_test` confere que nada muda no VU1. O log diz quantos ficaram prontos. Depois dos programas, a mesma thread passa pelas
  funções do próprio jogo, da maior para a menor. O Xenia traduz cada uma na primeira vez que roda, na thread do jogo: até 29 ms por função no
  teste, e uma cena nova usa centenas. O `cmake/ends.py` põe duas instruções no início das que têm 512 ou mais, para que voltem na hora
  quando chamadas sem o contexto do jogo, e o `game_diff` do console as chama todas assim antes de comparar. Não são todas de
  propósito: o Xenia guarda tudo o que traduz em 256 MB, nunca apaga nada e fecha com um erro quando eles acabam. Uma
  versão anterior preparava o jogo quase inteiro e os 114 programas, que não cabem.
- `overlay/p3fes360/unpack.h`: os dados que o VIF1 desempacota para o VU1, em vetores; o `unpack_test` compara com as regras.
  Eles vão da memória do jogo à do VU1 sem trocar a ordem dos bytes; antes trocavam duas vezes, com uma cópia a mais.
- O medidor de tempo do log lia o relógio a cada mudança de tarefa, dezenas de vezes por malha. No JIT do Xenia, o caminho de
  uma malha pelo DMA e pelo VIF1, na thread do jogo, levava 5,6 microssegundos com ele e 1,9 sem. Agora outra thread olha, a cada
  2 ms, o que cada uma faz, e o caminho leva de 1,6 a 1,8 com a medição ligada.
  O VIF1 lê cada pedaço direto da memória do jogo, e o `dma_vif1_test` compara o que sai com o caminho antigo, comando a comando.
- No console: jogo na thread de hardware 0, VU1 na 2, imagem na 3, GS na 4, som na 5 e a tradução adiantada na 1. Num filme, as threads 2 a 5 ajudam a decodificar.

## Resultados

| Medida | Resultado |
|---|---|
| Testes do decomp (EE, kernel, disco, IOP, áudio, GS, VIF, VU1, IPU) e os nossos | 32 de 32 no x86 e no PowerPC Linux (qemu), 34 de 34 com o compilador do console (qemu, kernel substituto) |
| Cada função do jogo com estado aleatório, x86 contra PowerPC | 929.472 execuções idênticas (64 sementes) |
| O mesmo, x86 contra o código do console | 14.523 execuções idênticas (1 semente) |
| Alcance da comparação com 64 sementes | 12.272 de 14.523 entradas foram até o fim ao menos uma vez; as outras param antes nos dois |
| GS pela GPU, no modelo em C++, contra o software | cenas de teste: diferença média de até 1,4 em 255 com mistura comum; `gpu_test` lista cada uma |
| Shaders do GS compilados para o Xenos, no simulador do xsdk | 18.000 pixels iguais ao modelo, a menos de 0,002 |
| `p3boot --smoke` | os três param no mesmo ciclo, com a mesma RAM e memória de vídeo; no x86 e no console, com 0 e com 2 threads |

Os testes que montam dados com `memcpy` rodam em cópias adaptadas, porque supõem um PC little-endian. Casos que precisam
dos arquivos do jogo se pulam sozinhos. Ficam de fora: as camadas `--native` do decomp, a troca de arquivos dele e os estados salvos.

Não testado: vídeo, som, controle, disco e threads num console de verdade; o jogo em si; a velocidade.

## O que falta, em ordem

1. **Conferir a GPU:** rodar no Xenia e num console, e acertar o que a imagem e a linha `[gpu]` do log mostrarem.
2. **Velocidade:** com o desenho por software, no Xenia, 10% (título) a 49% da original nas telas iniciais. O jogo já é de
   30 quadros por segundo. A GPU tira o desenho do caminho; sobram o código do jogo na abertura e os vídeos (`ipu`).
