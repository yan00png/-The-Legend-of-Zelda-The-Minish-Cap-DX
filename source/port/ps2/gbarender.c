#ifndef HB_OFF
#define HB_OFF 0
#endif
/* Logica de desenho: decide O QUE desenhar (camadas, sprites, efeitos) e em que ordem.
 * O COMO fica no backend (GS). Sem rasterizacao por software. */
#include <string.h>
#include "gfx_cache.h"
#include "gfx_backend.h"

#include "port_gba_mem.h"
#include "port_hdma.h"
#include "cpu/mode1.h"
#ifdef PORT_MZM
extern uint8_t virtuappu_mode1_obj_clip_mark[];
extern int virtuappu_mode1_obj_clip_y, virtuappu_mode1_obj_clip_enable;
#endif
#define gGbaIo gIoMem
#define gGbaOam ((unsigned char *)gOamMem)
#define gGbaPalram ((unsigned char *)gBgPltt)
static uint16_t Io16(int off) { return *(uint16_t *)(gGbaIo + off); }

static const uint8_t kW[3][4] = {{8,16,32,64},{16,32,32,64},{8,8,16,32}};
static const uint8_t kH[3][4] = {{8,16,32,64},{8,8,16,32},{16,32,32,64}};

int gRenderIgc;
int gRenderWsOn;
static int sWs;
#ifdef PORT_MZM
extern int16_t gMainGameMode;
extern uint8_t gPauseScreenFlag, gCurrentCutscene;
extern int16_t gSubGameMode1;
extern uint8_t gInGameCutscene[];   /* struct InGameCutscene: [3] = numero da cena (bit 7 = ja comecou) */
/* 16:9 nativo: colunas extras (em pixels do GBA) desta frame. So ha mapa/jogo de verdade fora dos 240 px durante o gameplay em sala;
 * telas fixas (pausa, item, mapa, titulo, cutscenes, game over...) nao foram feitas para isso e mostrariam lixo repetido nas laterais
 * (fundos de 256 px que se repetem, sprites e VRAM antiga): la as laterais ficam pretas (BeSetWsMask). */
static int WsSafeScene(void)
{
    switch (gMainGameMode)
    {
    case 4:    /* GM_INGAME */
    case 7:    /* GM_CHOZODIA_ESCAPE */
    case 9:    /* GM_TOURIAN_ESCAPE */
    case 11:   /* GM_DEMO */
        /* pausa, item, mapa baixado e dica Chozo rodam dentro do INGAME; cutscene em andamento ou jogo ainda sem sala (submodo 0) tambem nao */
        gRenderIgc = gInGameCutscene[3] & 0x7F;
        /* IGC_CLOSE_UP (4): close do rosto da Samus, tela fixa dentro do INGAME (as laterais mostrariam lixo do wrap do fundo) */
        return gPauseScreenFlag == 0 && gCurrentCutscene == 0 && gSubGameMode1 != 0 && gRenderIgc != 4;
    }
    return 0;
}
extern uint16_t gBg0XPosition, gBg1XPosition, gBg2XPosition;   /* posicao dos fundos em sub-pixels (1 px = 4) */
extern struct { uint8_t bytes[64]; } gCurrentRoomEntry;       /* so os bytes bg0Prop..bg2Prop (1..3) */
extern struct { struct { uint16_t *pDecomp; uint16_t width, height; } backgrounds[3]; } gBgPointersAndDimensions;
#else
static int WsSafeScene(void) { return 0; }   /* FE8: sem colunas extras (tela fixa 240x160) */
#endif
uint8_t gPortHudOamCount;   /* preenchido por HudUpdateOam (hud.c): slots 0..n-1 sao o HUD */
#ifdef PORT_MZM
#define PORT_MZM_ROOM (gMainGameMode == 4)
#define PORT_MZM_HUD (gMainGameMode == 4)
#else
#define PORT_MZM_ROOM 0
#define PORT_MZM_HUD 0
extern uint16_t gBg0XPosition, gBg1XPosition, gBg2XPosition;
static struct { uint8_t bytes[64]; } gCurrentRoomEntry;
static struct { struct { uint16_t *pDecomp; uint16_t width, height; } backgrounds[3]; } gBgPointersAndDimensions;
#endif
static int sTopOpq;   /* bit da camada BG opaca pintada mais recentemente (o que fica imediatamente abaixo do proximo sprite/camada) */
static int sEffect, sFirst, sSecond, sEva, sEvb, sEvy, sAdd, sTwo, sFullFade, sDrawn, sScratch;

/* faixa [y0,y1) com scroll constante; pode cruzar a borda do mapa: ate 4 retangulos */
/* ---- janelas (WIN0/WIN1): a tela e dividida em celulas retangulares; cada uma tem a mascara de camadas visiveis
 * (bits 0-3 BG0-3, 4 OBJ, 5 efeitos de cor). Cada quad e recortado (geometria + UV) para as celulas que mostram a camada.
 * Cobre tambem janelas por linha (DMA/callback de HBlank: bomba de poder, fuga de Chozodia). Janela de OBJ (modo 2): mascara por pixel montada na CPU a partir dos sprites (tela de status) e
 * convertida em celulas por linha, so na area fora de WIN0/WIN1. */
#define MAXCELL 1600
static struct { short x0, y0, x1, y1; uint8_t mask; } sCell[MAXCELL];
static int sNCell, sWinOn;
#ifdef PORT_MZM
#else
#endif

static uint8_t Io8(int off) { return gGbaIo[off]; }

/* ---- HBlank por linha: o jogo (FE8) instala handlers de HBlank que reescrevem registradores a cada scanline (scroll vertical,
 * janela do minimapa/circulo, mistura do legenda/texto de CG...). Roda o handler como o hardware faria (VCOUNT = linha cujo HBlank
 * acabou) e guarda o valor desses registradores para cada linha visivel; o desenho le sLn[linha][...] em vez do registrador. */
#define HBN 37
static const uint8_t kHbOff[HBN] = { 0x10, 0x12, 0x14, 0x16, 0x18, 0x1A, 0x1C, 0x1E, 0x40, 0x42, 0x44, 0x46, 0x48, 0x4A, 0x50, 0x52, 0x54,
                                     0x08, 0x0A, 0x0C, 0x0E,                                                 /* BGxCNT (prioridade por linha: tela de pausa) */
                                     0x20, 0x22, 0x24, 0x26, 0x28, 0x2A, 0x2C, 0x2E,                         /* BG2 PA PB PC PD X Y */
                                     0x30, 0x32, 0x34, 0x36, 0x38, 0x3A, 0x3C, 0x3E };                      /* BG3 PA PB PC PD X Y */
enum { HB_BG = 0, HB_W0H = 8, HB_W1H = 9, HB_W0V = 10, HB_W1V = 11, HB_BLD = 14, HB_BLA = 15, HB_BLY = 16, HB_CNT = 17, HB_AFF = 21 };
static uint8_t sHbHit[HBN];
static uint16_t sLn[160][HBN];
static int sHbOn;
static void HbSim(void)
{
    sHbOn = 0;
    memset(sHbHit, 0, sizeof sHbHit);
    if (!port_hdma_has_active_channels()) return;
    int any = 0;
    for (int k = 0; k < HBN; k++)
    {
        uint16_t v;
        int hit = port_hdma_value_at(gGbaIo + kHbOff[k], 0, &v);
        sHbHit[k] = hit != 0;
        if (!hit) continue;
        any = 1;
    }
    if (!any) return;
    for (int y = 0; y < 160; y++)
        for (int k = 0; k < HBN; k++)
        {
            uint16_t v;
            sLn[y][k] = port_hdma_value_at(gGbaIo + kHbOff[k], y, &v) ? v : Io16(kHbOff[k]);
        }
    sHbOn = 1;
}
/* valor do registrador k na linha y: handler de HBlank, senao o registrador */
static uint16_t RegAt(int k, int y) { return sHbOn ? sLn[y][k] : Io16(kHbOff[k]); }

