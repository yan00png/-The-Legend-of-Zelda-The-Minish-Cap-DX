/* EE entry point: bring up GS/pad, put the ROM in RAM, point the save next to the ELF, run the game. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include "global.h"
#include "main.h"
#include "port_rom.h"
#include "port_ps2.h"

extern void AgbMain(void);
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
    if (env && *env) {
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
    ComputeDir(argc > 0 ? argv[0] : NULL);
    if (FindAndLoadRom() != 0) {
        printf("tmc.gba not found (put the USA ROM next to the ELF)\n");
        for (;;) {
            Port_PS2_Present(NULL, 0, NULL); /* TODO: draw an on-screen error */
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
