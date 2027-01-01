# The Minish Cap para PS2 — revisão 3: áudio e otimizações

Esta revisão corrige uma espera circular que impedia o início do áudio no pacote m2. Inclui o ELF recompilado, fontes completos em `source/`, os patches e os testes. A ROM fica externa.

## Executar

1. Coloque `tmc.gba` (a ROM USA/BZME enviada) junto de `tmc_ps2.elf`.
2. Execute o ELF pelo seu lançador de homebrew ou configure o HostFS no PCSX2.
3. Os saves continuam em `mc0:/TMC/tmc.sav` quando o cartão está acessível; alternativamente, junto do ELF.

Controles: círculo = A, X = B, L1/R1 = L/R; Start, Select e direcional. L3 mostra os tempos de execução e imprime diagnósticos no console; R3 muda a escala; L3+R3 alterna entre o renderizador GS e software. Solte os botões para efetivar esses atalhos.

## Correções de áudio

- O primeiro bloco é enviado antes de `audsrv_wait_audio`. Antes, o programa pedia 12.288 bytes livres, mas a fila parada só tinha 10.240; a leitura precisava começar para liberar o restante. Isso bloqueava a thread sem tocar som.
- A inicialização habilita `LoadModuleBuffer` no IOP antes dos módulos embutidos, por meio de `sbv_patch_enable_lmb`.
- `StartThread`, a preparação inicial e envios incompletos são verificados. Um bloco parcialmente enviado é concluído antes de gerar o próximo.
- A thread de áudio continua independente da velocidade do vídeo. Seus erros, blocos enviados e tempo de mixagem aparecem no diagnóstico L3.

## Otimizações

A referência foi `EstebanPdN/zelda-tmc-3ds`, commit `ae254722ac39fab63383a945cf1845de580a6566`. O código específico do DSP/ARM do 3DS não é compatível com o PS2; foram adaptadas as estratégias de reduzir a frequência da mixagem e evitar trabalho duplicado.

- **24 kHz estéreo na CPU**, convertido para 48 kHz pelo `audsrv` no IOP. O formato usa uma proporção exata de 2:1. Um servidor antigo que recuse 24 kHz usa a alternativa de 48 kHz. O módulo embutido nesta compilação aceita ambos.
- **Uma única mixagem final**: removida a construção de um buffer mestre que o backend nunca usava. A multiplicação de volume por 1 também é dispensada, como no caminho otimizado do 3DS.
- **Transferências menores ao GS**: apenas faixas de 16 linhas alteradas são enviadas. Faixas adjacentes são agrupadas; regiões intactas entre tiles distantes ficam na VRAM.
- **Fades globais no GS**: clareamento/escurecimento que seleciona todas as camadas e o fundo é aplicado às paletas, com arredondamento exato em 5 bits. Alpha, fades parciais, janelas, HDMA e outros casos não suportados mantêm o renderizador de software.

A sincronização de vídeo permanece a do port: aproximadamente 60 Hz em NTSC e 50 Hz em PAL. Esta revisão não adiciona um limite de 30 FPS nem descarte de quadros de simulação.

## Validação e limites

- Compilação completa para o Emotion Engine com ps2dev v2.0.0 / GCC 15.2.0.
- Nove cenários de teste da saída de áudio: início, alternativa de frequência, falhas de inicialização, envio parcial, envio zero e interrupção por erros persistentes.
- 507 músicas/efeitos mapeados na ROM exercitados em 24 e 48 kHz, incluindo comandos de volume, pan, stop, continue e pausa. Os hashes do PCM antes/depois coincidem **quando comparados na mesma frequência**; zero comandos perdidos.
- Execução do jogo com a ROM enviada: 12.000 quadros; 5.975 quadros produzidos pelo GS comparados ao software, sem pixels diferentes. Áudio gerado sem clipping e sem comandos perdidos.
- Testes gráficos aleatórios: 9.000 iterações adicionais, incluindo fades e estados não suportados, sem divergências.
- Benchmark nativo no computador: mediana de 37,000 para 18,391 microssegundos por bloco de teste, cerca de **50% menos tempo de mixagem** no perfil novo. Não é uma medição de FPS do PS2.
- Caso de dois tiles distantes alterados: upload de 102.400 para 4.096 bytes, mantendo a mesma imagem.

**O ELF não foi executado em PS2 físico nem no PCSX2.** O teste do jogo utiliza o núcleo de 32 bits num harness de host e um modelo do GS; o teste de streaming simula as regras do `audsrv`. A saída física no SPU2, os tempos de execução no EE e o comportamento do GS real ainda precisam ser confirmados. A execução automatizada cobriu título, abertura e a casa de Link, não o jogo inteiro.

Veja `TESTES.md` para os resultados detalhados. `README-m2-original.md` é apenas o histórico do pacote anterior.

## Compilar

Os fontes já estão preparados:

```sh
cd source
make -f Makefile.ps2 PS2DEV=/caminho/ps2dev
```

O resultado fica em `source/build/ps2/tmc_ps2.elf`. Não é necessário extrair a ROM para compilar. O toolchain deve incluir gsKit, audsrv, libsd, libpatches e bin2c.

Para aplicar somente o port sobre um checkout limpo da base original:

```sh
git clone https://github.com/999sian/tmc.git picori
cd picori
git checkout d377558d973c648e8d0dc491bf99af9aaa0d8067
cd ..
bash tmc-ps2-m2/apply.sh picori
cd picori
make -f Makefile.ps2 PS2DEV=/caminho/ps2dev
```

## Reexecutar testes no computador

Na pasta `source/`, com GCC/G++ e C++20:

```sh
sh port/ps2/tests/run_audio_stream_test.sh
sh port/ps2/tests/run_audio_rom_test.sh /caminho/tmc.gba 24000
CFLAGS_EXTRA='' GS_FADE=1 sh port/ps2/tests/run_gsppu_fuzz.sh 3000 11
CFLAGS_EXTRA='' GS_WILD=1 sh port/ps2/tests/run_gsppu_fuzz.sh 3000 9
```

O jogo completo no host usa `Makefile.hostcheck` e requer bibliotecas C/C++ de 32 bits. Execute `tmc_host32` numa pasta de testes com uma cópia da ROM junto do executável; use saves de teste. `TMC_WAV=saida.wav` habilita a captura do áudio; `TMC_AUDIO_RATE=48000` seleciona a frequência antiga para comparação; `TMC_GSDIFF=1` compara cada quadro elegível do GS ao software.

## Créditos e licenças

- Project Picori / 999sian/tmc, base `d377558d973c648e8d0dc491bf99af9aaa0d8067`: GPL-3.0; ver `source/LICENSE`.
- EstebanPdN/zelda-tmc-3ds: referência para as otimizações; ver `REFERENCIAS.md`.
- agbplay, ipatix e colaboradores: LGPL-3.0; ver `source/libs/agbplay_core/LICENSE` e `COPYING.LESSER`. Os fontes modificados estão incluídos e podem ser recompilados/religados com os comandos acima.
- PS2SDK, gsKit e toolchain ps2dev: componentes e licenças próprios. Distribuição do toolchain utilizada: https://github.com/ps2dev/ps2dev/releases/tag/v2.0.0