/* faixa de linhas [sBy0,sBy1) desenhada agora (mistura/fade por faixa); 0..160 = tela inteira */
static int sBy0 = 0, sBy1 = 160;


static uint8_t sOw[160][240];
static int BuildObjMask(uint16_t dispcnt)
{
    const uint16_t *oam = (const uint16_t *)gGbaOam;
    static uint8_t buf[64 * 64];
    int any = 0, oneD = (dispcnt >> 6) & 1;
    memset(sOw, 0, sizeof sOw);
    for (int i = 127; i >= 0; i--)
    {
        uint16_t a0 = oam[i * 4], a1 = oam[i * 4 + 1], a2 = oam[i * 4 + 2];
        int aff = (a0 >> 8) & 1, dbl = (a0 >> 9) & 1;
        if (((a0 >> 10) & 3) != 2 || (!aff && dbl)) continue;
        int shape = a0 >> 14, sz = a1 >> 14;
        if (shape == 3) continue;
        int wT = kW[shape][sz] >> 3, hT = kH[shape][sz] >> 3, is8 = (a0 >> 13) & 1;
        int oy = a0 & 0xFF, ox = a1 & 0x1FF;
        if (ox >= 384) ox -= 512;
        if (oy >= 160) oy -= 256;
        int w = wT * 8, h = hT * 8, bw = w << (aff & dbl), bh = h << (aff & dbl);
        int hf = !aff && ((a1 >> 12) & 1), vf = !aff && ((a1 >> 13) & 1);
        int rowBytes = wT * (is8 ? 8 : 4);
        GfxAssembleObj(is8, oneD, a2 & 0x3FF, wT, hT, buf);
        int ipa = 0, ipb = 0, ipc = 0, ipd = 0;
        if (aff) { int g = (a1 >> 9) & 31; ipa = (int16_t)oam[g * 16 + 3]; ipb = (int16_t)oam[g * 16 + 7]; ipc = (int16_t)oam[g * 16 + 11]; ipd = (int16_t)oam[g * 16 + 15]; }
        for (int py = 0; py < bh; py++)
        {
            int y = oy + py;
            if (y < 0 || y >= 160) continue;
            for (int px = 0; px < bw; px++)
            {
                int x = ox + px;
                if (x < 0 || x >= 240) continue;
                int on, sx, sy;
                if (!aff) { sx = hf ? w - 1 - px : px; sy = vf ? h - 1 - py : py; }
                else
                {
                    /* afim: a mesma transformada do hardware (ponto fixo 8.8 em torno do centro) leva o pixel da tela ao pixel do sprite */
                    int dx = px - bw / 2, dy = py - bh / 2;
                    sx = ((ipa * dx + ipb * dy) >> 8) + w / 2; sy = ((ipc * dx + ipd * dy) >> 8) + h / 2;
                    if (sx < 0 || sx >= w || sy < 0 || sy >= h) continue;
                }
                { uint8_t b = buf[sy * rowBytes + (is8 ? sx : sx >> 1)]; on = (is8 ? b : (sx & 1 ? b >> 4 : b & 15)) != 0; }
                if (on) { sOw[y][x] = 1; any = 1; }
            }
        }
    }
    return any;
}

static void EmitCell(int x0, int x1, int y, int m)
{
    if (x0 >= x1) return;
    for (int k = sNCell - 1; k >= 0 && k >= sNCell - 24; k--)
        if (sCell[k].x0 == x0 && sCell[k].x1 == x1 && sCell[k].mask == m && sCell[k].y1 == y) { sCell[k].y1 = y + 1; return; }
    if (sNCell >= MAXCELL) return;
    sCell[sNCell].x0 = x0; sCell[sNCell].x1 = x1; sCell[sNCell].y0 = y; sCell[sNCell].y1 = y + 1; sCell[sNCell].mask = (uint8_t)m;
    sNCell++;
}

/* area [xa,xb) x [ya,yb) fora de WIN0/WIN1: o que a janela de OBJ cobre usa a mascara OBJWIN */
static void EmitOutside(int xa, int xb, int ya, int yb, int mOut, int mObj)
{
    for (int y = ya; y < yb; y++)
    {
        int cur = xa, x = xa < 0 ? 0 : xa, end = xb > 240 ? 240 : xb;
        while (x < end)
        {
            if (!sOw[y][x]) { x++; continue; }
            int rs = x; while (x < end && sOw[y][x]) x++;
            EmitCell(cur, rs, y, mOut); EmitCell(rs, x, y, mObj); cur = x;
        }
        EmitCell(cur, xb, y, mOut);
    }
}

static void BuildWindows(uint16_t dispcnt)
{
    sNCell = 0; sWinOn = 0;
    int w0 = (dispcnt >> 13) & 1, w1 = (dispcnt >> 14) & 1;
    int wo = (dispcnt >> 15) & 1;
    if (wo) wo = BuildObjMask(dispcnt);
    if (!w0 && !w1 && !wo) return;
    sWinOn = 1;
    uint8_t mk[3] = { (uint8_t)(Io8(0x48) & 0x3F), (uint8_t)(Io8(0x49) & 0x3F), (uint8_t)(Io8(0x4A) & 0x3F) };
    int v[2][2], en[2] = { w0, w1 };
    for (int i = 0; i < 2; i++)
    {
        int vv = Io16(0x44 + i * 2), t = vv >> 8, b = vv & 255;
        if (b > 160 || t > b) b = 160;
        v[i][0] = t; v[i][1] = b;
    }
    /* valores por linha de WIN0H/WIN1H: registrador, ou callback de HBlank, ou DMA de HBlank */
    static uint16_t hv[2][160];
    for (int y = 0; y < 160; y++)
        for (int i = 0; i < 2; i++)
        {
            uint16_t x = RegAt(HB_W0H + i, y);
            PlatformHblankValue((uintptr_t)gGbaIo + 0x40 + i * 2, y, &x);
            hv[i][y] = x;
        }
    int y0 = 0;
    for (int y = 1; y <= 160; y++)
    {
        int same = y < 160;
        if (same)
            for (int i = 0; i < 2; i++)
            {
                int a = en[i] && y >= v[i][0] && y < v[i][1], b = en[i] && (y - 1) >= v[i][0] && (y - 1) < v[i][1];
                if (a != b || (a && hv[i][y] != hv[i][y - 1])) same = 0;
            }
        if (same) continue;
        /* faixa [y0, y) com a mesma configuracao */
        int ly = y0, l[2], r[2], in[2];
        for (int i = 0; i < 2; i++)
        {
            in[i] = en[i] && ly >= v[i][0] && ly < v[i][1];
            l[i] = hv[i][ly] >> 8; r[i] = hv[i][ly] & 255;
            if (r[i] > 240 || l[i] > r[i]) r[i] = 240;
            if (l[i] == 0) l[i] = -1000;
            if (r[i] >= 240) r[i] = 1000;
        }
        int xs[6], nx = 0; xs[nx++] = -1000; xs[nx++] = 1000;
        for (int i = 0; i < 2; i++) if (in[i]) { xs[nx++] = l[i]; xs[nx++] = r[i]; }
        for (int a = 1; a < nx; a++) { int t = xs[a], b = a - 1; while (b >= 0 && xs[b] > t) { xs[b + 1] = xs[b]; b--; } xs[b + 1] = t; }
        for (int a = 0; a + 1 < nx; a++)
        {
            if (xs[a] == xs[a + 1] || sNCell >= MAXCELL) continue;
            int mid = (xs[a] + xs[a + 1]) / 2, m = mk[2], outside = 0;
            if (in[0] && mid >= l[0] && mid < r[0]) m = mk[0];
            else if (in[1] && mid >= l[1] && mid < r[1]) m = mk[1];
            else outside = 1;
            if (outside && wo) { EmitOutside(xs[a], xs[a + 1], y0, y, m, (uint8_t)(Io8(0x4B) & 0x3F)); continue; }
            sCell[sNCell].x0 = xs[a]; sCell[sNCell].x1 = xs[a + 1]; sCell[sNCell].y0 = y0; sCell[sNCell].y1 = y; sCell[sNCell].mask = (uint8_t)m;
            sNCell++;
        }
        y0 = y;
    }
}

