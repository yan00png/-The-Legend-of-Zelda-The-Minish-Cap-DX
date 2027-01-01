/* Port menu for the PS2 build (Start+Select): Resume / Video / Audio / Controls / Debug.
 * Ported from the Metroid: Zero Mission PS2 menu, restyled after the Minish Cap (parchment panel, green banner,
 * heart cursor). Drawn as GS rectangles over the frozen picture (virtual 320x224 screen, own 5x7 font). */
#include <stdint.h>
#include <stdio.h>
#include <ctype.h>
#include <string.h>
#include <libpad.h>
#include "port_ps2.h"
#include "ps2_audio.h"
#include "ps2_menu.h"

static const char *const sGlyph[][7] = {
    /* 0-9 */
    {".###.", "#...#", "#..##", "#.#.#", "##..#", "#...#", ".###."},
    {"..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."},
    {".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"},
    {"####.", "....#", "....#", ".###.", "....#", "....#", "####."},
    {"...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#."},
    {"#####", "#....", "####.", "....#", "....#", "#...#", ".###."},
    {".###.", "#....", "#....", "####.", "#...#", "#...#", ".###."},
    {"#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..."},
    {".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."},
    {".###.", "#...#", "#...#", ".####", "....#", "....#", ".###."},
    /* A-Z */
    {".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"},
    {"####.", "#...#", "#...#", "####.", "#...#", "#...#", "####."},
    {".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."},
    {"####.", "#...#", "#...#", "#...#", "#...#", "#...#", "####."},
    {"#####", "#....", "#....", "####.", "#....", "#....", "#####"},
    {"#####", "#....", "#....", "####.", "#....", "#....", "#...."},
    {".###.", "#...#", "#....", "#.###", "#...#", "#...#", ".###."},
    {"#...#", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"},
    {"#####", "..#..", "..#..", "..#..", "..#..", "..#..", "#####"},
    {"..###", "...#.", "...#.", "...#.", "...#.", "#..#.", ".##.."},
    {"#...#", "#..#.", "#.#..", "##...", "#.#..", "#..#.", "#...#"},
    {"#....", "#....", "#....", "#....", "#....", "#....", "#####"},
    {"#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#"},
    {"#...#", "##..#", "#.#.#", "#..##", "#...#", "#...#", "#...#"},
    {".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."},
    {"####.", "#...#", "#...#", "####.", "#....", "#....", "#...."},
    {".###.", "#...#", "#...#", "#...#", "#.#.#", "#..#.", ".##.#"},
    {"####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"},
    {".####", "#....", "#....", ".###.", "....#", "....#", "####."},
    {"#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."},
    {"#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."},
    {"#...#", "#...#", "#...#", "#...#", "#...#", ".#.#.", "..#.."},
    {"#...#", "#...#", "#...#", "#.#.#", "#.#.#", "##.##", "#...#"},
    {"#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#"},
    {"#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.."},
    {"#####", "....#", "...#.", "..#..", ".#...", "#....", "#####"},
    /* . + / : - < > */
    {".....", ".....", ".....", ".....", ".....", ".....", "..#.."},
    {".....", "..#..", "..#..", "#####", "..#..", "..#..", "....."},
    {"....#", "....#", "...#.", "..#..", ".#...", "#....", "#...."},
    {".....", "..#..", ".....", ".....", "..#..", ".....", "....."},
    {".....", ".....", ".....", "#####", ".....", ".....", "....."},
    {"...#.", "..#..", ".#...", "#....", ".#...", "..#..", "...#."},
    {".#...", "..#..", "...#.", "....#", "...#.", "..#..", ".#..."},
    /* _ , ( ) ! ? */
    {".....", ".....", ".....", ".....", ".....", ".....", "#####"},
    {".....", ".....", ".....", ".....", "..##.", "..#..", ".#..."},
    {"...#.", "..#..", ".#...", ".#...", ".#...", "..#..", "...#."},
    {".#...", "..#..", "...#.", "...#.", "...#.", "..#..", ".#..."},
    {"..#..", "..#..", "..#..", "..#..", "..#..", ".....", "..#.."},
    {".###.", "#...#", "....#", "..##.", "..#..", ".....", "..#.."},
    {"##..#", "##..#", "...#.", "..#..", ".#...", "#..##", "#..##"},   /* % */
};

static int GlyphIndex(char c)
{
    c = (char)toupper((unsigned char)c);
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return 10 + c - 'A';
    switch (c)
    {
        case '.': return 36; case '+': return 37; case '/': return 38; case ':': return 39;
        case '-': return 40; case '<': return 41; case '>': return 42;
        case '_': return 43; case ',': return 44; case '(': return 45; case ')': return 46;
        case '!': return 47; case '?': return 48; case '%': return 49;
    }
    return -1;
}


static void Rect(int x, int y, int w, int h, uint32_t rgb) { Port_PS2_UiRect(x, y, w, h, rgb, 128); }
static void RectA(int x, int y, int w, int h, uint32_t rgb, int a) { Port_PS2_UiRect(x, y, w, h, rgb, a); }
static int TextWidthH(const char *s, int sc2) { return (int)strlen(s) * 6 * sc2 / 2; }

/* sc2 = scale in halves: 2 = 1x, 3 = 1.5x, 4 = 2x */
static void TextH(int x, int y, int sc2, uint32_t rgb, const char *s)
{
    for (; *s; s++, x += 6 * sc2 / 2)
    {
        int g = GlyphIndex(*s);
        if (g < 0) continue;
        for (int r = 0; r < 7; r++)
        {
            const char *row = sGlyph[g][r];
            int y0 = y + r * sc2 / 2, h = (r + 1) * sc2 / 2 - r * sc2 / 2;
            for (int c = 0; c < 5;)
            {
                if (row[c] != '#') { c++; continue; }
                int e = c; while (e < 5 && row[e] == '#') e++;
                Rect(x + c * sc2 / 2, y0, e * sc2 / 2 - c * sc2 / 2, h, rgb);
                c = e;
            }
        }
    }
}
static void Text(int x, int y, uint32_t rgb, const char *s) { TextH(x, y, 2, rgb, s); }

/* ---- Minish Cap palette: parchment, brown ink, gold trim, green banner, red heart ---- */
#define C_BORDER  0x5A3A18
#define C_GOLD    0xE8B838
#define C_PARCH   0xE8D8A0
#define C_PARCH_D 0xD0BC80
#define C_INK     0x4A2E10
#define C_GREEN   0x2E7A3A
#define C_GREEN_L 0x58B040
#define C_SEL     0x68B840
#define C_SEL_HI  0xA8E070
#define C_DESC    0x2E1C0C
#define C_CREAM   0xFFF4D0
#define C_DIM     0xC8B078
#define C_RED     0xD83030

static void Frame(int x, int y, int w, int h)
{
    Rect(x - 3, y - 3, w + 6, h + 6, C_BORDER);
    Rect(x - 2, y - 2, w + 4, h + 4, C_GOLD);
    Rect(x - 1, y - 1, w + 2, h + 2, C_BORDER);
    Rect(x, y, w, h, C_PARCH);
    Rect(x, y + h - 2, w, 2, C_PARCH_D);                 /* soft shade at the bottom */
    const int k = 5;                                      /* gold corner studs */
    Rect(x + 2, y + 2, k, 2, C_GOLD); Rect(x + 2, y + 2, 2, k, C_GOLD);
    Rect(x + w - 2 - k, y + 2, k, 2, C_GOLD); Rect(x + w - 4, y + 2, 2, k, C_GOLD);
    Rect(x + 2, y + h - 4, k, 2, C_GOLD); Rect(x + 2, y + h - 2 - k, 2, k, C_GOLD);
    Rect(x + w - 2 - k, y + h - 4, k, 2, C_GOLD); Rect(x + w - 4, y + h - 2 - k, 2, k, C_GOLD);
}

static void Tab(int cx, int y, const char *t)
{
    int w = TextWidthH(t, 3) + 28, x = cx - w / 2;
    Rect(x - 2, y - 2, w + 4, 22, C_BORDER);
    Rect(x - 1, y - 1, w + 2, 20, C_GOLD);
    Rect(x, y, w, 18, C_GREEN);
    Rect(x, y, w, 8, C_GREEN_L);                          /* lighter upper half */
    Rect(x, y + 8, w, 1, C_GOLD);
    TextH(x + 15, y + 6, 3, C_DESC, t);                   /* shadow */
    TextH(x + 14, y + 5, 3, C_CREAM, t);
}

static void Heart(int x, int y, uint32_t col)
{
    static const char *const h[6] = { ".##.##.", "#######", "#######", ".#####.", "..###..", "...#..." };
    for (int r = 0; r < 6; r++)
        for (int c = 0; c < 7; c++)
            if (h[r][c] == '#') Rect(x + c, y + r, 1, 1, col);
    Rect(x + 1, y + 1, 1, 1, 0xFFB0B0);                   /* shine */
}

static void Bar(int x, int y, int w, int h, int sel)
{
    if (sel)
    {
        Rect(x - 1, y - 1, w + 2, h + 2, C_BORDER);
        Rect(x, y, w, h, C_SEL);
        Rect(x, y, w, h / 2, C_SEL_HI);
        Heart(x + 5, y + (h - 6) / 2, C_RED);
    }
    else
    {
        Rect(x, y + h - 1, w, 1, C_PARCH_D);              /* thin rule under each entry */
    }
}

static void DrawValue(int xr, int y, const char *v, int sel)
{
    if (v[0] == '<' && v[1] == ' ')
    {
        char in[16]; int n = (int)strlen(v) - 4; if (n < 0) n = 0; if (n > 15) n = 15;
        memcpy(in, v + 2, n); in[n] = 0;
        int x = xr - (n * 9 + 16);
        Text(x, y + 2, sel ? C_CREAM : C_BORDER, "<");
        TextH(x + 8, y, 3, sel ? C_CREAM : C_INK, in);
        Text(x + 8 + n * 9 + 2, y + 2, sel ? C_CREAM : C_BORDER, ">");
    }
    else TextH(xr - TextWidthH(v, 3), y, 3, sel ? C_CREAM : C_INK, v);
}

static void DescBar(int px, int y, int pw, const char *desc, const char *hint)
{
    Rect(px + 7, y - 1, pw - 14, 22, C_GOLD);
    Rect(px + 8, y, pw - 16, 20, C_DESC);
    Text(px + 12, y + 3, C_CREAM, desc);
    Text(px + 12, y + 11, C_DIM, hint);
}

/* ---- state ---- */
enum { PAGE_MAIN, PAGE_VIDEO, PAGE_AUDIO, PAGE_CONTROL, PAGE_DEBUG, PAGE_PERF };
static int sPage, sSel;
static int sVMode = 1, sAspect = 0, sAspect480 = 1, sSize = 2, sFx, sColor, sFps;   /* video: mode 0 160p, 1 480i, 2 480p, 3 1080i */
static int sConfirm, sPrevVMode = 1;                                                   /* countdown (frames) to keep a 480p/1080i mode */
static int sVol = 100, sMono;                    /* audio */
enum { V_MODE, V_ASPECT, V_SIZE, V_FX, V_COLOR, V_FPS, V_BACK };
static const char *const sModeName[4] = { "160P", "480I", "480P", "1080I" };
static const char *const sAspect480Name[2] = { "FILL", "3:2" };
static const char *const sAspectNameHd[3] = { "16:9", "4:3", "3:2" };
static const char *const sSizeName[3] = { "2.0X", "2.5X", "FIT" };
static const char *const sFxName[3] = { "OFF", "LCD", "SCANLINE" };
static const char *const sBtnName[4] = { "A", "B", "L", "R" };

extern void Port_PS2_Invalidate(void);
extern int Port_PS2_HudGet(void);
extern void Port_PS2_HudSet(int on);
extern void Port_PS2_PerfUs(unsigned *frameUs, unsigned *logicUs, unsigned *ppuUs, unsigned *presentUs);

static int VideoRows(int *ids)
{
    int n = 0;
    ids[n++] = V_MODE;
    if (sVMode >= 1) ids[n++] = V_ASPECT;
    if (sVMode == 1 && sAspect480 == 1) ids[n++] = V_SIZE;
    if (sVMode >= 1) ids[n++] = V_FX;
    ids[n++] = V_COLOR; ids[n++] = V_FPS; ids[n++] = V_BACK;
    return n;
}

static void ApplyVideo(void) { Port_PS2_ApplyVideo(sVMode, sVMode == 1 ? sAspect480 : sAspect, sSize, sVMode >= 1 ? sFx : 0, sColor); }
static void ApplyAudio(void) { Port_PS2_AudioSetVolume(sVol); Port_PS2_AudioSetMono(sMono); }

static const char *Desc(int sel, char *buf, int bn)
{
    if (sPage == PAGE_MAIN)
    {
        static const char *const d[5] = { "VOLTA PARA O JOGO", "RESOLUCAO, PROPORCAO E EFEITOS", "VOLUME E SAIDA DO SOM",
                                          "ATRIBUI OS BOTOES DO CONTROLE", "RENDERIZADOR E TEMPOS" };
        return d[sel];
    }
    if (sPage == PAGE_AUDIO)
    {
        static const char *const d[3] = { "VOLUME DE TUDO", "ESTEREO OU MONO", "VOLTA AO MENU" };
        return d[sel];
    }
    if (sPage == PAGE_CONTROL)
    {
        if (sel < 4) { snprintf(buf, bn, "ESQ/DIR: BOTAO DO PS2 PARA %s", sBtnName[sel]); return buf; }
        return sel == 4 ? "RESTAURA OS BOTOES PADRAO" : "SALVA E VOLTA AO MENU";
    }
    if (sPage == PAGE_DEBUG)
    {
        static const char *const d[2] = { "TEMPOS MEDIOS POR PARTE DO QUADRO", "VOLTA AO MENU" };
        return d[sel];
    }
    if (sPage == PAGE_PERF) return "TEMPOS MEDIOS POR QUADRO";
    int ids[8]; VideoRows(ids);
    switch (ids[sel])
    {
        case V_MODE: return "RESOLUCAO (480P/1080I: COMPONENTE)";
        case V_ASPECT: return "PROPORCAO DA IMAGEM";
        case V_SIZE: return "TAMANHO DA IMAGEM NO 480I";
        case V_FX: return "EFEITO DE TELA: LCD OU SCANLINES";
        case V_COLOR: return "CORES DA TELA DO GBA";
        case V_FPS: return "MOSTRA OS TEMPOS SOBRE O JOGO";
        default: return "VOLTA AO MENU";
    }
}

static void Draw(void)
{
    if (sConfirm > 0)
    {
        char l[40];
        RectA(0, 0, 320, 224, 0x000000, 90);
        Frame(40, 70, 240, 84);
        snprintf(l, sizeof l, "KEEP %s?", sModeName[sVMode]);
        TextH(160 - TextWidthH(l, 3) / 2, 80, 3, C_INK, l);
        snprintf(l, sizeof l, "X: YES   O: NO   %d", (sConfirm + 59) / 60);
        Text(160 - TextWidthH(l, 2) / 2, 104, C_INK, l);
        Text(160 - TextWidthH("480P/1080I NEED A COMPONENT CABLE", 2) / 2, 124, C_DIM, "480P/1080I NEED A COMPONENT CABLE");
        return;
    }
    RectA(0, 0, 320, 224, 0x000000, 70);                  /* darken the game */
    const int pw = 260, ph = sPage == PAGE_CONTROL ? 190 : sPage == PAGE_VIDEO ? 200 : 176, px = (320 - pw) / 2, py = (224 - ph) / 2;
    Frame(px, py, pw, ph);
    const char *title = sPage == PAGE_PERF ? "PERF (MS)" : sPage == PAGE_MAIN ? "MENU" : sPage == PAGE_VIDEO ? "VIDEO" :
                        sPage == PAGE_AUDIO ? "AUDIO" : sPage == PAGE_CONTROL ? "CONTROLS" : "DEBUG";
    Tab(px + pw / 2, py + 6, title);
    { int tw = TextWidthH(title, 3) + 28, tx = px + pw / 2 - tw / 2;      /* gold rules beside the banner */
      Rect(px + 10, py + 14, tx - px - 18, 2, C_GOLD); Rect(tx + tw + 8, py + 14, px + pw - 10 - (tx + tw + 8), 2, C_GOLD); }

    const char *labels[8]; char vals[8][20];
    int n = 3;
    if (sPage == PAGE_MAIN)
    {
        n = 5;
        labels[0] = "RESUME GAME"; labels[1] = "VIDEO"; labels[2] = "AUDIO"; labels[3] = "CONTROLS"; labels[4] = "DEBUG";
        for (int i = 0; i < 5; i++) vals[i][0] = 0;
    }
    else if (sPage == PAGE_AUDIO)
    {
        n = 3;
        labels[0] = "MASTER VOLUME"; labels[1] = "OUTPUT"; labels[2] = "BACK";
        snprintf(vals[0], 20, "< %d%% >", sVol);
        strcpy(vals[1], sMono ? "< MONO >" : "< STEREO >"); vals[2][0] = 0;
    }
    else if (sPage == PAGE_CONTROL)
    {
        n = 6;
        uint8_t *map = Port_PS2_PadMap();
        for (int i = 0; i < 4; i++)
        {
            labels[i] = sBtnName[i];
            snprintf(vals[i], 20, "< %s >", Port_PS2_PadChoiceName(map[i]));
        }
        labels[4] = "RESET DEFAULT"; labels[5] = "BACK"; vals[4][0] = vals[5][0] = 0;
    }
    else if (sPage == PAGE_DEBUG)
    {
        n = 2;
        labels[0] = "PERF (MS)"; labels[1] = "BACK";
        vals[0][0] = vals[1][0] = 0;
    }
    else if (sPage == PAGE_PERF)
    {
        n = 1; labels[0] = "BACK"; vals[0][0] = 0;
        unsigned f, l, p, u; Port_PS2_PerfUs(&f, &l, &p, &u);
        static const char *const nm[4] = { "FRAME", "GAME LOGIC", "RENDER + VSYNC", "-" };
        const unsigned v[4] = { f, l, p, u };
        for (int i = 0; i < 4; i++)
        {
            char s[48]; int t = (int)(v[i] / 10);
            snprintf(s, sizeof s, "%-16s %2d.%02d", nm[i], t / 100, t % 100);
            Text(px + 16, py + 40 + i * 14, C_INK, s);
        }
        char s[32]; snprintf(s, sizeof s, "%d FPS", f ? (int)(1000000u / f) : 0);
        TextH(px + 16, py + 40 + 4 * 14 + 6, 3, C_GREEN, s);
    }
    else
    {
        int ids[8]; n = VideoRows(ids);
        for (int i = 0; i < n; i++)
        {
            vals[i][0] = 0;
            switch (ids[i])
            {
                case V_MODE: labels[i] = "VIDEO MODE"; snprintf(vals[i], 20, "< %s >", sModeName[sVMode]); break;
                case V_ASPECT: labels[i] = "ASPECT"; snprintf(vals[i], 20, "< %s >", sVMode == 1 ? sAspect480Name[sAspect480] : sAspectNameHd[sAspect]); break;
                case V_SIZE: labels[i] = "SCREEN SIZE"; snprintf(vals[i], 20, "< %s >", sSizeName[sSize]); break;
                case V_COLOR: labels[i] = "GBA COLORS"; strcpy(vals[i], sColor ? "< ON >" : "< OFF >"); break;
                case V_FX: labels[i] = "SCREEN FX"; snprintf(vals[i], 20, "< %s >", sFxName[sFx]); break;
                case V_FPS: labels[i] = "FPS MONITOR"; strcpy(vals[i], sFps ? "< ON >" : "< OFF >"); break;
                default: labels[i] = "BACK"; break;
            }
        }
    }
    if (sPage != PAGE_PERF || 1)
    {
        const int ry = py + 28, pitch = 18;
        if (sPage != PAGE_PERF)
            for (int i = 0; i < n; i++)
            {
                int y = ry + i * pitch;
                Bar(px + 8, y, pw - 16, 16, i == sSel);
                TextH(px + 26, y + 4, 3, i == sSel ? C_CREAM : C_INK, labels[i]);
                if (vals[i][0]) DrawValue(px + pw - 14, y + 4, vals[i], i == sSel);
            }
        else
        {
            int y = py + ph - 46;
            Bar(px + 8, y, pw - 16, 16, 1);
            TextH(px + 26, y + 4, 3, C_CREAM, "BACK");
        }
    }
    char dbuf[48];
    const char *hint = sPage == PAGE_CONTROL ? "D-PAD E START+SELECT SAO FIXOS"
                     : (sPage == PAGE_VIDEO || sPage == PAGE_AUDIO || sPage == PAGE_DEBUG) ? "ESQ/DIR OU X: ALTERAR   O: VOLTAR"
                     : "CIMA/BAIXO: MOVER   X: OK   O: VOLTAR";
    DescBar(px, py + ph - 24, pw, Desc(sSel, dbuf, sizeof dbuf), hint);
}

/* ---- settings file: <memory card or ELF folder>/menu.cfg ---- */
void MenuCfgSave(void)
{
    uint8_t b[20] = { 'T', 'M', 'N', '2', (uint8_t)sVMode, (uint8_t)sAspect, (uint8_t)sAspect480, (uint8_t)sSize, (uint8_t)sFx, (uint8_t)sColor,
                      (uint8_t)sFps, (uint8_t)sVol, (uint8_t)sMono, 0, 0, 0, 0, 0, 0, 0 };
    uint8_t *map = Port_PS2_PadMap();
    for (int i = 0; i < 4; i++) b[13 + i] = map[i];
    FILE *f = fopen(Port_PS2_CfgPath(), "wb");
    if (!f) return;
    fwrite(b, 1, sizeof b, f);
    fclose(f);
}

void MenuCfgLoad(void)
{
    uint8_t b[20];
    FILE *f = fopen(Port_PS2_CfgPath(), "rb");
    if (!f) return;
    size_t n = fread(b, 1, sizeof b, f);
    fclose(f);
    if (n < 20 || b[0] != 'T' || b[1] != 'M' || b[2] != 'N' || b[3] != '2') return;
    if (b[4] > 3 || b[5] > 2 || b[6] > 1 || b[7] > 2 || b[8] > 2 || b[11] > 100) return;
    for (int i = 0; i < 4; i++) if (b[13 + i] >= Port_PS2_PadChoices()) return;
    /* 480p / 1080i are not restored: a TV without component input would show nothing and the menu could not be reached */
    sVMode = b[4] >= 2 ? 1 : b[4]; sAspect = b[5]; sAspect480 = b[6]; sSize = b[7]; sFx = b[8]; sColor = b[9] & 1;
    sFps = b[10] & 1; sVol = b[11]; sMono = b[12] & 1;
    uint8_t *map = Port_PS2_PadMap();
    for (int i = 0; i < 4; i++) map[i] = b[13 + i];
    Port_PS2_HudSet(sFps);
    ApplyVideo(); ApplyAudio();
}

static void ControlsReset(void)
{
    static const uint8_t def[4] = { 0, 1, 4, 5 };
    memcpy(Port_PS2_PadMap(), def, 4);
}

void MenuRun(void)
{
    sPage = PAGE_MAIN; sSel = 0;
    sFps = Port_PS2_HudGet();
    Port_PS2_SetOverlay(Draw);
    uint16_t prev = Port_PS2_PadRaw();
    int closing = 0, waitRelease = 1;
    for (;;)
    {
        Port_PS2_Redraw();                                /* same picture + menu on top (and vsync) */
        uint16_t p = Port_PS2_PadRaw();
        uint16_t e = p & ~prev; prev = p;
        if (sConfirm > 0)   /* 480p / 1080i just selected: X keeps it, O or the timeout goes back */
        {
            if (e & PAD_CROSS) sConfirm = 0;
            else if ((e & PAD_CIRCLE) || --sConfirm == 0) { sConfirm = 0; sVMode = sPrevVMode; ApplyVideo(); }
            continue;
        }
        if (closing) { if (!p) break; continue; }          /* back to the game only with every button released */
        if (waitRelease) { if (!(p & (PAD_START | PAD_SELECT))) waitRelease = 0; continue; }

        int count = sPage == PAGE_PERF ? 1 : sPage == PAGE_MAIN ? 5 : sPage == PAGE_AUDIO ? 3 : sPage == PAGE_DEBUG ? 2
                  : sPage == PAGE_CONTROL ? 6 : 0;
        int vids[8], vn = VideoRows(vids);
        if (sPage == PAGE_VIDEO) count = vn;
        if (e & PAD_UP) sSel = (sSel + count - 1) % count;
        if (e & PAD_DOWN) sSel = (sSel + 1) % count;
        int ok = (e & PAD_CROSS) != 0, back = (e & (PAD_CIRCLE | PAD_START)) != 0;
        int dir = ((e & PAD_RIGHT) != 0) - ((e & PAD_LEFT) != 0);

        if (sPage == PAGE_MAIN)
        {
            if (back || (ok && sSel == 0)) closing = 1;
            else if (ok && sSel == 1) { sPage = PAGE_VIDEO; sSel = 0; }
            else if (ok && sSel == 2) { sPage = PAGE_AUDIO; sSel = 0; }
            else if (ok && sSel == 3) { sPage = PAGE_CONTROL; sSel = 0; }
            else if (ok && sSel == 4) { sPage = PAGE_DEBUG; sSel = 0; }
        }
        else if (sPage == PAGE_AUDIO)
        {
            if (back || (ok && sSel == 2)) { sPage = PAGE_MAIN; sSel = 2; }
            else if (sSel == 0 && dir) { int v = sVol + dir * 10; sVol = v < 0 ? 0 : v > 100 ? 100 : v; ApplyAudio(); }
            else if (sSel == 1 && (dir || ok)) { sMono ^= 1; ApplyAudio(); }
        }
        else if (sPage == PAGE_CONTROL)
        {
            if (back || (ok && sSel == 5)) { sPage = PAGE_MAIN; sSel = 3; }
            else if (ok && sSel == 4) ControlsReset();
            else if (sSel < 4 && (dir || ok))
            {
                uint8_t *map = Port_PS2_PadMap(); int nc = Port_PS2_PadChoices();
                map[sSel] = (uint8_t)((map[sSel] + (dir ? dir : 1) + nc) % nc);
            }
        }
        else if (sPage == PAGE_DEBUG)
        {
            if (back || (ok && sSel == 1)) { sPage = PAGE_MAIN; sSel = 4; }
            else if (ok && sSel == 0) { sPage = PAGE_PERF; sSel = 0; }
        }
        else if (sPage == PAGE_PERF)
        {
            if (back || ok) { sPage = PAGE_DEBUG; sSel = 0; }
        }
        else
        {
            int id = vids[sSel];
            if (back || (ok && id == V_BACK)) { sPage = PAGE_MAIN; sSel = 1; }
            else if (dir || ok)
            {
                int d = dir ? dir : 1;
                if (id == V_MODE)
                {
                    int m = (sVMode + (d < 0 ? 3 : 1)) % 4;
                    sPrevVMode = sVMode; sVMode = m; ApplyVideo();
                    if (m >= 2) sConfirm = 60 * 12;   /* keep it only if the picture is there */
                    sSel = 0;
                }
                else if (id == V_ASPECT) { if (sVMode == 1) sAspect480 ^= 1; else sAspect = (sAspect + (d < 0 ? 2 : 1)) % 3; ApplyVideo(); }
                else if (id == V_SIZE) { sSize = (sSize + (d < 0 ? 2 : 1)) % 3; ApplyVideo(); }
                else if (id == V_COLOR) { sColor ^= 1; ApplyVideo(); }
                else if (id == V_FX) { sFx = (sFx + (d < 0 ? 2 : 1)) % 3; ApplyVideo(); }
                else if (id == V_FPS) { sFps ^= 1; Port_PS2_HudSet(sFps); }
            }
        }
    }
    Port_PS2_SetOverlay(NULL);
    MenuCfgSave();
}
