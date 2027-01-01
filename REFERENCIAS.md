# Referências utilizadas

## Port de 3DS

Revisão consultada: `ae254722ac39fab63383a945cf1845de580a6566`.

- https://github.com/EstebanPdN/zelda-tmc-3ds/blob/ae254722ac39fab63383a945cf1845de580a6566/platform/3ds/source/port_audio_3ds.c — frequência reduzida de mixagem, fila e worker próprios.
- https://github.com/EstebanPdN/zelda-tmc-3ds/blob/ae254722ac39fab63383a945cf1845de580a6566/src/third_party/agbplay_core/SoundMixer.cpp — caminho sem mixdown mestre duplicado e sem multiplicações por ganho unitário.
- https://github.com/EstebanPdN/zelda-tmc-3ds/blob/ae254722ac39fab63383a945cf1845de580a6566/docs/superpowers/specs/2026-08-17-old3ds-performance-design.md — reduzir transferências e manter o software como referência para caminhos gráficos exatos.

As chamadas de NDSP, libctru e renderização PICA200 não foram transplantadas: o executável usa audsrv/SPU2 e o GS do PS2.

## PS2SDK

Código auditado: `47f6b2e276cba202999d3f24081f56c844ee30aa`.

- https://github.com/ps2dev/ps2sdk/blob/47f6b2e276cba202999d3f24081f56c844ee30aa/iop/sound/audsrv/src/audsrv.c — posições iniciais do anel, espera por espaço e início da reprodução.
- https://github.com/ps2dev/ps2sdk/blob/47f6b2e276cba202999d3f24081f56c844ee30aa/iop/sound/audsrv/src/upsamplers.c — formato PCM estéreo 24 kHz para 48 kHz.
- https://github.com/ps2dev/ps2sdk/blob/47f6b2e276cba202999d3f24081f56c844ee30aa/ee/rpc/audsrv/src/audsrv_rpc.c — cópia do PCM para o buffer RPC e contagem de bytes enviados.
- https://github.com/ps2dev/ps2sdk/blob/47f6b2e276cba202999d3f24081f56c844ee30aa/ee/sbv/src/patch_enable_lmb.c — habilitação de carregamento de módulos em memória.

Compilação entregue: distribuição oficial ps2dev v2.0.0, GCC 15.2.0. A tabela de formatos do audsrv.irx efetivamente embutido foi verificada: contém 24000/16/2 e 48000/16/2.