static int WinAnyLayer(int layer)
{
    if (!sWinOn) return 1;
    for (int i = 0; i < sNCell; i++) if (sCell[i].mask & (1 << layer)) return 1;
    return 0;
}

/* BeQuad com recorte pelas janelas. layer: 0-3 = BG, 4 = OBJ */
static void Q(int layer, int tex, int clut, float x, float y, float w, float h, float u0, float v0, float u1, float v1, int alpha, int shade)
{
    if (!sWinOn)
    {
        if (sBy0 == 0 && sBy1 == 160) { BeQuad(tex, clut, x, y, w, h, u0, v0, u1, v1, alpha, shade); return; }
        float cy0 = y > sBy0 ? y : sBy0, cy1 = y + h < sBy1 ? y + h : sBy1;
        if (cy0 >= cy1) return;
        float va = v0 + (v1 - v0) * (cy0 - y) / h, vb = v0 + (v1 - v0) * (cy1 - y) / h;
        BeQuad(tex, clut, x, cy0, w, cy1 - cy0, u0, va, u1, vb, alpha, shade);
        return;
    }
    for (int i = 0; i < sNCell; i++)
    {
        if (!(sCell[i].mask & (1 << layer))) continue;
        float cx0 = x > sCell[i].x0 ? x : sCell[i].x0, cx1 = x + w < sCell[i].x1 ? x + w : sCell[i].x1;
        float cy0 = y > sCell[i].y0 ? y : sCell[i].y0, cy1 = y + h < sCell[i].y1 ? y + h : sCell[i].y1;
        if (cy0 < sBy0) cy0 = sBy0;
        if (cy1 > sBy1) cy1 = sBy1;
        if (cx0 >= cx1 || cy0 >= cy1) continue;
        float ua = u0 + (u1 - u0) * (cx0 - x) / w, ub = u0 + (u1 - u0) * (cx1 - x) / w;
        float va = v0 + (v1 - v0) * (cy0 - y) / h, vb = v0 + (v1 - v0) * (cy1 - y) / h;
        int fx = sCell[i].mask & 0x20;
        BeQuad(tex, clut, cx0, cy0, cx1 - cx0, cy1 - cy0, ua, va, ub, vb, fx ? alpha : 128, fx ? shade : 128);
    }
}

/* BeQuadAffine recortado pela faixa de linhas atual (poligono TL,TR,BR,BL contra y0<=y<=y1, UV interpolado, leque de triangulos) */
static void QA(int tex, int clut, const float *x, const float *y, const float *u, const float *v, int alpha, int shade)
{
    if (sBy0 == 0 && sBy1 == 160) { BeQuadAffine(tex, clut, x, y, u, v, alpha, shade); return; }
    static const int ord[4] = { 0, 1, 3, 2 };
    float p[12][4]; int n = 0;
    for (int i = 0; i < 4; i++) { int k = ord[i]; p[n][0] = x[k]; p[n][1] = y[k]; p[n][2] = u[k]; p[n][3] = v[k]; n++; }
    for (int side = 0; side < 2 && n; side++)
    {
        float q[12][4]; int m = 0; float lim = side ? (float)sBy1 : (float)sBy0;
        for (int i = 0; i < n; i++)
        {
            const float *a = p[i], *b = p[(i + 1) % n];
            float da = side ? lim - a[1] : a[1] - lim, db = side ? lim - b[1] : b[1] - lim;
            if (da >= 0 && m < 11) { for (int c = 0; c < 4; c++) q[m][c] = a[c]; m++; }
            if ((da >= 0) != (db >= 0) && m < 11) { float t = da / (da - db); for (int c = 0; c < 4; c++) q[m][c] = a[c] + (b[c] - a[c]) * t; m++; }
        }
        for (int i = 0; i < m; i++) for (int c = 0; c < 4; c++) p[i][c] = q[i][c];
        n = m;
    }
    for (int i = 1; i + 1 < n; i++)
    {
        float xs[4] = { p[0][0], p[i][0], p[i + 1][0], p[i + 1][0] }, ys[4] = { p[0][1], p[i][1], p[i + 1][1], p[i + 1][1] };
        float us[4] = { p[0][2], p[i][2], p[i + 1][2], p[i + 1][2] }, vs[4] = { p[0][3], p[i][3], p[i + 1][3], p[i + 1][3] };
        BeQuadAffine(tex, clut, xs, ys, us, vs, alpha, shade);
    }
}

/* 16:9 nativo (estado do frame): largura visivel e dados publicados pelo jogo (ver port_linked_stubs.c) */
extern uint16_t *virtuappu_mode1_ws_shadow[4];
extern int virtuappu_mode1_ws_shadow_base_tile[4], virtuappu_mode1_ws_hud_right_anchor, virtuappu_mode1_ws_msg_shift;
extern int virtuappu_mode1_ws_msg_x0, virtuappu_mode1_ws_msg_x1, virtuappu_mode1_ws_msg_y0, virtuappu_mode1_ws_msg_y1;
extern int gBgExtOn[4];
extern int Port_Widescreen_EffectiveViewWidth(void), Port_Widescreen_ShadowsLive(void);
extern void Port_Widescreen_SetWindowPixels(int w, int h);
static int sV = 240;   /* largura visivel do jogo neste frame (240..284) */

/* Colunas [xlo,xhi) da camada (x como na tela nativa), desenhadas em x + dx. extU >= 0: as colunas a partir de x=240 vem das colunas
 * extras (shadow tilemap) da textura, que comecam em u = extU. */
static void DrawBgSpan(int bg, int alpha, int shade, int y0, int y1, int hofs, int vofs, int xlo, int xhi, int dx, int extU)
{
    BgLayerCache *L = &gBgLayer[bg];
    int W = L->wPx, H = L->hPx, clut = L->is8bpp ? CLUT_BG8 : CLUT_BG4;
    hofs &= W - 1; vofs &= H - 1;
    if (xlo >= xhi || y0 >= y1) return;
    /* o que e tile 100% transparente nao precisa de fill no GS: desenha em faixas de 1 tile de altura so os trechos com conteudo.
     * Camadas totalmente cheias (e sem tile vazio na area visivel) seguem no caminho de 1 quad. */
#define BGSX(x) ((extU >= 0 && (x) >= 240) ? extU + ((x) - 240) : ((hofs + (x)) % W + W) % W)
    int anyEmpty = 0;
#ifdef USE_SKIP_EMPTY
    for (int y = y0; y < y1 && !anyEmpty;)
    {
        int sy = (vofs + y) % H, ty = sy >> 3, hs = 8 - (sy & 7);
        for (int x = xlo; x < xhi && !anyEmpty; x += 8 - (BGSX(x) & 7))
            anyEmpty = L->empty[ty * 64 + (BGSX(x) >> 3)];
        y += hs;
    }
#endif
    if (!anyEmpty)
    {
        for (int y = y0; y < y1;)
        {
            int sy = (vofs + y) % H, hs = y1 - y < H - sy ? y1 - y : H - sy;
            for (int x = xlo; x < xhi;)
            {
                int sx = BGSX(x), ws;
                if (extU >= 0 && x >= 240) ws = xhi - x;
                else { ws = xhi - x < W - sx ? xhi - x : W - sx; if (extU >= 0 && x + ws > 240) ws = 240 - x; }
                Q(bg, bg, clut, x + dx, y, ws, hs, sx, sy, sx + ws, sy + hs, alpha, shade);
                x += ws;
            }
            y += hs;
        }
        return;
    }
    for (int y = y0; y < y1;)
    {
        int sy = (vofs + y) % H, ty = sy >> 3, hs = 8 - (sy & 7);
        if (hs > y1 - y) hs = y1 - y;
        int rx = 0, rsx = 0, rw = 0;   /* trecho aberto: x na tela, x na camada, largura */
        for (int x = xlo; x < xhi;)
        {
            int sx = BGSX(x), tc = sx >> 3, seg = 8 - (sx & 7);
            if (seg > xhi - x) seg = xhi - x;
            int emp = L->empty[ty * 64 + tc];
            if (rw && (emp || (tc == 0 && x < 240) || (extU >= 0 && x == 240))) { Q(bg, bg, clut, rx + dx, y, rw, hs, rsx, sy, rsx + rw, sy + hs, alpha, shade); rw = 0; }
            if (!emp) { if (!rw) { rx = x; rsx = sx; } rw += seg; }
            x += seg;
        }
        if (rw) Q(bg, bg, clut, rx + dx, y, rw, hs, rsx, sy, rsx + rw, sy + hs, alpha, shade);
        y += hs;
    }
#undef BGSX
}

