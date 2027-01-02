# Os arquivos convertidos

Tudo em big-endian, alinhado a 32 bytes onde a GPU lê. Posições são inteiros de 16 bits em 1/768 de tile, x para leste,
y para cima e z para o sul. O centro de cada tile cai num número inteiro: o primeiro tile do mapa vai de -0,5 a 0,5.

## `maps/GGNN.e3m`: um mapa

O nome é `grupo | número << 8` em hexadecimal, como o Emerald guarda no save.

Cabeçalho de 20 palavras: `E3M1`, id, largura, altura, interior (0 ou 1), quantos pedaços, vizinhos, malhas, tiles com
relevo, alturas por lado de tile, prédios, bytes de vértices, bytes de índices, e onde começam pedaços, vizinhos, malhas,
relevo, prédios, vértices e índices.

- **Pedaço** (13 palavras): malha, material, textura, 0; x, y, z, giro, escala; centro x, y, z e raio. Ordenados por
  material e textura, para trocar pouco de shader.
- **Vizinho** (3): id, e onde o canto dele cai neste mapa (x, z).
- **Malha** (8): para perto e depois para longe, o começo dos vértices em bytes, quantos são, o começo dos índices em
  bytes, e quantos são.
- **Relevo**: os tiles (`z * largura + x`) e, para cada um, `(alturas por lado + 1)²` bytes, 255 para um tile de altura.
- **Vértice** (20 bytes): x, y, z e o chão de onde a folha nasce (16 bits); u, v (16 bits); normal e vento (8 bits);
  cor e árvore (8 bits).

Materiais: 0 e 3 cenário, 1 e 7 chão, 2 folhas, 5 plantas, 6 grama, 41 a 49 água, pedra e areia.

## `people/N.e3p`: uma pessoa, pelo número do gráfico no jogo

Cabeçalho de 11 palavras: `E3P1`, gráfico, partes, texturas, altura, bytes fixos, bytes de poses, bytes de índices, e onde
começam os três. Depois, cada parte (7 palavras: textura, poses, vértices, índices e os três começos) e cada textura
(número, bytes e um `.e3t` inteiro).

O que não muda entre poses fica à parte (8 bytes: u, v, cor); cada pose tem só posição e normal (12 bytes). A pose 0 é
parada e 1 a 12 são o passo; o shader mistura duas.

## `tex/tN.e3t`: uma textura

`E3T1`, se tem transparência (DXT5) ou não (DXT1), largura, altura, níveis; depois cada nível, com o tamanho antes.
