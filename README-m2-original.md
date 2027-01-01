# Minish Cap → PS2 (PS2DEV) — Marco 2: PPU no hardware (GS) + áudio

**Estado:** o ELF compila e linka (-O2, 5,8 MB) a partir de um Picori limpo + `apply.sh`. A lógica foi validada num harness x86-32 com o **seu ROM** (jogo real, frame a frame). **Eu não tenho PS2 nem emulador aqui**: FPS, som no SPU2 e as premissas sobre o GS real (lista abaixo) **não foram testados em hardware/emulador** — é a primeira coisa a confirmar.

Base: Project Picori (github.com/999sian/tmc, commit `d377558`, v0.9.6), GPL-3.0; os patches e arquivos novos também são GPL-3.0. ROM: o seu, USA, renomeado `tmc.gba`, ao lado do ELF. Nada aqui inclui ROM.

## Usar
    ./apply.sh /caminho/do/picori          # checkout limpo; aplica os 2 patches e copia port/ps2, Makefiles e tools
    cd /caminho/do/picori && make -f Makefile.ps2 PS2DEV=/caminho/ps2dev     # gera build/ps2/tmc_ps2.elf
Precisa do toolchain ps2dev com `audsrv` e `bin2c` (`$PS2SDK/iop/irx/audsrv.irx` é embutido no ELF). O `tmc_ps2.elf` do pacote já está compilado.
Controles: ○ = A, ✕ = B, L1/R1 = L/R, Start, Select, direcional. **L3** HUD de desempenho; **R3** escala "ajustar" ↔ inteira; **L3+R3 juntos: liga/desliga a PPU em hardware** (troca na hora, imprime `PPU: GS (hardware)` ou `software` no console do EE). Se algo parecer errado na imagem, L3+R3 volta para o PPU de software na hora.

## 1. PPU no hardware (GS)
O GS passa a desenhar a imagem do GBA a partir da própria VRAM/OAM/paleta do jogo, em vez da CPU compor 240×160 pixels e subir a imagem inteira todo frame.
- **Como:** tiles de BG e de OBJ viram sprites 8×8 do GS lidos de "atlas" da VRAM do GBA (PSMT4/PSMT8, só os tiles que mudaram são reenviados); paletas viram CLUTs (índice 0 = transparente via alfa + alpha test); o alvo é um buffer de 16 bits (5 bits/canal, igual ao GBA); sprites são resolvidos entre si pela ordem do OAM num buffer próprio (prioridade no alfa) e depois intercalados com os BGs na mesma ordem do caminho rápido do PPU de software. A imagem é escalada do alvo para a tela pelo GS (nearest, como antes). O HUD e o quadrado vermelho do save agora são desenhados por cima, na tela.
- **Exatidão primeiro:** o PPU de software continua sendo a referência. `GsPpu_Classify()` decide por frame: só vão para o GS os frames que ele reproduz **exatamente**; o resto cai no PPU de software como antes. Motivos (máscara impressa no console do EE em `software reasons`): `1` HDMA, `2` BG afim, `4` janelas, `8` efeito de cor (alpha/fade), `0x10` OBJ semitransparente, `0x20` OBJ afim, `0x40` mosaico, `0x80` clip do pântano, `0x100` widescreen, `0x200` OBJ 8bpp desalinhado.
- **Cobertura (jogo real no harness, 24000 frames: título, abertura, casa do Link):** ~85% dos frames passam 100% no GS; o resto são janelas+fade da abertura/transições. **Gameplay em Hyrule Town, dungeons etc. não foi testado**: a fração real depende de quanto o jogo usa fade/alpha/janela em cada cena — o console mostra `by GS` e a máscara de motivos para você me dizer o que domina e eu amplio o caminho do GS.

## 2. Áudio
O mesmo motor MP2K do port de PC (`libs/agbplay_core`) mixa em 48 kHz estéreo, numa **thread própria** (prioridade acima da do jogo) que espera o próprio ring do `audsrv` (latência ~45–60 ms) — o andamento da música não depende do vídeo (NTSC/PAL/lentidão). O jogo só enfileira comandos numa fila sem trava e lê uma máscara; nunca bloqueia no áudio.
- `audsrv.irx` e o `libsd.irx` do SDK (reserva, se `rom0:LIBSD` falhar) vão embutidos no ELF. Sem áudio (IRX/RPC ausente) o jogo roda mudo, sem travar.
- Resampler NEAREST (sample-and-hold do GBA, o mais barato no EE); `-DTMC_AUDIO_ENHANCED` liga BLAMP/BLEP como no PC.
- Custo/memória (medido no x86; **no EE não medi**): tracks ociosos são "estacionados" (patch em `agbplay_core`, só com `-DAGBPLAY_SKIP_IDLE_TRACKS`): 0,86 → 0,15 ms por chunk de 16,7 ms no x86, e o anel de reverb de ~38 KB por track é liberado enquanto ocioso (de ~3 MB para pouco mais de 0,5 MB). A saída muda no máximo 1 LSB em 0,01% das amostras.
- Validado com o jogo real por 60 s (título → abertura): sem silêncio indevido, pico 28099/32767, zero clipping, tons dominantes em frequências musicais (82, 98, 110, 262, 330, 349, 393, 441 Hz), nenhum comando perdido. **Não ouvi o resultado**.