/* Uma faixa de linhas [y0,y1) com scroll constante. Em 16:9 (sV > 240):
 *  - BGs do mapa (com shadow tilemap): vao ate sV, as colunas alem de 240 vem das colunas extras;
 *  - BG0 (texto/HUD): o HUD da direita (x >= 176) ancora na borda direita, e a caixa de mensagem fica centrada (mesmas regras do PPU);
 *  - os outros ficam nos 240 px nativos (BGs de 512 px repetem normalmente). */
static void DrawBgStrip(int bg, int alpha, int shade, int y0, int y1, int hofs, int vofs)
{
    BgLayerCache *L = &gBgLayer[bg];
    if (sV <= 240) { DrawBgSpan(bg, alpha, shade, y0, y1, hofs, vofs, 0, 240, 0, -1); return; }
    if (gBgExtOn[bg])
    {
        /* coluna de textura onde o jogo colocou o x = 240 (mesma conta do PPU: idx = (tile_col - base) mod 32) */
        int h = hofs & 255, tcol = ((h + 240) >> 3) & 31;
        int idx = (tcol - virtuappu_mode1_ws_shadow_base_tile[bg] + 32) % 32;
        DrawBgSpan(bg, alpha, shade, y0, y1, hofs, vofs, 0, sV, 0, 256 + idx * 8 + ((h + 240) & 7));
        return;
    }
    if (L->wPx >= 512) { DrawBgSpan(bg, alpha, shade, y0, y1, hofs, vofs, 0, sV, 0, -1); return; }
    if (bg != 0) { DrawBgSpan(bg, alpha, shade, y0, y1, hofs, vofs, 0, 240, 0, -1); return; }
    {
        int shift = virtuappu_mode1_ws_msg_shift, my0 = virtuappu_mode1_ws_msg_y0, my1 = virtuappu_mode1_ws_msg_y1;
        int mx0 = virtuappu_mode1_ws_msg_x0, mx1 = virtuappu_mode1_ws_msg_x1;
        int ra = my0 > y0 ? my0 : y0, rb = my1 < y1 ? my1 : y1;   /* linhas da caixa nesta faixa */
        if (shift == 0 || ra >= rb) ra = rb = y1;
        for (int part = 0; part < 3; part++)
        {
            int ya = part == 0 ? y0 : part == 1 ? ra : rb, yb = part == 0 ? ra : part == 1 ? rb : y1;
            if (ya >= yb) continue;
            if (part == 1)
            {
                /* linhas da caixa: o que nao e a caixa fica nativo (sem ancora); a caixa e desenhada deslocada */
                DrawBgSpan(bg, alpha, shade, ya, yb, hofs, vofs, 0, mx0, 0, -1);
                int b0 = mx1, b1 = mx0 + shift < 240 ? mx0 + shift : 240;   /* nativo depois da caixa, ate onde a caixa deslocada cobre */
                DrawBgSpan(bg, alpha, shade, ya, yb, hofs, vofs, b0, b1, 0, -1);
                if (mx1 + shift < 240) DrawBgSpan(bg, alpha, shade, ya, yb, hofs, vofs, mx1 + shift, 240, 0, -1);
                DrawBgSpan(bg, alpha, shade, ya, yb, hofs, vofs, mx0, mx1, shift, -1);
            }
            else if (virtuappu_mode1_ws_hud_right_anchor)
            {
                DrawBgSpan(bg, alpha, shade, ya, yb, hofs, vofs, 0, 176, 0, -1);
                DrawBgSpan(bg, alpha, shade, ya, yb, hofs, vofs, 176, 240, sV - 240, -1);
            }
            else DrawBgSpan(bg, alpha, shade, ya, yb, hofs, vofs, 0, 240, 0, -1);
        }
    }
}

/* um trecho de linhas [y0,y1) com a matriz/referencia dadas (referencia = ponto da linha y0, ponto fixo 8.8) */
static void DrawBgAffineCell(int bg, int alpha, int shade, int y0, int y1, float pa, float pb, float pc, float pd, float X, float Y, float uo, float vo)
{
    BgLayerCache *L = &gBgLayer[bg];
    int clut = CLUT_BG8; float W = (float)L->wPx, H = (float)L->hPx;
    float px[10] = { 0, 240, 240, 0 }, py[10] = { (float)y0, (float)y0, (float)y1, (float)y1 };
    int n = 4;
    /* Sutherland-Hodgman contra 0<=u<=W e 0<=v<=H (u e v sao lineares em x,y) */
    for (int k = 0; k < 4 && n; k++)
    {
        float ox2[10], oy2[10]; int m = 0;
        for (int i = 0; i < n; i++)
        {
            int j = (i + 1) % n;
            float fi, fj;
            #define UF(x, y) (X + pa * ((x) - 0.5f) + pb * ((y) - (float)y0 - 0.5f) + 0.5f)
            #define VF(x, y) (Y + pc * ((x) - 0.5f) + pd * ((y) - (float)y0 - 0.5f) + 0.5f)
            switch (k)
            {
                case 0: fi = UF(px[i], py[i]) - uo; fj = UF(px[j], py[j]) - uo; break;
                case 1: fi = uo + W - UF(px[i], py[i]); fj = uo + W - UF(px[j], py[j]); break;
                case 2: fi = VF(px[i], py[i]) - vo; fj = VF(px[j], py[j]) - vo; break;
                default: fi = vo + H - VF(px[i], py[i]); fj = vo + H - VF(px[j], py[j]); break;
            }
            if (fi >= 0 && m < 9) { ox2[m] = px[i]; oy2[m] = py[i]; m++; }
            if ((fi >= 0) != (fj >= 0) && m < 9)
            {
                float t = fi / (fi - fj);
                ox2[m] = px[i] + (px[j] - px[i]) * t; oy2[m] = py[i] + (py[j] - py[i]) * t; m++;
            }
        }
        for (int i = 0; i < m; i++) { px[i] = ox2[i]; py[i] = oy2[i]; }
        n = m;
    }
    if (n < 3) return;
    for (int i = 1; i + 1 < n; i++)
    {
        float xs[4] = { px[0], px[i], px[i + 1], px[i + 1] }, ys[4] = { py[0], py[i], py[i + 1], py[i + 1] }, us[4], vs[4];
        for (int k = 0; k < 4; k++)
        {
            us[k] = UF(xs[k], ys[k]) - uo; vs[k] = VF(xs[k], ys[k]) - vo;
            if (us[k] < 0) us[k] = 0; if (us[k] > W) us[k] = W; if (vs[k] < 0) vs[k] = 0; if (vs[k] > H) vs[k] = H;
        }
        QA(bg, clut, xs, ys, us, vs, alpha, shade);
    }
    #undef UF
    #undef VF
}

