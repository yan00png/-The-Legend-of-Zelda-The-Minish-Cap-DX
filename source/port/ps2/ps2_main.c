/* EE entry point: bring up GS/pad, put the ROM in RAM, point the save next to the ELF, run the game. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include "global.h"
#include "main.h"
#include "port_rom.h"
#include "port_ps2.h"
#include "gfx_backend.h"
#include "ps2_menu.h"

extern void AgbMain(void);
extern void Ps2Crash_Init(void);
extern void Port_PS2_PpuBind(void);
extern int Port_Save_SetActivePath(const char* path);

/* src/main.c calls this under TMC_N64 as a boot-phase marker; harmless here. */
void n64_post(int n) { (void)n; }

static char sDir[200]; /* directory (device prefix) the ELF was started from, e.g. "host:" or "mass:/APPS/" */

static void ComputeDir(const char* argv0) {
    const char* cut = argv0;
    sDir[0] = '\0';
    if (!argv0 || !*argv0)
        return;
    for (const char* p = argv0; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':')
            cut = p + 1;
    if ((size_t)(cut - argv0) < sizeof(sDir)) {
        memcpy(sDir, argv0, (size_t)(cut - argv0));
        sDir[cut - argv0] = '\0';
    }
}

static int LoadFile(const char* path, u8** out, u32* size) {
    FILE* f = fopen(path, "rb");
    long n;
    u8* buf;
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || !(buf = (u8*)memalign(64, (size_t)n))) {
        fclose(f);
        return -1;
    }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);
    *out = buf;
    *size = (u32)n;
    return 0;
}

/* Looks next to the ELF first (works for host:, mass:, cdrom0:), then a few well-known places. */
static int FindAndLoadRom(void) {
    static const char* const kFallback[] = {
        "host:tmc.gba", "mass:/tmc.gba", "mass:/ROMS/tmc.gba", "cdrom0:\\TMC.GBA;1", NULL,
    };
    char path[256];
    snprintf(path, sizeof(path), "%stmc.gba", sDir);
    printf("ROM: trying %s\n", path);
    if (LoadFile(path, &gRomData, &gRomSize) == 0)
        return 0;
    for (int i = 0; kFallback[i]; i++) {
        printf("ROM: trying %s\n", kFallback[i]);
        if (LoadFile(kFallback[i], &gRomData, &gRomSize) == 0)
            return 0;
    }
    return -1;
}

/* Memory card first (the standard PS2 place, writable in emulators and on hardware), then next to the ELF.
 * Port_Save keeps the path in a 64-byte buffer, so anything longer falls back to the bare name. */
static void PickSavePath(char* out, size_t n) {
    const char* env = getenv("TMC_SAVE_PATH"); /* host tests only; the PS2 has no environment */
#ifdef TEST_SAVE_HOST
    snprintf(out, n, "host:tmc.sav");
    (void)env;
    if (0) {
#else
    if (env && *env) {
#endif
        snprintf(out, n, "%s", env);
    } else if (Port_PS2_McReady()) {
        snprintf(out, n, "mc0:/TMC/tmc.sav");
    } else {
        snprintf(out, n, "%stmc.sav", sDir);
        if (strlen(out) >= 63)
            snprintf(out, n, "tmc.sav");
    }
    printf("SAVE: using %s\n", out);
}

int main(int argc, char** argv) {
    char sav[256];
    Port_PS2_Init();
    Ps2Crash_Init(); /* excecoes do EE -> relatorio na tela; vigia de travamento (arma no 1o quadro) */
    ComputeDir(argc > 0 ? argv[0] : NULL);
    Port_PS2_SetBaseDir(sDir);
    MenuCfgLoad(); /* menu.cfg: video/audio/controls chosen in the Start+Select menu */
    if (FindAndLoadRom() != 0) {
        printf("tmc.gba not found (put the USA ROM next to the ELF)\n");
        for (;;) {
            BeBeginFrame(0x001F); /* red screen = ROM not found */
            BeEndFrame();
        }
    }
    printf("ROM loaded: %u bytes\n", gRomSize);
    PickSavePath(sav, sizeof(sav));
    Port_Save_SetActivePath(sav); /* before Port_LoadRom: the save is read during startup */
    Port_LoadRom(NULL); /* TMC_N64 branch: gRomData/gRomSize already set -> resolve symbols */
    Port_PS2_PpuBind();
    AgbMain();
    return 0;
}

/* 16:9 nativo: o jogo (port_linked_stubs.c) consulta se o widescreen esta ligado; a escolha real (16:9 x 4:3) vem do layout do backend */
#include <stdbool.h>
bool Port_Config_WidescreenEnabled(void) { return true; }
