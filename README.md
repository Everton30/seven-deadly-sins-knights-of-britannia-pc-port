# The Seven Deadly Sins: Knights of Britannia — PC Port (Windows)

![Platform](https://img.shields.io/badge/Platform-Windows-blue)
![License](https://img.shields.io/badge/License-GPL--2.0-green)

Unofficial native PC port of **The Seven Deadly Sins: Knights of Britannia** (Nanatsu no Taizai, PS4, CUSA08054), by
**[Everton1989](https://github.com/Everton30)** ([YouTube: Everton Android Emuladores](https://youtube.com/@evertonandroidemuladores)).
You need your own game dump: **no game files are included**.

**[Download the latest release](../../releases/latest)** · [Português](#português) · [English](#english)

## Português

### Sobre o projeto

Port não oficial de The Seven Deadly Sins: Knights of Britannia, do PlayStation 4, para PC. O código do **seu** dump
roda direto na CPU do PC, e a parte gráfica é traduzida para Vulkan.

### Recursos

- Resolução de renderização de 720p até 4K
- AMD FSR 1
- Controles Xbox, DualShock e DualSense, além de teclado e mouse
- Launcher e menu de configurações dentro do jogo
- Carregamento do cache de shaders antes de jogar

### Requisitos

- Windows 64 bits e placa de vídeo com Vulkan
- Dump completo do seu próprio jogo: a pasta `CUSA08054`, com `eboot.bin`, `sce_module`, `sce_sys` e `Media`

### Como jogar

1. Baixe o zip em [Releases](../../releases/latest) e extraia tudo.
2. Abra `Knights of Britannia - Everton1989.exe`.
3. Em "Jogo", clique em "Escolher..." e selecione a sua pasta `CUSA08054`.
4. Clique em **JOGAR**. Na primeira vez, o port prepara o jogo a partir do seu dump, em um ou dois minutos.

### Controles do teclado

| Tecla | Função |
|---|---|
| WASD | Analógico esquerdo |
| Setas | Analógico direito |
| Espaço | X |
| Shift | Círculo |
| E | Quadrado |
| Q | Triângulo |
| IJKL | Direcional |
| Enter | Options |
| Insert (R3+L2 no controle) | Menu do port |

### Problemas

Abra uma [issue](../../issues) com a descrição do erro e o arquivo `logs/kob_log.txt`. Se a preparação falhar, mande
também o `logs/preparo.txt`. **Não envie a pasta `data`:** ela contém código do seu dump.

## English

### About

Unofficial port of the PlayStation 4 game The Seven Deadly Sins: Knights of Britannia to PC. The code from **your own**
dump runs directly on the PC's CPU, and graphics are translated to Vulkan.

### Features

- Rendering resolution from 720p to 4K
- AMD FSR 1
- Xbox, DualShock and DualSense controllers, plus keyboard and mouse
- Launcher and in-game settings menu
- Shader cache loading before the game starts

### Requirements

- 64-bit Windows and a Vulkan-capable graphics card
- A complete dump of your own game: the `CUSA08054` folder, with `eboot.bin`, `sce_module`, `sce_sys` and `Media`

### How to play

1. Download the zip from [Releases](../../releases/latest) and extract everything.
2. Run `Knights of Britannia - Everton1989.exe`.
3. Under "Jogo" (game), click "Escolher..." (choose) and pick your `CUSA08054` folder.
4. Click **JOGAR** (play). On first launch, the port prepares the game from your dump, which takes a minute or two.

### Keyboard controls

| Key | Function |
|---|---|
| WASD | Left stick |
| Arrow keys | Right stick |
| Space | Cross |
| Shift | Circle |
| E | Square |
| Q | Triangle |
| IJKL | D-pad |
| Enter | Options |
| Insert (R3+L2 on a controller) | Port menu |

### Troubleshooting

Open an [issue](../../issues) describing the problem and attach `logs/kob_log.txt`. If the preparation fails, add
`logs/preparo.txt` too. **Do not send the `data` folder:** it contains code from your dump.

## Autor / Author

Port criado por **Everton1989** ([GitHub: Everton30](https://github.com/Everton30),
[YouTube: Everton Android Emuladores](https://youtube.com/@evertonandroidemuladores)).
Este é o repositório oficial do port. Se você compartilhar ou modificar, mantenha os créditos e a licença,
e coloque o link desta página.

Port created by **Everton1989**. This is the port's official repository. If you share or modify it, keep the
credits and the license, and please link to this page.

Copyright (C) 2026 Everton1989, for the parts written for this port. The core and the other components belong to
their authors (see below).

## Credits and license

Built on [HayatoG/ps4_core](https://github.com/HayatoG/ps4_core), with graphics code derived from
[shadPS4](https://github.com/shadps4-emu/shadPS4). Licensed under the GPL-2.0; the source code is in this
repository. See [development notes (Portuguese)](README_KOB.md).

Independent fan project, not affiliated with or endorsed by the game's developers or publishers.