static int sAffWrap;   /* bit 13 do BGxCNT: o mapa afim se repete em vez de ficar transparente fora dele */

static void DrawBgAffineRange(int bg, int alpha, int shade, int y0, int y1, float pa, float pb, float pc, float pd, float X, float Y)
{
    if (!sAffWrap) { DrawBgAffineCell(bg, alpha, shade, y0, y1, pa, pb, pc, pd, X, Y, 0, 0); return; }
    /* wraparound: copias do mapa lado a lado cobrindo a faixa de textura que a tela enxerga */
    float W = (float)gBgLayer[bg].wPx, H = (float)gBgLayer[bg].hPx, umin = 1e30f, umax = -1e30f, vmin = 1e30f, vmax = -1e30f;
    for (int k = 0; k < 4; k++)
    {
        float x = (k & 1) ? 240.0f : 0.0f, y = (k & 2) ? (float)y1 : (float)y0;
        float u = X + pa * (x - 0.5f) + pb * (y - (float)y0 - 0.5f) + 0.5f, v = Y + pc * (x - 0.5f) + pd * (y - (float)y0 - 0.5f) + 0.5f;
        if (u < umin) umin = u; if (u > umax) umax = u; if (v < vmin) vmin = v; if (v > vmax) vmax = v;
    }
    int i0 = (int)__builtin_floorf(umin / W), i1 = (int)__builtin_floorf(umax / W), j0 = (int)__builtin_floorf(vmin / H), j1 = (int)__builtin_floorf(vmax / H);
    if (i1 - i0 > 7) i1 = i0 + 7;
    if (j1 - j0 > 7) j1 = j0 + 7;
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++)
            DrawBgAffineCell(bg, alpha, shade, y0, y1, pa, pb, pc, pd, X, Y, i * W, j * H);
}

static void DrawBgAffine(int bg, int alpha, int shade)
{
    int ro = 0x20 + (bg - 2) * 0x10, hb = HB_AFF + (bg - 2) * 8, any = 0;
    sAffWrap = (Io16(0x08 + bg * 2) >> 13) & 1;
    for (int k = 0; k < 8; k++) any |= sHbHit[hb + k];
    int32_t rx = (int32_t)(*(uint32_t *)(gGbaIo + ro + 8) << 4) >> 4, ry = (int32_t)(*(uint32_t *)(gGbaIo + ro + 12) << 4) >> 4;
    if (!any)
    {
        DrawBgAffineRange(bg, alpha, shade, 0, 160, (int16_t)Io16(ro) / 256.0f, (int16_t)Io16(ro + 2) / 256.0f, (int16_t)Io16(ro + 4) / 256.0f,
                          (int16_t)Io16(ro + 6) / 256.0f, rx / 256.0f, ry / 256.0f);
        return;
    }
    /* matriz / referencia reescritas por HDMA a cada scanline (barril rolante, ondulacoes): um trecho de 1 linha por scanline.
     * Sem escrita no X/Y o hardware soma PB/PD a cada linha; com escrita vale o valor escrito. */
    float X = rx / 256.0f, Y = ry / 256.0f;
    for (int y = 0; y < 160; y++)
    {
        const uint16_t *r = &sLn[y][hb];
        float pa = (int16_t)r[0] / 256.0f, pb = (int16_t)r[1] / 256.0f, pc = (int16_t)r[2] / 256.0f, pd = (int16_t)r[3] / 256.0f;
        if (sHbHit[hb + 4] || sHbHit[hb + 5]) X = ((int32_t)(((uint32_t)r[4] | ((uint32_t)r[5] << 16)) << 4) >> 4) / 256.0f;
        if (sHbHit[hb + 6] || sHbHit[hb + 7]) Y = ((int32_t)(((uint32_t)r[6] | ((uint32_t)r[7] << 16)) << 4) >> 4) / 256.0f;
        if (y >= sBy0 && y < sBy1) DrawBgAffineRange(bg, alpha, shade, y, y + 1, pa, pb, pc, pd, X, Y);
        if (!(sHbHit[hb + 4] || sHbHit[hb + 5])) X += pb;
        if (!(sHbHit[hb + 6] || sHbHit[hb + 7])) Y += pd;
    }
}

/* mosaico de BG (MOSAIC 0x4C: H-1 nos bits 0-3, V-1 nos 4-7; liga por camada no bit 6 do BGxCNT): cada bloco mh x mv repete o pixel do
 * canto superior esquerdo. Um quad por bloco, amostrando 1 texel da camada. */
static void DrawBgMosaic(int bg, int alpha, int shade, int mh, int mv)
{
    BgLayerCache *L = &gBgLayer[bg];
    int W = L->wPx, H = L->hPx, clut = L->is8bpp ? CLUT_BG8 : CLUT_BG4;
    for (int y = 0; y < 160; y += mv)
    {
        if (y + mv <= sBy0 || y >= sBy1) continue;
        int hofs = RegAt(bg * 2, y) & (W - 1), vofs = RegAt(bg * 2 + 1, y) & (H - 1);
        int sy = (vofs + y) & (H - 1), h = 160 - y < mv ? 160 - y : mv;
        for (int x = 0; x < 240; x += mh)
        {
            int sx = (hofs + x) & (W - 1), w = 240 - x < mh ? 240 - x : mh;
            if (L->empty[(sy >> 3) * 64 + (sx >> 3)]) continue;   /* tile 100% transparente */
            Q(bg, bg, clut, x, y, w, h, sx, sy, sx + 1, sy + 1, alpha, shade);
        }
    }
}

/* scroll por linha: o jogo (haze/agua/calor) programa um DMA de HBlank que reescreve BGxHOFS/VOFS a cada scanline */
static void DrawBg(int bg, int alpha, int shade)
{
    if (gBgLayer[bg].affine) { if (WinAnyLayer(bg)) DrawBgAffine(bg, alpha, shade); return; }
    {
        uint16_t mz = Io16(0x4C);
        int mh = (mz & 15) + 1, mv = ((mz >> 4) & 15) + 1;
        int mosOn = (Io16(0x08 + bg * 2) & 0x40) != 0;
#ifdef TESTMOS
        mh = mv = TESTMOS; mosOn = bg >= 1;
#endif
        /* tamanho 2 (o menor que o jogo usa) = 9600 quads por camada: cabe na fila do GS */
        if (mosOn && (mh > 1 || mv > 1) && (240 / mh) * (160 / mv) <= 10000) { DrawBgMosaic(bg, alpha, shade, mh, mv); return; }
    }
    uintptr_t ah = (uintptr_t)gGbaIo + 0x10 + bg * 4, av = ah + 2;
    uint16_t h0, v0, h, v;
    int y0 = 0, perLine = 0;
    h0 = RegAt(bg * 2, 0); v0 = RegAt(bg * 2 + 1, 0);
    int hs = PlatformHblankValue(ah, 0, &h), vs = PlatformHblankValue(av, 0, &v);
    int hl = sHbOn;
    if (!hs && !vs && !hl) { DrawBgStrip(bg, alpha, shade, 0, 160, h0, v0); return; }
    (void)perLine;
    uint16_t ch = hs ? h : h0, cv = vs ? v : v0;
    for (int y = 1; y <= 160; y++)
    {
        uint16_t nh = h0, nv = v0;
        if (y < 160) { nh = RegAt(bg * 2, y); nv = RegAt(bg * 2 + 1, y); if (hs) PlatformHblankValue(ah, y, &nh); if (vs) PlatformHblankValue(av, y, &nv); }
        if (y == 160 || nh != ch || nv != cv)
        {
            DrawBgStrip(bg, alpha, shade, y0, y, ch, cv);
            y0 = y; ch = nh; cv = nv;
        }
    }
}