## 3. Testes e resultados (todos no host, x86-32, o seu ROM)
- **Jogo real, GS vs software** (`TMC_GSDIFF=1`, o harness desenha cada frame elegível pelo GS num modelo do GS e de novo em software): 12000 frames, **6186 frames pelo GS, 0 pixels diferentes** (amostragem no canto do pixel) e 1820 frames com amostragem no centro, também 0. Imagem: `host_gs_vs_software.png` (esquerda GS, direita software; abertura, Hyrule, casa do ferreiro, casa do Link).
- **Fuzzer diferencial** (`port/ps2/tests/run_gsppu_fuzz.sh`): estado aleatório de VRAM/mapas/paletas/OAM/IO, mutado aos poucos (testa o rastreio de tiles/paletas alterados, frames que só o software viu, perda da memória do GS): rodadas de 3000 iterações (2461 e 2426 quadros comparados, uma com cada convenção de amostragem; mais as rodadas curtas da depuração), **0 falhas**. Modo `GS_WILD=1` (registradores e OAM sem restrição, janelas/efeitos/afim/mosaico/8bpp ímpar): **2626 frames aceitos pelo classificador, 0 diferenças** (e 1744 recusados corretamente).
- **Regressão de vídeo:** o hash dos 3600 frames padrão (só software) agora é `a763896a8ad6031b` (era `f0e5b4da935eca1b` no 1.3): mudou porque o backend de áudio real devolve "ok" em `StartSong`/`IsPlayerActive` e o jogo espera por isso (o stub antigo devolvia false).
- Rodar: `port/ps2/tests/run_gsppu_fuzz.sh 3000 1` (na raiz do Picori, precisa de gcc-multilib); jogo real: `TMC_GSDIFF=1 TMC_FRAMES=12000 build/host32/tmc_host32` (`make -f Makefile.hostcheck`, ROM como `tmc.gba` ao lado); áudio: `TMC_WAV=saida.wav`. Os testes do PPU de software do 1.3 (`tests/ppu_diff`) continuam valendo.

## 4. Premissas sobre o GS real que o modelo NÃO prova
O modelo executa os pacotes GIF reais (tags PACKED/REGLIST/IMAGE, transferências, CLUT, sprites, alpha test, escrita em CT16/CT32, com o endereçamento real de CT32), mas é um oráculo de *conteúdo*, não um emulador. Se algo aparecer errado no PS2, comece por aqui (L3+R3 compara com o software):
1. Buffer de 16 bits grava `cor>>3` (sem dithering: `Dithering = OFF`), o que reproduz fades/blends em 5 bits.
2. Amostragem nearest; os UVs têm margem de ¼ de texel para funcionar tanto com amostragem no centro quanto no canto do pixel (testado nas duas).
3. CLUT em CT32: 16 entradas como imagem 8×2 (bancos de 4bpp) e 256 como imagem 16×16 com os bits 3 e 4 do índice trocados (8bpp), `CSM1`, `CSA=0`, `CLD=1` a cada troca de textura; alfa 0 só no texel 0.
4. Atlas PSMT4: primeiro pixel no nibble baixo (igual ao GBA). Tamanhos de buffer em páginas inteiras de 8 KB (o alvo de 160 linhas ocupa 4×3 páginas CT16) e layout validado em `GsPpu_Init`.
5. Contexto 2 do GS para tudo (o gsKit usa o 1); `TEXFLUSH` depois de desenhar em algo que será lido como textura; pacotes enviados por DMA normal do canal GIF antes da fila do gsKit.
6. Áudio: `audsrv_wait_audio(N)` acorda quando há N bytes livres (anel de 20480 B a 48 kHz); a thread fica 8 níveis acima da principal (se a principal tiver prioridade < 16, ela é movida para 40).

## 5. Não feito / riscos
- Janelas, fades/alpha (BLDCNT), OBJ semitransparente, BG/OBJ afins, mosaico, HDMA continuam no PPU de software (custo como no 1.3). Próximo passo natural: fades inteiros (brilho) e alpha por camada no GS, guiado pelo que o console mostrar.
- Memória do EE: ELF ~6,5 MB estáticos (+0,4 MB do GS PPU) + ROM 16 MB + filas do gsKit + áudio; deve caber nos 32 MB, mas **não medi no EE**. Se o malloc falhar, o áudio silencia (não derruba o jogo).
- Só testei título, abertura e casa do Link no host; **Hyrule Town, inimigos, itens, menus e dungeons não foram testados**. Sem analógico, sem IRX de USB, sem tela de erro se faltar o ROM. PAL ~50 Hz. `PORT_IGNORE_STATIC_ASSERTS` ligado.

## Save (igual ao 1.3)
`mc0:/TMC/tmc.sav` → ao lado do ELF → só RAM (quadrado vermelho no canto superior direito = o progresso não está sendo gravado).
