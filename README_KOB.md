# The Seven Deadly Sins: Knights of Britannia (CUSA08054) no PC

Port nativo sobre o [ps4_core](https://github.com/HayatoG/ps4_core) (commit `404c589`).
O código x86-64 do jogo roda direto no PC; as chamadas de sistema do PS4 caem no runtime em C do ps4_core e nos arquivos do KoB, e a GPU fica com a camada do shadPS4 que o núcleo já traz.

Nenhum arquivo da Sony vem aqui. Você precisa do seu dump: `eboot.bin`, `sce_module/`, `Media/` e `sce_sys/`.

## Situação

**Verificado nesta entrega (Linux, sem placa de vídeo):**

- **Imports:** todos os 833 imports de sistema têm resposta (`scripts/kob_coverage.py`).
- **Link:** o eboot e os 12 módulos ficam numa imagem única (formato G3PROBE6). Os 8 plugins do Mono iniciam quando o jogo pede.
- **Boot do jogo:** com a GPU trocada por um stub, iniciam a libc, o Fios2, o `mono-ps4` e o `MonoAssembliesPS4`. Depois roda o `main` do Unity: o Mono carrega o `mscorlib` e instala os handlers do coletor de lixo, e o player cria as threads. A execução para em `sceVideoOutOpen`, o primeiro passo que precisa da GPU.
- **Plugins:** 7 dos 8 iniciam com o código real. O `UnityNpToolkit2.prx` só inicia com os argumentos que o Mono passa.
- **Testes:** o teste do KoB (`tests/test_kob.c`) tem 112 verificações e todas passam. Os testes C e Python do núcleo também passam.

**Jogável no Windows (25/11/2026):** com as correções abaixo, o jogo roda no PC do teste (RTX 3060 Ti, CPU sem SSE4A). O teste confirmou o som, o filme de abertura, os menus, a jogabilidade, o controle e um troféu desbloqueado. Foi uma sessão de cerca de 9 minutos sem travar. Não chegou a ser testado: um save gravado e depois carregado em outra sessão, sessões longas e outros PCs. O log mostra pressão de memória no cache de texturas (cerca de 3,6 GiB de um orçamento de 2,6 GiB, numa placa de 8 GB). Ele descarta imagens e o jogo segue.

Os quatro arquivos C++ alterados na GPU passaram no `g++ -fsyntax-only` e no `clang++ -fsyntax-only`. O clang 18 só acusa `-Winvalid-constexpr` em `regs_shader.h`, que é do núcleo; os clang mais novos não acusam isso em C++23. Os 33 arquivos C do `tlg-probe.exe` compilam para Windows (clang 18 com alvo `x86_64-w64-windows-gnu` e os cabeçalhos do MinGW-w64, com `-Wall -Wextra -Werror`), sem erro nem aviso. Nenhum símbolo aparece definido duas vezes, e os que faltam vêm da GPU, da API do Windows, da CRT, do winpthreads, do SDL3, do FFmpeg, do Vulkan e da LibAtrac9.

**Primeiro build no Windows (25/11, MSYS2):** o CMake parou na geração porque faltavam os `.rc` do port. O núcleo não traz esses arquivos, cada jogo traz os seus. Agora o port tem `packaging/windows/tlg-probe.rc`, `tlg-gpu-capabilities.rc` e `play.rc`, com o manifesto e os dados de versão. Ainda não há ícone: o KoB não tem arte própria, e a janela usa o `icon0.png` do dump. Com eles, a GPU e o `tlg-probe.exe` compilaram e linkaram no MSYS2.

**Primeira execução no Windows (25/11, RTX 3060 Ti, CPU sem SSE4A):**

- **O que funcionou:** a reescrita de ISA e a proteção da red zone, o Vulkan e a janela, a libc, o Fios2, o Mono (`mscorlib` e os assemblies) e o player do Unity, com as threads de trabalho e o `UnityGfxDeviceWorker`.
- **Onde parou:** tela preta. O relatório de travamento mostrou a thread `main` esperando o `SuspendSemaphore` do Mono para sempre. Era a primeira coleta de lixo: o Mono manda o SIGUSR1 a cada thread e espera todas responderem. As threads ociosas do Mono estavam paradas em esperas do runtime (os `sem_t`). No Windows, uma thread parada dentro do kernel não pode ser desviada, então o handler só rodaria quando a espera acabasse, e ela só acabaria depois da coleta.
- **Correção:** depois que o jogo instala o SIGUSR1, as esperas do runtime acordam a cada 10 ms. São elas: semáforos do kernel e `sem_t`, mutex, variável de condição, rwlock, event flag e `sleep`. A cada volta, a espera roda o raise pendente da thread sem segurar as suas travas. Quem chama o `sceKernelRaiseException` não espera mais. Uma thread em código do jogo é desviada na hora. Uma thread em código do runtime ou do Windows fica com o raise pendente, e uma thread auxiliar tenta de novo a cada 1 ms.
- **Testes da correção:** o `kob-test` ganhou um teste que segura uma thread em cada tipo de espera e confere se o handler roda nela em poucos milissegundos e se a espera termina normalmente depois. O handler do teste confirma recebendo como o do Mono (um semáforo do kernel e um `sem_t`); agora são 224 verificações. O caminho do Windows compila sem aviso, mas ainda precisa rodar no PC.
- **No log:** as 12 primeiras entregas aparecem como `SIGUSR1 at thread ...` e `SIGUSR1 handler running on thread ...`. Se uma thread não responder em 2 s, o log diz onde ela está.

**Segunda execução no Windows (25/11):** o jogo passou da coleta de lixo e chegou à tela do contrato de licença (EULA) da Bandai Namco, a 56-60 FPS. O controle (um "Xbox 360 Controller" no SDL) e o teclado não faziam nada.

- **Causa:** para cada usuário, o player do Unity abre a porta padrão (`scePadOpen` tipo 0) e depois a porta especial (tipo 2), compara as classes de dispositivo e fecha a especial quando são iguais. O runtime recusava a segunda abertura com `ALREADY_OPENED`. Nesse caminho de erro, o Unity não guarda o handle da porta padrão e depois lê com um handle que nunca foi definido. Cada leitura falha, e nenhum botão chega ao jogo.
- **Correção:** a porta especial recebe o seu próprio handle (2). É o mesmo controle, com a mesma classe, e fechar uma porta não fecha a outra. O `pad-test` ganhou essa sequência.

**O jogo fechava de vez em quando (27/11, a pasta para jogar em outro PC, com GPU AMD Radeon integrada):**

- **O que o log mostrou:** a sessão terminou em `image.cpp:433 GetBarriers: Assertion Failed!` e `STOP: GPU library assertion failed` (código de saída 23), enquanto o jogo carregava uma fase (`level30`). Não havia nenhum erro antes disso.
- **Causa:** uma transição de layout pediu níveis de mip ou camadas que a imagem do cache não tem. Isso acontece quando uma view do jogo cai numa imagem menor que a que ela descreve. O índice passava do fim da lista de estados por subrecurso. A mesma view ia para o `vkCreateImageView` com um intervalo inválido.
- **Correção:** o intervalo fica limitado aos níveis e camadas da imagem, na transição e na criação da view. Um intervalo que fica vazio não pede barreira, e um que cobre a imagem inteira vira uma transição completa. As 8 primeiras ocorrências de cada tipo aparecem no log como `tlg: barrier range ... clamped` e `tlg: view ... clamped`, com os números, para achar a imagem depois. O `image.cpp` passou no `g++ -fsyntax-only` e no `clang++ -fsyntax-only`; falta rodar no PC.
- **Launcher:** antes ele sobrescrevia o log a cada início e só avisava de um erro nos primeiros 20 s. Agora ele guarda as 5 sessões anteriores (`kob_log.1.txt` a `kob_log.5.txt`), escreve no log a hora do início e o código de saída, e mostra uma mensagem sempre que o jogo fecha por erro. Também acha a `CUSA08054` ao lado da pasta quando o `game_dir.txt` aponta para um caminho que não existe naquele PC, e não abre o jogo duas vezes.

**Pré-carregamento de shaders (28/11):** antes, o cache de shaders carregava em segundo plano enquanto a abertura do jogo rodava: no PC AMD foram 961 pipelines em 7,8 s, e um shader pedido antes da hora era compilado na hora ou aparecia atrasado. Agora o jogo só começa depois que esse carregamento termina, atrás da tela "Carregando o cache de shaders...", com barra de progresso e o tempo que falta. O carregamento é o mesmo de antes, com as mesmas threads (`StartBackgroundWarmUp`); o presenter só espera por ele antes de liberar o jogo (`PipelineCache::FinishWarmUp`). Se ele ficar 30 s sem andar, o jogo começa e o resto carrega em segundo plano, como antes. A opção fica no menu do port (aba Desempenho, "Carregar o cache de shaders antes de jogar"), vai para o `tlg.ini` (`preload_shaders`) e vale na próxima abertura. O launcher da pasta para jogar liga a opção, a não ser que o `tlg.ini` tenha `preload_shaders=0`; o `run.py` segue o `tlg.ini`, e lá ela começa desligada. Nenhum arquivo da chave do cache de shaders mudou (a chave continua `4408a959210b`), então o cache que já existe continua valendo. Os arquivos passaram no `g++ -fsyntax-only` e no `clang++ -fsyntax-only`; falta rodar no PC.

**Resolução de renderização (28/11):**

- **Como o jogo escolhe o tamanho:** o player do Unity 5.5 deste jogo cria o back buffer uma vez, na abertura. A largura vem de dois inteiros das configurações de PS4 do player, que o `MonoAssembliesPS4.prx` exporta: a largura inicial do video out e a do modo base, ambas 1920. A rotina de vídeo do eboot (em `0xe28456`) usa a segunda num PS4 base se ela for múltipla de 32, entre 1280 e a primeira; senão, usa a primeira. A altura é 9/16 da largura, e os buffers de tela que o jogo registra têm esse tamanho. Nenhum outro código lê esses valores, e os scripts do jogo não chamam `Screen.SetResolution`.
- **O que o port faz:** quando o `MonoAssembliesPS4.prx` inicia, antes do `main` do jogo, o runtime (`src/runtime_kob_loader.c`) escreve nos dois valores a largura do `render_resolution` do `tlg.ini`: 720p (1280), 900p (1600), 1080p (nativa, nada muda), 1440p (2560), 1800p (3200) e 4K (3840). Se o módulo não tiver os dois 1920 esperados, nada é escrito. O presenter amplia ou reduz a imagem até o tamanho da janela; abaixo de 1080p, o "Ampliar com FSR 1" do menu deixa a ampliação mais nítida. O 900p foi acrescentado ao fim da lista de resoluções do núcleo, então os índices das outras não mudam.
- **No menu:** aba Imagem, "Resolução de renderização". A linha só aparece quando o runtime achou os dois valores (`tlggpu_render_resolution_offered`). Mudar a resolução pede reinício ("Aplicar e reiniciar").
- **Proteção:** uma resolução com que o jogo não abra fecharia o jogo em toda abertura. Por isso, se o jogo fechar com erro no primeiro minuto, o launcher volta o `render_resolution` do `tlg.ini` para `native` e avisa na mensagem. O `run.py` já desfaz um "Aplicar e reiniciar" que não chegou ao jogo.
- **Ainda não testado:** o heap de vídeo do jogo continua o do PS4 base (2048 MiB; o do PS4 Pro seria 2560). Se 1440p ou 4K faltarem memória, esse é o próximo ajuste. O teste `kob-test` ganhou a tabela de larguras e a escrita dos dois valores, e agora são 239 verificações. O `graphics-settings-test` ganhou o 900p e o `preload_shaders`, e o `test_graphics_options.py`, o 900p. Os três passam.
- **FSR 3:** o upscaler temporal do núcleo (FSR 3.1, FSR 4, DLSS e TAA, em `vk_temporal_upscaler.cpp`) foi feito para o pipeline do God of War III. Ele precisa saber qual imagem é a cena, qual é a profundidade e onde estão as matrizes da câmera, para tirar os vetores de movimento e aplicar o jitter. Nem o TLG oferece esse upscaler. Para o KoB, isso exige analisar os passes de render do Unity numa captura de quadro. Por enquanto, o upscaling deste jogo é o espacial: resolução menor mais FSR 1 e nitidez RCAS ou CAS.

**Launcher com tela (06/12):** o `Knights of Britannia - Everton1989.exe` agora abre uma janela antes do jogo, em vez de abrir o jogo direto.

- **O que a janela mostra:** no topo, a arte do próprio dump (`sce_sys/pic1.png`, ou `pic0.png`), o `icon0.png`, o nome do jogo tirado do `param.sfo` e "Port para PC por Everton1989". Tudo é lido do dump na hora, com o GDI+ do Windows, e nada é copiado. Embaixo ficam a pasta do jogo, a resolução de renderização (720p a 4K), a exibição (janela, janela sem borda ou tela cheia), "Ampliar com AMD FSR 1", "Carregar o cache de shaders antes de jogar", JOGAR, "Abrir a pasta dos logs" e "Sair". Funciona com mouse, teclado (setas, Tab, Enter, Esc) e controle. O controle é lido pelo `bin\SDL3.dll`, o mesmo do jogo, então valem Xbox, DualShock e DualSense: direcional ou analógico esquerdo, A/X para confirmar e Start/Options para jogar.
- **Adicionar o jogo:** "Escolher..." abre o seletor de pastas do Windows. Serve a própria `CUSA08054` ou a pasta que a contém. O launcher recusa uma pasta sem `eboot.bin` ou com o `TITLE_ID` de outro jogo. A escolha fica em `game_dir.txt`; a `CUSA08054` ao lado da pasta não precisa do arquivo, e assim as duas pastas continuam podendo mudar juntas de lugar. O `package_kob.sh` grava em `data\eboot_size.txt` o tamanho do `eboot.bin` com que a imagem foi feita. Um `eboot.bin` de outro tamanho (outra versão ou outro dump) gera um aviso, e o JOGAR pergunta antes de abrir.
- **Configurações:** cada mudança vai na hora para o `tlg.ini`, o mesmo que o menu do port usa. O launcher lê e escreve o arquivo do mesmo jeito que o jogo: `chave=valor` sem espaços em volta da chave, linhas com `#` ignoradas, e a última linha de cada chave é a que vale. Uma mudança troca só o valor daquela linha, ou acrescenta uma linha no fim. Um teste nativo com 20.000 arquivos aleatórios comparou a leitura e a escrita do launcher com a leitura do jogo. Quando o jogo fecha, a janela relê o `tlg.ini`, porque o menu do port pode ter mudado alguma coisa.
- **Jogar:** a janela mostra "Abrindo o jogo..." até a janela do jogo aparecer, e então some da tela e da barra de tarefas. Quando o jogo fecha, ela volta. Se o jogo fechou por erro, aparece a mesma mensagem de antes, com o código e o log. Continuam valendo os 5 logs anteriores, a resolução que volta para 1080p depois de uma falha no primeiro minuto e uma instância por vez; abrir o launcher de novo traz a janela que já está aberta para a frente.
- **Reinício pelo menu do port:** o `TLG_RESTART_COMMAND` agora é `<launcher> --restart-signal <pid>`. Esse processo só sinaliza um evento do launcher que está aberto e termina. Quando o jogo antigo termina, o mesmo launcher abre o jogo de novo, no mesmo log. Se o jogo terminou e o processo do sinal ainda está começando, o launcher espera por ele (até 10 s). O `--after` antigo saiu.
- **`--play`:** abre o jogo direto, sem a janela (para um atalho ou a Steam), e fecha o launcher junto com o jogo.
- **Arquivos:** só usa DLLs do Windows (`-lshell32 -luser32 -lgdi32 -lole32`). O GDI+, o `dwmapi` (barra de título escura) e o `bin\SDL3.dll` são carregados na hora. O novo `packaging/windows/kob_launcher.manifest` traz os controles atuais do Windows (mensagens e seletor de pastas) e o DPI por monitor; a janela também se ajusta ao DPI e ao tamanho da tela. O launcher compila sem avisos com `clang -Wall -Wextra -Werror` para Windows, e o `package_kob.sh` foi testado numa simulação com o `windres` real. Falta rodar no PC.

**Steam Deck (14/12):** o port também tem um build para Linux. O pacote do Deck é o `Knights of Britannia Deck.tar.gz`, ao lado da `CUSA08054`.

- **Build:** Linux x86-64 genérico (sem `-march`), feito no Ubuntu 24.04 (glibc 2.39). A biblioteca de GPU sai do clang 18 e o `tlg-probe` do GCC 13, com LTO desligado como no Windows. Os binários pedem glibc 2.38 e o libstdc++ do GCC 13, ou mais novos: SteamOS 3.7 ou mais novo, que traz glibc 2.41. Num Ubuntu 22.04 eles não abrem.
- **Bibliotecas no pacote:** as que o SteamOS pode não ter. O SDL3 3.2.24 traz vídeo X11, que funciona no Modo de Jogo e no Desktop pelo Xwayland; o áudio (PipeWire, PulseAudio ou ALSA) e os controles (udev e HIDAPI) são carregados na hora. O FFmpeg 7 é um build mínimo, com H.264, MP3 e PNG, que é o que o runtime usa: o único vídeo do jogo, `op_movie0.usm`, é do CRIWARE, e o próprio jogo o decodifica. Também vão fmt, Zydis e xxHash. glibc, libstdc++, Vulkan, X11 e zlib vêm do sistema, para combinar com os drivers.
- **Montagem sem Python:** `packaging/linux/package_kob.sh` ganhou `KOB_DATA_DIR`, que reusa uma imagem já preparada, por exemplo a pasta `data\` do pacote do Windows (os arquivos são os mesmos em toda plataforma). Foi assim que o pacote do Deck saiu, montado no PC: os binários Linux, o `data\` do Windows, o `icon0.png` do dump e os saves de `user\` sem o `cache\`, que pertence à placa de vídeo do PC.
- **Launcher (`Knights of Britannia - Everton1989.sh`):** num Steam Deck (placa Jupiter ou Galileo), a primeira abertura cria o `tlg.ini` com 720p e tela cheia, já que a tela do Deck é 1280x800. Uma falha no primeiro minuto volta a resolução para 720p; nos outros PCs, para 1080p. O resto é igual ao Windows: pré-carregamento de shaders conforme o `tlg.ini`, título da janela com " - Everton1989", 5 logs e uma mensagem com o código quando o jogo fecha por erro.
- **Reinício pelo menu:** o `TLG_RESTART_COMMAND` agora é só um `touch` de `logs/.restart`, e o mesmo script abre o jogo de novo no mesmo log, sem um script rodando dentro do outro. O launcher lê e escreve o `tlg.ini` pela regra do jogo; um teste com 400 arquivos aleatórios comparou as duas leituras.
- **`Instalar.sh`:** põe o jogo no menu de aplicativos, com o ícone do dump, para a Steam achá-lo em "Adicionar um jogo não Steam".
- **Testes:** passaram todos os testes unitários do port no Linux (kob runtime com 239 verificações, gráficos, vídeo, MP3, CPU, ISA). O launcher rodou com um jogo de mentira: reinício, falha, parada pela Steam, rotação dos logs e os padrões do Deck. O binário abriu usando só as bibliotecas do pacote. Falta rodar num Steam Deck de verdade.

**Sair do jogo (22/12):** o menu do port (R3+L2 ou Insert) ganhou "Sair do jogo", embaixo à esquerda, ao lado de "Fechar".

- **Confirmação:** o foco começa em "Cancelar", e B (Círculo) também cancela; só "Sair" fecha o jogo. Enquanto o jogo grava ou lê o save (o painel "Salvando..."), "Sair" fica desligado, porque uma saída nessa hora poderia deixar o save pela metade.
- **Como fecha:** é o mesmo que fechar a janela. O `tlg-probe` recebe o pedido de fechar (`SDL_EVENT_QUIT`), grava o relatório da sessão e sai com o código 0. O launcher do Windows mostra a janela dele de novo; no Steam Deck, o jogo volta para a Steam.
- **Teste:** a confirmação, tirada do `tlg_overlay.cpp` sem mudanças, rodou no ImGui 1.92.9b com o controle simulado. A abre a confirmação, A em "Cancelar" não sai, esquerda + A sai, B cancela, e durante um save nada sai. A chave do cache de shaders continua 4408a959210b.
- **Versões novas no Deck:** os saves do PC agora vão na pasta `saves-do-pc/`, e o launcher só os copia para `user/` enquanto `user/` não tem nenhum save. O `.tar.gz` não leva `user/`, `tlg.ini`, `game_dir.txt` nem os logs. Extrair uma versão nova por cima da pasta instalada troca só os programas e a imagem.

**O mesmo launcher no Steam Deck (22/12):** no Deck, o port agora abre a mesma janela do Windows antes do jogo (`packaging/linux/kob_launcher.c`, que vira `bin/kob-launcher`). O script antigo, que abria o jogo direto, virou só a porta de entrada dela.

- **Igual ao Windows:** as mesmas medidas, cores, textos e opções, no mesmo `tlg.ini`. A janela é desenhada por software com o SDL3 do pacote, sem GTK nem Qt, com a letra Selawik dentro do executável. A tela do Deck (1280x800) é exatamente 4/3 da janela de 960x600, e no Modo de Jogo ela ocupa a tela inteira.
- **Pelo controle:** direcional ou analógico esquerdo, A para confirmar e Start para jogar. O Modo de Jogo não tem seletor de pastas nem caixas de mensagem, então "Escolher..." e os avisos aparecem dentro da própria janela. Toque na tela, mouse e teclado também funcionam.
- **Fluxo:** "Sair do jogo" no menu do port volta para o launcher, e "Sair" volta para a Steam. `--play` abre o jogo direto e fecha junto com ele.
- **Pacote sem arquivos do jogo:** com `KOB_NO_DATA=1`, o `package_kob.sh` monta só o port. Na primeira vez, o JOGAR roda `prep/kob_prepare.py` com o Python 3 do sistema (só a biblioteca padrão) e cria a `data/` a partir da `CUSA08054` do jogador. O `boot-linked.bin`, o `content.bin` e o `patches.bin` saíram idênticos aos do pacote do Windows. Uma CPU Intel também precisa da tabela ISA, que depende do `iced-x86`; o Deck não.
- **`Instalar.sh`:** além do menu de aplicativos, na primeira vez envia o jogo para a Steam com o `steamos-add-to-steam`, do próprio SteamOS. Se ele não existir ou falhar, a mensagem ensina a adicionar à mão.
- **Erros achados e corrigidos com o jogo de verdade:**
  - **Janela pequena:** sem a ajuda do gerenciador de janelas, a tela cheia não acontecia e o jogo ficava numa janela no canto. O `window.cpp` agora confere o tamanho e, se precisar, estica a janela sozinho (só no Linux).
  - **Menu em inglês:** o idioma do menu do port vem do `LANG`. O Windows não define essa variável, e num SteamOS em inglês o menu também sairia em inglês. Os dois launchers agora passam `TLG_UI_LANG=pt_BR`, a não ser que o jogador já tenha escolhido outro.
  - **Caractere estranho no título do menu:** o nome no `param.sfo` tem um espaço ideográfico (U+3000), que a letra do menu não tem. O `probe.c` o troca por um espaço comum. Na aba Overlay, a linha "Jogo" não mostra mais um "v" sem versão.
- **SDL3 do pacote:** recompilado com XRandR, XInput 2, Xcursor, Xfixes, XScreenSaver e D-Bus, além de PipeWire, PulseAudio e ALSA.
- **Testes:** o build e os testes unitários passaram. O launcher passou em 80 verificações automáticas numa tela de 1280x800 (teclado, mouse, controle virtual, reinício, falhas, parada pela Steam, segunda abertura, `--play`, logs, lista de pastas, saves do PC e preparo), também com ASan e UBSan. O `Instalar.sh` e o `.sh` passaram em outras 16. O pacote final rodou com o jogo de verdade num Ubuntu 24.04 sem placa de vídeo (Vulkan por software, 1280x800): chegou à tela de título com o save do PC, o menu abriu com R3+L2, "Sair do jogo" fechou o jogo com o código 0 e o launcher voltou. O SDL3 do pacote tocou som por PipeWire e por PulseAudio. Falta rodar num Steam Deck de verdade.
- **Windows:** o launcher do Windows ganhou o idioma do menu e uma mensagem própria para quando falta a `data\`. Ele compila sem avisos e rodou no Wine. As correções do título e da linha "Jogo" entram no próximo `build.sh`.

## Como montar a árvore

Há dois jeitos, com o mesmo resultado.

**1. Pelo git (recomendado, principalmente no Windows):**

```bash
git clone -c core.autocrlf=false https://github.com/HayatoG/ps4_core.git kob_pc
cd kob_pc
git checkout 404c589
git submodule update --init --recursive
git apply /caminho/para/kob_port.patch
```

O `-c core.autocrlf=false` mantém as quebras de linha do Linux, que o bash e o `git apply` esperam. Ele só faz diferença no Windows, quando o git converteria os arquivos.

**2. Pelo zip:** descompacte `kob_pc.zip` e preencha os submódulos:

```bash
cd kob_pc/port
bash scripts/fetch_submodules.sh
```

Ponha o dump em `kob_pc/game/CUSA08054`, que é o padrão, ou aponte `KOB_GAME_DIR` para a pasta dele.

## Linux

1. **Dependências:** as mesmas do ps4_core: SDL3, FFmpeg, Vulkan, fmt, Boost, Zydis, xxHash, VMA e robin-map. No Ubuntu 24.04, `packaging/linux/build_deps.sh` compila as que faltam.
2. **CPU Intel:** o jogo usa duas instruções SSE4A, que só as CPUs AMD têm. Rode `pip install iced-x86==1.21.0`; o `run.sh` reescreve essas instruções sozinho.
3. **Compilar e jogar:**

   ```bash
   cd kob_pc/port
   bash run.sh            # compila (build.sh), prepara o dump e abre o jogo
   bash build.sh --test   # compila e roda os testes (inclui o kob-test)
   ```

4. **Sem GPU (diagnóstico):** roda o lado da CPU até a primeira chamada de vídeo e mostra no log como o boot andou.

   ```bash
   bash scripts/kob_headless.sh /caminho/CUSA08054
   ```

5. **Pasta para jogar (Linux e Steam Deck):** depois do `build.sh`, monte a pasta com o `.sh` que abre o jogo, sem Python na hora de jogar. `KOB_PORTABLE=1` serve para levar a pasta a outra máquina, como o Deck; `KOB_TARBALL` grava também um `.tar.gz`, que mantém as permissões de execução; `KOB_DATA_DIR` reusa uma imagem já preparada, como o `data\` do pacote do Windows. `KOB_NO_DATA=1` monta um pacote sem nenhum arquivo do jogo, e nele só vai o destino.

   ```bash
   KOB_PORTABLE=1 KOB_TARBALL="$HOME/Knights of Britannia Deck.tar.gz" \
       bash packaging/linux/package_kob.sh /caminho/CUSA08054 "/caminho/Knights of Britannia Deck"
   KOB_NO_DATA=1 KOB_TARBALL="$HOME/Knights of Britannia Deck.tar.gz" \
       bash packaging/linux/package_kob.sh "/caminho/Knights of Britannia Deck"
   ```

## Windows (MSYS2 CLANG64)

1. **Pacotes:** instale os da lista em `packaging/windows/README.md` e também `mingw-w64-clang-x86_64-freetype`, que o CMake exige no Windows.
2. **Compilar:** no shell CLANG64, rode `cd kob_pc/port` e depois `bash build.sh`. O resultado é `out/tlg-probe.exe`. Se falhar, o log completo fica em `out/gpu-build.log`. O `build.sh` e o `run.py` procuram o MSYS2 em `C:\msys64`. Se o seu estiver em outro lugar, diga onde com `MSYS2_ROOT`, por exemplo `MSYS2_ROOT=/c/MSYS2 bash build.sh`. Isso importa principalmente quando existe também um `C:\msys64` antigo, que seria usado no lugar do seu.
3. **Python para o `run.py`:** use o Python do python.org (por exemplo `winget install Python.Python.3.12`) e rode `py -3.12 -m pip install iced-x86==1.21.0`. No PyPI o `iced-x86` tem pacotes prontos para esse Python; no Python do MSYS2 o pip tentaria compilar o pacote. No Windows o `run.py` sempre roda a reescrita (ela também protege a red zone), então o `iced-x86` é necessário mesmo em CPU AMD.
4. **Jogar e guardar o log:** no Prompt de Comando (cmd), dentro de `kob_pc\port`. A linha do `MSYS2_ROOT` só é necessária se o MSYS2 não estiver em `C:\msys64`; é dele que o `run.py` tira as DLLs (SDL3, FFmpeg e outras).

   ```bat
   set MSYS2_ROOT=C:\MSYS2
   set KOB_GAME_DIR=C:\caminho\para\CUSA08054
   py -3.12 run.py > kob_log.txt 2>&1
   ```

O código específico de Windows é a entrega do SIGUSR1 do coletor do Mono a outra thread. Uma thread em código do jogo é desviada na hora (SuspendThread, XSAVE e RtlRestoreContext). Uma thread parada numa espera do runtime roda o handler na próxima fatia da espera, em até 10 ms. Uma thread em outro código do Windows é olhada de novo a cada 1 ms (veja "Primeira execução no Windows" acima).

Se o jogo travar no Windows e não no Linux, procure no log as linhas `SIGUSR1 ... still pending after 2 s`: elas dizem onde está a thread que não respondeu.

## Pasta para jogar (Windows, sem MSYS2 nem Python)

Depois de compilar e de abrir o jogo uma vez pelo `run.py`, que prepara a imagem em `out/`, rode no shell CLANG64:

```bash
cd kob_pc/port
bash packaging/windows/package_kob.sh "/c/caminho/para/CUSA08054"
```

O script monta a pasta `Knights of Britannia PC` ao lado da pasta do dump. Para jogar, dê dois cliques em `Knights of Britannia - Everton1989.exe`. O conteúdo da pasta:

- **`Knights of Britannia - Everton1989.exe`:** o launcher (`packaging/windows/kob_launcher.c`), com a janela descrita em "Launcher com tela", acima. O nome do autor do port, Everton1989, aparece na janela, nas mensagens do launcher, no título da janela do jogo, no título do menu do port e nas propriedades dos executáveis. Uma pasta montada antes, com o antigo `Knights of Britannia.exe`, perde esse arquivo quando o script roda de novo. Ao jogar, ele define o mesmo ambiente que o `run.py` define para este jogo e abre o `tlg-probe.exe` sem janela de console. Também atende o reinício pedido pelo menu do port (`--restart-signal`) e passa o pré-carregamento de shaders (`TLG_PRELOAD_SHADERS`) conforme o `tlg.ini`: ligado, a não ser que ele tenha `preload_shaders=0`. Com `--play`, abre o jogo sem a janela.
- **`bin\`:** o `tlg-probe.exe` sem informação de depuração e as DLLs do CLANG64 que ele carrega, encontradas pelas tabelas de importação, como no `package.sh` do núcleo.
- **`data\`:** a imagem que o `run.py` preparou a partir do dump (`boot-linked.bin`, `isa-rewrite.bin`, `content.bin` e `patches.bin`), o ícone da janela e `eboot_size.txt`, o tamanho do `eboot.bin` daquele dump.
- **`user\`:** os saves e os caches, copiados de `port/user` só na primeira vez.
- **`logs\`:** `kob_log.txt` é a última sessão, e as 5 anteriores ficam em `kob_log.1.txt` (a mais recente) até `kob_log.5.txt`. O launcher escreve no log a hora do início e o código de saída. Se o jogo fechar por erro, uma mensagem mostra o código e o caminho do log. Se isso acontecer no primeiro minuto com uma resolução de renderização diferente da nativa, ela volta para 1080p.
- **`game_dir.txt`:** só existe quando o dump não está ao lado da pasta. O script o escreve, e o "Escolher..." do launcher também. O launcher usa o caminho desse arquivo quando ele tem o `eboot.bin`, senão procura `..\CUSA08054`.

Os ícones do launcher e da janela são feitos a partir do `sce_sys/icon0.png` do dump, por `packaging/windows/kob_icons.py`, que só usa a biblioteca padrão do Python. A pasta tem código e arte tirados do dump do próprio jogador: é só para uso pessoal, e nada disso entra no repositório. Para atualizar depois de recompilar, rode o script de novo: ele troca `bin\`, `data\` e o launcher, e mantém `user\`, `tlg.ini` e `logs\`.

Para jogar em outro PC do mesmo jogador, copie as duas pastas (`CUSA08054` e `Knights of Britannia PC`) uma ao lado da outra. Lá não precisa de MSYS2 nem de Python. Para atualizar essa cópia, basta copiar `bin\`, `data\` e `Knights of Britannia - Everton1989.exe` por cima (e apagar lá o antigo `Knights of Britannia.exe`), e os saves e o `tlg.ini` daquele PC ficam.

## Variáveis úteis

| Variável | O que faz |
| --- | --- |
| `KOB_GAME_DIR` | Pasta do dump. |
| `KOB_VERBOSE_LOG=1` ou `2` | Log detalhado. O nível 2 também mostra cada `sceKernelDlsym` que acha o símbolo. |
| `KOB_PRELOAD_MODULES=1` ou uma lista de `.prx` | Inicia os plugins no boot, para diagnóstico. Deixe o `UnityNpToolkit2.prx` fora da lista. |
| `KOB_ISA_REWRITE=0` ou `1` | Desliga ou força a reescrita de instruções. |
| `KOB_TIMEOUT` | Segundos até o `kob_headless.sh` parar. |

Toda variável `KOB_X` vale como a `TLG_X` do núcleo.

## Como o port responde ao que o PC não tem

- **Rede:** nenhuma. `socket()` falha com ENETDOWN, e os modos online e LAN do jogo dão erro de rede.
- **PSN:** usuário deslogado. Pedidos ao servidor devolvem SIGNED_OUT, e os diálogos de login, convite e Facebook fecham como cancelados.
- **Dispositivos:** sem PS VR, câmera, Move nem Remote Play. O teclado abre sem eventos.
- **Saves:** são de verdade, na pasta do usuário. `sceSaveDataGetParam` e `sceSaveDataLoadIcon` leem o que o núcleo grava.
- **Diálogos:** o núcleo responde OK sozinho, sem janela. Um aviso como "sobrescrever o save?" é confirmado sem perguntar.
- **Troféus:** o desbloqueio aparece no log, mas não é guardado entre sessões.
- **Exceções do Mono:** um null reference em código gerenciado chega ao handler do Mono como no PS4. O log mostra as 8 primeiras e depois uma a cada 1000.

## O que mudou em relação ao ps4_core

**Arquivos novos (só do KoB):**

- `src/runtime_kob.c`: dispositivos, NP, sockets, diálogos, AppContent, Http, Rtc e troféus.
- `src/runtime_kob_kernel.c`: o libkernel que o Mono pede: event flags, `sem_*`, cleanup handlers, `fcntl`, `chmod`, fuso horário e prioridades.
- `src/runtime_kob_loader.c`: `sceKernelLoadStartModule`, `sceKernelDlsym`, `GetModuleList` e `GetModuleInfoForUnwind`.
- `src/runtime_kob_signal.c`: `sceKernelInstallExceptionHandler`, `RemoveExceptionHandler` e `RaiseException`.
- `src/runtime_kob.h`, `src/runtime_games_none.c` e `src/runtime_gr2_audio3d.c` (Audio3d, vindo do gr2_pc).
- `scripts/link_kob.py`, `scripts/kob_modules.py`, `scripts/kob_names.py`, `scripts/kob_coverage.py`, `scripts/kob_nid_names.json`, `scripts/kob_headless.sh` e `scripts/fetch_submodules.sh`.
- `tests/test_kob.c`, `tests/kob_headless_stubs.c` e `packaging/port.env` (prefixo `KOB_`).
- `packaging/windows/*.rc` (manifesto e dados de versão), `package_kob.sh`, `kob_launcher.c`, `kob_launcher.manifest` e `kob_icons.py` (a pasta para jogar e o launcher com tela).
- `packaging/linux/kob_launcher.c`, `kob_launcher.sh`, `kob_install.sh`, `kob_prepare.py`, `package_kob.sh` e `fonts/` (o launcher com tela e a pasta para jogar no Linux e no Steam Deck). As letras são a Selawik, da Microsoft, sob a SIL Open Font License 1.1.

**Arquivos do núcleo alterados:**

- `probe.c`: lê o G3PROBE6, monta o registro de módulos, deixa os plugins para depois e passa ao jogo as falhas que o runtime não resolve. Também acrescenta `TLG_WINDOW_TITLE_SUFFIX` (ou `KOB_WINDOW_TITLE_SUFFIX`) ao título do jogo na janela; sem a variável, o título é o do `param.sfo`, como antes. Um espaço ideográfico no título vira um espaço comum.
- `runtime_thread.c`: limites reais da pilha, `schedparam`, `pthread_cancel`, `pthread_detach` e o gancho de saída das threads. Também guarda o raise pendente de cada thread, junto com `runtime_raise_poll`, `runtime_raise_slice` e `runtime_raise_sleep_ns` (veja `runtime.h`).
- `runtime_sema.c`, `runtime_mutex.c`, `runtime_rwlock.c` e `runtime_kernel.c`: com um "runner" definido, as esperas acordam em fatias para rodar o raise pendente. Só o KoB define o runner, e só no Windows; sem ele, tudo bloqueia como antes. A variável de condição volta ao jogo no fim de cada fatia como um despertar espúrio, que o POSIX permite, porque voltar a esperar ali perderia um sinal enviado entre duas fatias.
- `runtime_mutex.c`: `pthread_mutexattr_setprotocol` e `pthread_condattr_*` nos nomes POSIX.
- `runtime_memory.c`: `sceKernelDirectMemoryQuery` e o `mprotect` POSIX.
- `runtime_pad.c`: a porta especial do `scePadOpen` (tipo 2) tem o seu próprio handle (2), que o Unity abre junto com a padrão. Os jogos que só abrem a porta padrão continuam como antes.
- `runtime_savedata.c` e `runtime_services.c`: os leitores de save, o ProgressBarSetMsg, o resultado do Commerce e o ProfileDialog.
- `runtime.c`, `runtime.h` e `import_names.inc`: 302 linhas novas.
- `link_modules.py`: o formato G3PROBE6, os caminhos fora de `sce_module/` e o TLS só com conteúdo.
- `isa_rewrite.py`: lê o G3PROBE6.
- `run.sh` e `run.py`: usam o link do KoB, e o `run.sh` passou a fazer a reescrita de ISA. O `run.py` põe " - Everton1989" no título da janela, como o launcher da pasta para jogar.
- `build.sh`: compila e roda o `kob-test`.
- **GPU:** os corpos de `sceGnmRequestFlipAndSubmitDone`, da versão ForWorkload, de `DrawIndirectCountMulti` e de `ComputeWaitSemaphore`, portados do shadPS4 atual, e o pacote PM4 0x9C (`DrawIndirectCountMulti`) no `liverpool.cpp`.
- **GPU (`texture_cache/image.cpp`):** `GetBarriers` e `FindView` limitam o intervalo de subrecursos aos níveis e camadas da imagem (veja "O jogo fechava de vez em quando" acima). Com um intervalo válido, nada muda.
- **GPU (resolução de renderização):** `shim/tlg_graphics.h` ganhou o 900p, no fim da lista. `gpu/tlggpu.h` ganhou `tlggpu_render_resolution`, que diz a resolução do `tlg.ini` lida na abertura, e `tlggpu_render_resolution_offered`, que mostra a linha no menu (aba Imagem, `shim/tlg_overlay.cpp`). O aviso de reinício do menu foi traduzido. Sem um jogo que chame `tlggpu_render_resolution_offered`, nada muda.
- **GPU (`shim/window.cpp`, `shim/sdl_window.h`):** no Linux, quando a tela cheia pedida não acontece, a janela é posta sem borda no tamanho da tela. No Windows, nada muda.
- **GPU (pré-carregamento de shaders):** a opção `preload_shaders` (`shim/tlg_settings.*`, menu em `shim/tlg_overlay.cpp`, variável `TLG_PRELOAD_SHADERS`) faz o presenter (`vk_presenter.cpp`) esperar o warm-up em segundo plano terminar antes de o jogo começar (`PipelineCache::FinishWarmUp`, em `vk_pipeline_serialization.cpp`). Desligada, que é o padrão do núcleo, nada muda.

## Dump

O dump não precisa do update: o pacote base deste jogo já é a versão 1.02. O `param.sfo` tem VERSION 01.02, que é a versão do próprio pacote, e APP_VER 01.00, que só diz que não há patch por cima. O `Media/StreamingAssets/version.txt` diz 01.02, e as notas de mudança dentro do pacote base vão até a 1.02. Por isso o log mostra `CUSA08054 01.00`: o probe lê o APP_VER.

SHA-256 do `eboot.bin` usado: `4a69330d4e36d120a6b657e83c87d829f9a467395b426a2c069af8cc93e317ac`.

Se o PS4 oferecer um update depois do 1.02, instale, faça o dump de novo e rode o link outra vez. O link refaz tudo a partir do dump.

## Primeiro teste no PC

1. Rode `bash run.sh` (ou `python run.py` no Windows) e guarde o log.
2. Ao procurar no log, foque nestas linhas:
   - **"STOP: first unsupported PS4 import":** não deveria aparecer, porque todos os imports têm resposta.
   - **"Guest fault":** uma falha no código do jogo.
   - **"Runtime: starting module …":** quando cada plugin inicia.
   - **"sceKernelDlsym … not exported":** é esperado para UnityPluginLoad e similares, que os plugins não têm.
3. Se o jogo travar, `kill -USR1 <pid>` grava no log a pilha de todas as threads.
