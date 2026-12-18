# gow360 — God of War: Chains of Olympus / Ghost of Sparta (PSP) no Xbox 360

Port do [gow-psp-recomp](https://github.com/DrummingBird1/gow-psp-recomp) (recompilação estática MIPS → C) para o
Xbox 360, usando o SDK aberto [xsdk](https://github.com/xenosworks/xsdk). Nada do jogo está neste repositório: você
precisa da sua própria ISO (UCUS98653 ou UCUS98737).

## O que tem aqui

- A branch principal é o gow-psp-recomp com os commits `xbox360:` por cima (runtime big-endian, host Xbox 360,
  renderizador na GPU Xenos, T&L por hardware, áudio, fibers).
- `xbox360-build/gow360.bat` + `gow360_build.sh`: fazem tudo no Windows (via WSL/Debian): toolchain do xsdk, glslang,
  libxsdk, aplicação dos patches, recompilação e o `.xex` em `saida_xbox360\<ID>`.
- `xbox360-build/patches/`: os mesmos commits em forma de patch, que o script aplica sobre o repositório original.

## Como compilar

1. Coloque a ISO ao lado do `gow360.bat` (ou arraste-a sobre ele).
2. Rode o `gow360.bat`. Na primeira vez ele instala o WSL/Debian e compila o toolchain (demora).
3. O resultado sai em `xbox360-build\saida_xbox360\UCUS98653\` (o `.xex`, o `image.bin` e a ISO).

## Opções de teste (`gow360_args.txt` ao lado do .xex)

| Opção | Efeito |
|---|---|
| `--renderer soft` | renderizador por software (sem GPU) |
| `--no-tl` | transformação de vértices na CPU (sem T&L por hardware) |
| `--no-tl-join` | não junta draws com a paleta de ossos |
| `--no-tl-cache` | sem cache de vértices na GPU |
| `--no-xf` | transformação na CPU numa thread só |
| `--mute` | sem áudio |

O log vai para `gow360.log` ao lado do .xex (ou `cache:\gow360.log` no Xenia).

## Estado

Roda no Xenia: intro a 60 FPS, menu a ~50 FPS com T&L por hardware. Há erros de desenho com o T&L ainda sendo
isolados (ver opções acima). Ainda não testado em console real.
