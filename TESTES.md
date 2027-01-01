# Validação — 17/11/2026

ELF entregue: SHA-256 `6b1954e239372d31fa46273c7bdff29040591f7ea530119a954bb6424e62df2d`.
ROM utilizada nos testes: BZME, 16.777.216 bytes; SHA-1 `6838e0405c1be5d867d84e019d1f131a366b07ad`. A ROM não está neste pacote.

## Áudio

Nove cenários do código real de streaming com SDK/audsrv simulado: todos passaram. O modelo reproduz a fila inicialmente meio cheia e o ponteiro de leitura parado até `play_audio`. Testes também cobrem envios parciais, envio zero, falhas de criação/início da thread e formato alternativo.

507 entradas mapeadas, 120 blocos por entrada, total de 60.840 blocos por frequência. 503 produziram amostras não nulas no roteiro de teste; as mesmas quatro entradas ficaram silenciosas na versão antiga e na nova. Nenhum comando perdido; nenhum pico atingiu 32767. Todos os hashes, contagens de amostras não nulas e picos coincidiram entre antigo e novo a 24 kHz e, separadamente, a 48 kHz.

O WAV dos 3.600 quadros do jogo em 48 kHz também foi comparado por bytes com o antigo: idêntico. A versão de 24 kHz preservou a mesma sequência visual, com hash `c8dd1cda5d5d58e3`.

Benchmark nativo, três pares intercalados, mesmas 507 entradas e comandos:

| Perfil | Rodada 1 (µs/bloco) | Rodada 2 | Rodada 3 | Mediana |
|---|---:|---:|---:|---:|
| M2, 48 kHz | 37,577 | 37,000 | 36,203 | 37,000 |
| Revisão 3, 24 kHz | 18,284 | 18,391 | 18,584 | 18,391 |

Redução de aproximadamente 50,3% no tempo de mixagem desse benchmark. Os valores não estimam os FPS do Emotion Engine.

## Gráficos

- Jogo real, harness x86 de 32 bits executado com qemu-i386: 12.000 quadros.
- 5.975 quadros produzidos pelo GS e comparados ao renderizador de software: zero pixels diferentes e zero anomalias do modelo.
- 4.652 quadros reutilizaram uma imagem cujas entradas não haviam mudado; isso não pula a simulação do jogo.
- Áudio dessa execução: 4.800.000 frames estéreo, pico 28085, zero clipping, zero comandos perdidos.
- Fuzzer: 600 iterações em cada uma das duas convenções de amostragem; mais 3.000 com fades, 3.000 normais e 3.000 com estados irrestritos. Zero divergências e zero anomalias.
- Teste específico de upload esparso: 102.400 bytes no M2 e 4.096 na revisão nova (96% menos nesse caso). Pixels iguais à referência.

## Compilação e reprodução

O ELF foi recompilado do zero a partir da pasta `source/` que acompanha este pacote. GCC 15.2.0, ps2dev v2.0.0, flags MIPS R5900; log em `validation/build-clean.log`. A única nota do compilador refere-se a um bitfield do código-base em `pauseMenu.c`.

Os logs resumidos estão em `validation/`; fontes dos testes em `source/port/ps2/tests/`. Para reconstruir a versão antiga para comparação, use o pacote m2 original com a base Picori `d377558d973c648e8d0dc491bf99af9aaa0d8067`.

## O que ainda não foi validado

Não houve execução do ELF em PS2 físico ou PCSX2. Ainda é necessário confirmar a reprodução na saída SPU2 e o desempenho real do EE/GS. O harness percorreu título, abertura e a casa de Link; não valida todas as áreas, batalhas, chefes e transições do jogo. O modelo gráfico verifica os pixels e pacotes, não a temporização do hardware.