/* uma linha de tiles contiguos no atlas (quebra ao cruzar a borda da linha do atlas) */
static void ObjRow(int is8, int idx, int wT, int hf, int vf, float x, float y, int clut, int alpha, int shade)
{
    int perRow = is8 ? 16 : 32, mask = is8 ? 0x1FF : 0x3FF, s = 0;
    while (s < wT)
    {
        idx &= mask;
        int col = idx % perRow, len = wT - s < perRow - col ? wT - s : perRow - col;
        float u0 = col * 8, v0 = (idx / perRow) * 8, u1 = u0 + len * 8, v1 = v0 + 8;
        float sx = hf ? x + (wT - s - len) * 8 : x + s * 8;
        /* espelhado: o UV comeca no fim exclusivo do tile; o GS le exatamente nessa borda no 1o pixel e pega o tile vizinho do
         * atlas (coluna/linha solta na borda do sprite). 1/16 = a precisao do UV do GS. */
        if (hf) { float t = u0; u0 = u1 - 0.0625f; u1 = t - 0.0625f; }
        if (vf) { float t = v0; v0 = v1 - 0.0625f; v1 = t - 0.0625f; }
        Q(4, is8 ? TEX_OBJ8 : TEX_OBJ4, clut, sx, y, len * 8, 8, u0, v0, u1, v1, alpha, shade);
        idx += len; s += len;
    }
}

static void DrawObjs(int prio, int oneD)
{
    const int endBand = sBy1;
    const uint16_t *oam = (const uint16_t *)gGbaOam;
    for (int i = 127; i >= 0; i--)
    {
        uint16_t a0 = oam[i * 4], a1 = oam[i * 4 + 1], a2 = oam[i * 4 + 2];
        if (((a2 >> 10) & 3) != prio) continue;
        sBy1 = endBand;
#ifdef PORT_MZM
        if (virtuappu_mode1_obj_clip_enable && virtuappu_mode1_obj_clip_mark[i] && virtuappu_mode1_obj_clip_y < sBy1)   /* afundando no pantano (so MZM): corta a partir de clip_y */
        {
            sBy1 = virtuappu_mode1_obj_clip_y;
            if (sBy1 <= sBy0) { sBy1 = endBand; continue; }
        }
#endif
        int aff = (a0 >> 8) & 1, dbl = (a0 >> 9) & 1, mode = (a0 >> 10) & 3;
        if (!aff && dbl) continue;       /* desligado */
        if (mode == 2) continue;         /* janela de OBJ: nao desenha, vira mascara (BuildObjMask) */
        int shape = a0 >> 14, sz = a1 >> 14;
        if (shape == 3) continue;
        int wT = kW[shape][sz] >> 3, hT = kH[shape][sz] >> 3, is8 = (a0 >> 13) & 1;
        int oy = a0 & 0xFF, ox = a1 & 0x1FF;
        if (ox >= 384) ox -= 512;    /* 9 bits com sinal; com o 16:9 as pecas em x=256..383 estao a direita da tela (nao sao negativas) */
        if (oy >= 160) oy -= 256;
        /* 16:9 nativo: o HUD vai para os cantos da tela larga (esquerda: energia/misseis; direita: minimapa) */
        if (PORT_MZM_HUD && i < gPortHudOamCount && sWs) ox += ox < 120 ? -sWs : sWs;
        int bw = wT * 8 << (aff & dbl), bh = hT * 8 << (aff & dbl);
        int wsPad = sWs;
        if (ox >= sV + wsPad || oy >= 160 || ox + bw <= -wsPad || oy + bh <= 0) continue;

        int alpha0 = 128, shade0 = 128, bl = 0, fup = 0;
        int under = sTopOpq ? (sSecond & sTopOpq) : (sSecond & sDrawn);   /* hardware: so mistura se o pixel logo abaixo e segundo alvo */
        if (mode == 1 && under) { alpha0 = sEva * 8; bl = 1; }
        else if (sEffect == 1 && (sFirst & 0x10) && under) { alpha0 = sEva * 8; bl = 1; }
        if (!bl && sEffect == 3 && (sFirst & 0x10) && !sFullFade) shade0 = 128 - sEvy * 8;
        if (!bl && sEffect == 2 && (sFirst & 0x10) && !sFullFade) fup = sEvy;
        if (!alpha0) continue;
        int base = a2 & 0x3FF, bank = a2 >> 12;
        int clut = is8 ? CLUT_OBJ8 : CLUT_OBJ4(bank);
        const int passes = (bl && sTwo) ? 2 : 1, sc0 = sScratch;
        for (int pass = 0; pass < passes; pass++)
        {
        int alpha = alpha0, shade = shade0;
        sScratch = sc0;
        if (passes == 2) { if (pass == 0) { alpha = (16 - sEvb) * 8; shade = 0; BeBlendAdd(0); } else BeBlendAdd(1); }
        else BeBlendAdd(bl && sAdd);
        BeSetLayerBrighten(fup);

        if (!aff)
        {
            int hf = (a1 >> 12) & 1, vf = (a1 >> 13) & 1;
            /* bilinear: cada linha de 8 px e um quad com o clamp da propria linha, entao a emenda entre linhas nao mistura os
             * texels vizinhos (listra visivel na Samus). Sprites de 2+ linhas de tiles vao numa textura continua e saem em 1 quad. */
            if (hT > 1 && BeFilterLinear() && BeScratchOk() && sScratch < MAX_SCRATCH)
            {
                static uint8_t sbuf[64 * 64];
                int wPx = wT * 8, hPx = hT * 8;
                GfxAssembleObj(is8, oneD, base, wT, hT, sbuf);
                BeScratch(sScratch, is8, wPx, hPx, sbuf);
                float u0 = 0, u1 = (float)wPx, v0 = 0, v1 = (float)hPx;
                if (hf) { u0 = wPx - 0.0625f; u1 = -0.0625f; }   /* mesmo truque dos tiles espelhados (ObjRow) */
                if (vf) { v0 = hPx - 0.0625f; v1 = -0.0625f; }
                Q(4, TEX_SCRATCH0 + sScratch, clut, ox, oy, wPx, hPx, u0, v0, u1, v1, alpha, shade);
                sScratch++;
                continue;   /* proxima passada (nao 'break': a 2a passada soma a cor do sprite) */
            }
            for (int ty = 0; ty < hT; ty++)
            {
                int sy = vf ? hT - 1 - ty : ty;
                int unit = oneD ? base + sy * wT * (is8 ? 2 : 1) : base + sy * 32;
                ObjRow(is8, is8 ? unit >> 1 : unit, wT, hf, vf, ox, oy + ty * 8, clut, alpha, shade);
            }
            continue;   /* proxima passada */
        }

        /* afim: monta o sprite numa textura propria e desenha um quad transformado */
        if (sScratch >= MAX_SCRATCH || !WinAnyLayer(4)) break;
        static uint8_t buf[64 * 64];
        int g = (a1 >> 9) & 31;
        float pa = (int16_t)oam[g * 16 + 3] / 256.0f, pb = (int16_t)oam[g * 16 + 7] / 256.0f;
        float pc = (int16_t)oam[g * 16 + 11] / 256.0f, pd = (int16_t)oam[g * 16 + 15] / 256.0f;
        float det = pa * pd - pb * pc;
        if (det > -1e-6f && det < 1e-6f) break;
        float ia = pd / det, ib = -pb / det, ic = -pc / det, id = pa / det; /* inversa de M */
        int wPx = wT * 8, hPx = hT * 8;
        GfxAssembleObj(is8, oneD, base, wT, hT, buf);
        BeScratch(sScratch, is8, wPx, hPx, buf);
        float cx = ox + bw * 0.5f, cy = oy + bh * 0.5f;
        float tu[4] = {0, (float)wPx, 0, (float)wPx}, tv[4] = {0, 0, (float)hPx, (float)hPx};
        float sx[4], sy[4];
        for (int k = 0; k < 4; k++)
        {
            float dx = tu[k] - wPx * 0.5f, dy = tv[k] - hPx * 0.5f;
            sx[k] = cx + ia * dx + ib * dy;
            sy[k] = cy + ic * dx + id * dy;
        }
        QA(TEX_SCRATCH0 + sScratch, clut, sx, sy, tu, tv, alpha, shade);
        sScratch++;
        }   /* passadas */
    }
    sBy1 = endBand;
    BeSetLayerBrighten(0);
    BeBlendAdd(0);
}

int PlatformHblankValue(uintptr_t addr, int y, uint16_t *out) { return port_hdma_value_at((const void *)addr, y, out); }

/* A camada nao tem nenhum tile transparente na janela visivel (ex.: degrade de cor solida do barril, BG1)? Hardware: so o pixel do TOPO
 * se mistura com o de baixo; o pintor mistura cada camada com o que ja foi pintado. Se uma camada pintada depois cobre tudo, as de baixo
 * devem ficar cruas (sao o "segundo alvo" da camada de cima), senao aparecem sprites/fundo atras delas (retangulos no barril). */
static int BgFullyOpaque(int bg)
{
    BgLayerCache *L = &gBgLayer[bg];
    if (!L->enabled || L->affine || L->wPx < 256 || L->hPx < 160) return 0;
    int hofs = RegAt(bg * 2, sBy0) & (L->wPx - 1), vofs = RegAt(bg * 2 + 1, sBy0) & (L->hPx - 1);
    int tx0 = hofs >> 3, ty0 = vofs >> 3, wT = L->wPx >> 3, hT = L->hPx >> 3;
#ifdef TEST_DBG
    { static int c[4]; if ((c[bg]++ % 300) == 0) { int ne = 0; for (int ty = 0; ty <= 20; ty++) for (int tx = 0; tx <= 30; tx++) ne += L->empty[((ty0 + ty) & (hT - 1)) * 64 + ((tx0 + tx) & (wT - 1))]; printf("OPQ bg%d h=%d v=%d w=%d h=%d empty=%d\n", bg, hofs, vofs, L->wPx, L->hPx, ne); } }
#endif
    int nty = 20 + ((vofs & 7) != 0), ntx = 30 + ((hofs & 7) != 0);
    for (int ty = 0; ty < nty; ty++)
        for (int tx = 0; tx < ntx; tx++)
            if (L->empty[((ty0 + ty) & (hT - 1)) * 64 + ((tx0 + tx) & (wT - 1))]) return 0;
    return 1;
}

void GbaRenderFrame(void)
{
    uint32_t t0 = BeCycles();
    GfxCacheUpdate();
    BeProfileMark(0, BeCycles() - t0);
    uint16_t dispcnt = Io16(0);
#ifdef TEST_OAMSKIP
    { uint16_t *o = (uint16_t *)gGbaOam; for (int i = TEST_OAMSKIP_LO; i < TEST_OAMSKIP_HI; i++) o[i*4] = (o[i*4] & ~0x300) | 0x200; }
#endif
#ifdef TEST_NOOBJBLD
    *(uint16_t *)(gGbaIo + 0x50) &= ~0x10;
#endif
#ifdef TEST_HIDE
    dispcnt &= ~(((TEST_HIDE & 7) << 8) | ((TEST_HIDE & 8) << 9));
#endif
#ifdef TEST_DBG
    { static int fc; if ((fc++ % 240) == 0) { { extern struct mallinfo mallinfo(void); struct mallinfo mi = mallinfo(); printf("MEM arena=%d used=%d free=%d\n", mi.arena, mi.uordblks, mi.fordblks); }

        extern int port_hdma_has_active_channels(void);
        printf("DBG disp=%04X bg2cnt=%04X bg1cnt=%04X bg0cnt=%04X bld=%04X/%04X/%04X aff=%04X %04X %04X %04X X=%08X Y=%08X hdma=%d en2=%d aff2=%d w=%d empty=%d/%d pal0=%04X pal1=%04X pal5=%04X\n",
            Io16(0), Io16(0x0C), Io16(0x0A), Io16(0x08), Io16(0x50), Io16(0x52), Io16(0x54), Io16(0x20), Io16(0x22), Io16(0x24), Io16(0x26),
            *(uint32_t*)(gGbaIo+0x28), *(uint32_t*)(gGbaIo+0x2C), port_hdma_has_active_channels(), gBgLayer[2].enabled, gBgLayer[2].affine, gBgLayer[2].wPx, 0, 0,
            ((uint16_t*)gGbaPalram)[0], ((uint16_t*)gGbaPalram)[1], ((uint16_t*)gGbaPalram)[5]);
        { const uint16_t *m = (const uint16_t *)(gVram + 0x1E * 0x800); int nzm = 0, cnt[8] = {0}, tz = 0;
          for (int i = 0; i < 2048; i++) { if (m[i]) nzm++; int t = m[i] & 0x3FF; const uint8_t *d = gVram + 0x4000 + t * 64; int nz = 0; for (int k = 0; k < 64; k++) nz += d[k] != 0; if (!nz) tz++; }
          printf("BG1MAP nonzero=%d emptytiles=%d first=%04X %04X %04X %04X m100=%04X %04X cb1tile5nz=%d\n", nzm, tz, m[0], m[1], m[2], m[3], m[100], m[101], gVram[0x4000 + 5 * 64]);
          for (int t = 0; t < 8; t++) { printf("T%d:", t); for (int k = 0; k < 8; k++) printf(" %02X", gVram[0x4000 + t * 64 + k]); printf("\n"); }
          for (int r = 0; r < 20; r++) { printf("RW%02d:", r); for (int k = 0; k < 4; k++) printf(" %03X", m[r * 32 + k]); int t = m[r * 32 + 2] & 0x3FF; printf(" tile%X d0=%02X d63=%02X\n", t, gVram[0x4000 + t * 64], gVram[0x4000 + t * 64 + 63]); }
          printf("MAPROW"); for (int k = 0; k < 40; k++) printf(" %X", m[k * 1 + 32 * 0] & 0xF); printf("\n"); for (int r = 0; r < 20; r++) { printf("R%02d", r); for (int k = 0; k < 32; k++) printf("%c", m[r * 32 + k] ? '0' + (m[r * 32 + k] & 7) : '.'); printf("\n"); } }
        for (int b = 0; b < 16; b++) { const uint16_t *pp = (const uint16_t *)gObjPltt + b * 16; printf("OBJPAL%d %04X %04X %04X %04X %04X %04X %04X %04X\n", b, pp[0], pp[1], pp[2], pp[3], pp[4], pp[5], pp[6], pp[7]); }
        for (int b = 0; b < 16; b++) { const uint16_t *pp = (const uint16_t *)gBgPltt + b * 16; printf("BGPAL%d %04X %04X %04X %04X %04X %04X %04X %04X\n", b, pp[0], pp[1], pp[2], pp[3], pp[4], pp[5], pp[6], pp[7]); }
        { const uint16_t *o = (const uint16_t *)gGbaOam;
          for (int i = 0; i < 128; i++) { uint16_t a0 = o[i*4], a1 = o[i*4+1], a2 = o[i*4+2];
            if ((a0 & 0x300) == 0x200) continue;
            int tile = a2 & 0x3FF; const uint8_t *t = gVram + 0x10000 + tile * 32; int nz = 0; for (int k = 0; k < 32; k++) nz += t[k] != 0;
            printf("OAM%d a0=%04X a1=%04X a2=%04X nz=%d pb=%d\n", i, a0, a1, a2, nz, a2 >> 12); } }
    } }
#endif
    {
        /* 16:9 nativo automatico: o jogo decide a largura (284 em gameplay de sala; 240 em menus, transicoes e cenas fixas) */
        Port_Widescreen_SetWindowPixels(BeWideCapable() ? 16 : 4, BeWideCapable() ? 9 : 3);
        int wv = BeWideCapable() ? Port_Widescreen_EffectiveViewWidth() : 240;
        if (wv > 240 && !Port_Widescreen_ShadowsLive()) wv = 240;   /* telas que trocam os BGs do mapa (pausa, livro...): 4:3 */
        sV = wv; sWs = 0; gRenderWsOn = wv > 240;
        BeSetViewWidth(sV);
    }
    HbSim();
    BeBeginFrame((dispcnt & 0x80) ? 0x7FFF : (gBgPltt[0] & 0x7FFF));
    {   /* gradiente de fundo: o DMA de HBlank reescreve a cor 0 da paleta (backdrop) em cada linha */
        uint16_t c;
        if (PlatformHblankValue((uintptr_t)gGbaPalram, 0, &c))
        {
            int y0 = 0; uint16_t cur = c;
            for (int y = 1; y <= 160; y++)
            {
                uint16_t n = cur;
                if (y < 160) PlatformHblankValue((uintptr_t)gGbaPalram, y, &n);
                if (y == 160 || n != cur) { BeBackdropRows(y0, y, cur); y0 = y; cur = n; }
            }
        }
    }
    uint32_t t1 = BeCycles();
    BeSync();
    BeProfileMark(1, BeCycles() - t1);
    uint32_t t2 = BeCycles();

    if (!(dispcnt & 0x80))
    {
        BuildWindows(dispcnt);
        /* faixas de linhas com a mesma mistura/fade (BLDCNT/BLDALPHA/BLDY): o HBlank pode mudar isso no meio da tela */
        int bandY[161], nb = 0;
        bandY[nb++] = 0;
        if (sHbOn)
            for (int y = 1; y < 160; y++)
                if (((sLn[y][HB_CNT] ^ sLn[y - 1][HB_CNT]) | (sLn[y][HB_CNT + 1] ^ sLn[y - 1][HB_CNT + 1]) | (sLn[y][HB_CNT + 2] ^ sLn[y - 1][HB_CNT + 2]) |
                     (sLn[y][HB_CNT + 3] ^ sLn[y - 1][HB_CNT + 3])) & 3 || sLn[y][HB_BLD] != sLn[y - 1][HB_BLD] || sLn[y][HB_BLA] != sLn[y - 1][HB_BLA] || sLn[y][HB_BLY] != sLn[y - 1][HB_BLY]) bandY[nb++] = y;
        bandY[nb] = 160;
        for (int bi = 0; bi < nb; bi++)
        {
        sBy0 = bandY[bi]; sBy1 = bandY[bi + 1];
        uint16_t bld = RegAt(HB_BLD, sBy0), ba = RegAt(HB_BLA, sBy0), by = RegAt(HB_BLY, sBy0);
#ifdef TESTFX
        if (TESTFX == 1) { bld = 0x1F00 | (1 << 6) | 0x10 | 0x0F; ba = 8 | (16 << 8); }   /* aditivo: BGs+OBJ sobre o que esta atras */
        if (TESTFX == 2) { bld = (2 << 6) | 0x1F; by = 10; }                      /* clarear camadas */
        if (TESTFX == 4) { bld = 0x1F00 | (1 << 6) | 0x1F; ba = 6 | (5 << 8); }   /* EVA+EVB != 16: duas passadas */
        if (TESTFX == 3) { bld = 0x1F00 | (1 << 6) | 0x1F; ba = 8 | (8 << 8); }   /* normal 50% */
#endif
        sEffect = (bld >> 6) & 3; sFirst = bld & 0x3F; sSecond = (bld >> 8) & 0x3F;
        sEva = (ba & 31) > 16 ? 16 : (ba & 31); sEvy = (by & 31) > 16 ? 16 : (by & 31);
        sEvb = (ba >> 8 & 31) > 16 ? 16 : (ba >> 8 & 31);
        sAdd = sEvb == 16 && sEva + sEvb != 16;
        sTwo = sEvb != 16 && sEva + sEvb != 16;   /* EVA e EVB independentes (soma != 16): 2 passadas, escurece o fundo por EVB e soma o sprite por EVA */
        sFullFade = sEffect >= 2 && sFirst == 0x3F;
        sDrawn = 0x20; sScratch = 0; sTopOpq = 0;

        for (int prio = 3; prio >= 0; prio--)
        {
            for (int bg = 3; bg >= 0; bg--)
            {
                if (!gBgLayer[bg].enabled || (RegAt(HB_CNT + bg, sBy0) & 3) != prio) continue;
                int alpha = 128, shade = 128, bit = 1 << bg, bl = 0, fup = 0;
                if (sEffect == 1 && (sFirst & bit) && (sTopOpq ? (sSecond & sTopOpq) : (sSecond & sDrawn)))
                {
                    int cov = 0;   /* alguma camada pintada depois cobre esta por inteiro? entao ela e so segundo alvo: crua */
                    for (int p2 = prio; p2 >= 0 && !cov; p2--)
                        for (int b2 = (p2 == prio ? bg - 1 : 3); b2 >= 0 && !cov; b2--)
                            if ((RegAt(HB_CNT + b2, sBy0) & 3) == p2 && BgFullyOpaque(b2)) cov = 1;
                    if (!cov) { alpha = sEva * 8; bl = 1; }
                }
                if (sEffect == 3 && (sFirst & bit) && !sFullFade) shade = 128 - sEvy * 8;
                if (sEffect == 2 && (sFirst & bit) && !sFullFade) fup = sEvy;   /* clarear exato: paletas clareadas (BeSetLayerBrighten) */
                if (alpha)
                {
                    if (bl && sTwo)
                    {
                        BeBlendAdd(0); DrawBg(bg, (16 - sEvb) * 8, 0);   /* fundo * EVB (a camada em preto) */
                        BeBlendAdd(1); DrawBg(bg, alpha, shade);          /* + camada * EVA */
                    }
                    else { BeSetLayerBrighten(fup); BeBlendAdd(bl && sAdd); DrawBg(bg, alpha, shade); BeSetLayerBrighten(0); }
                    BeBlendAdd(0);
                }
                sDrawn |= bit;
                if (BgFullyOpaque(bg)) sTopOpq = bit;
            }
            if (dispcnt & 0x1000) { DrawObjs(prio, (dispcnt >> 6) & 1); sDrawn |= 0x10; }
        }
        if (sFullFade && sEvy)
        {
            int pad = sWs;
            if (!sWinOn)
            {
                if (sBy0 == 0 && sBy1 == 160) BeOverlay(sEffect == 2, sEvy * 8);
                else BeOverlayRect(0, sBy0, sV, sBy1 - sBy0, sEffect == 2, sEvy * 8);
            }
            else
                for (int i = 0; i < sNCell; i++)
                    if (sCell[i].mask & 0x20)
                    {
                        int x0 = sCell[i].x0 < 0 ? 0 : sCell[i].x0, x1 = sCell[i].x1 > sV ? sV : sCell[i].x1;
                        int y0 = sCell[i].y0 < sBy0 ? sBy0 : sCell[i].y0, y1 = sCell[i].y1 > sBy1 ? sBy1 : sCell[i].y1;
                        if (y1 > y0) BeOverlayRect(x0, y0, x1 - x0, y1 - y0, sEffect == 2, sEvy * 8);
                    }
        }
        }
        sBy0 = 0; sBy1 = 160;
    }
    BeProfileMark(2, BeCycles() - t2);
    BeEndFrame();
}
