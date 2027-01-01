/* PS2 stubs for PC-only subsystems the game core still references:
 * randomizer, PC asset-override loader, TTS/soft-slots/voxel/level-editor, m4a backend, UI toggles.
 * Returning "nothing loaded / feature off" makes the core take its original ROM path.
 * Prototypes come from the real headers, so a signature drift upstream is a compile error here. */
#include <string.h>
#include "global.h"
#include "port_rom.h"
#include "area.h"
#include "port_asset_loader.h"
#include "port_reborn.h"
#include "port_tts.h"
#include "port_softslots.h"
#include "port_ppu.h"
#include "port_runtime_config.h"
#include "port_voxel.h"
#include "port_m4a_backend.h"
#include "port_audio.h"
#include "port_audio_mute.h"
#include "port_level_editor.h"
#include "port_debug_menu.h"
#include "port_bugreport.h"
#include "rando/rando.h"
#include "rando/rando_logic.h"
#include "rando/rando_entrance.h"
#include "rando/rando_file_menu.h"

/* ---- PC asset-override loader: nothing is loaded from disk, everything comes from gRomData ---- */
bool32 Port_IsLoadedAssetBytes(const void* ptr, u32 size) { (void)ptr; (void)size; return FALSE; }
const u8* Port_LoadedAssetBytesEnd(const void* ptr) { (void)ptr; return NULL; }
bool32 Port_IsRoomHeaderPtrReadable(const void* ptr) { /* same rule as the PC loader minus the asset caches */
    const u8* p = (const u8*)ptr;
    return p != NULL && gRomData != NULL && p >= gRomData && p + sizeof(RoomHeader) <= gRomData + gRomSize;
}
bool32 Port_LoadPaletteGroupFromAssets(u32 group) { (void)group; return FALSE; }
bool32 Port_LoadGfxGroupFromAssets(u32 group) { (void)group; return FALSE; }
bool32 Port_LoadTextsFromAssets(void) { return FALSE; }
bool32 Port_LoadSpritePtrsFromAssets(void) { return FALSE; }
bool32 Port_LoadAreaTablesFromAssets(void) { return FALSE; }
bool32 Port_RefreshAreaDataFromAssets(u32 area) { (void)area; return FALSE; }
bool32 Port_IsAreaTablePtrFromAssets(u32 area, const void* ptr) { (void)area; (void)ptr; return FALSE; }
bool32 Port_AreSpritePtrsLoadedFromAssets(void) { return FALSE; }
/* Sprite animation data comes straight from the ROM: SpritePtr.animations -> u32 table of GBA addresses -> frames.
 * (The PC loader prefers its extracted-asset cache and only then does exactly this.) Returning NULL here is NOT a
 * harmless "not loaded": InitializeAnimation() then never sets a frame, so animated entities (NPCs, enemies...) keep
 * frameIndex 0xFF and are invisible, and cutscenes waiting for ANIM_DONE never continue. */
static int InRom(const u8* p, size_t n) {
    return gRomData != NULL && p >= gRomData && p <= gRomData + gRomSize && n <= (size_t)((gRomData + gRomSize) - p);
}
const u8* Port_GetSpriteAnimationData(u16 spriteIndex, u32 animIndex) {
    const SpritePtr* spr = Port_GetSpritePtr(spriteIndex);
    const u8* animTable;
    u32 gbaAddr;
    if (spr == NULL || spr->animations == NULL)
        return NULL;
    animTable = (const u8*)spr->animations;
    if (!InRom(animTable, ((size_t)animIndex + 1u) * sizeof(u32)))
        return NULL;
    gbaAddr = Port_ReadU32(animTable + (size_t)animIndex * sizeof(u32));
    if (gbaAddr == 0)
        return NULL;
    return (const u8*)Port_ResolveRomData(gbaAddr);
}
const u8* Port_GetMapAssetDataByIndex(u32 assetIndex, u32* size) { (void)assetIndex; if (size) *size = 0; return NULL; }
void Port_LogTextLookup(u32 langIndex, u32 textIndex) { (void)langIndex; (void)textIndex; }
void Port_LogAssetLoaderStatus(void) {}

/* ---- Runtime config: console-faithful defaults ---- */
u32 Port_Config_TargetFps(void) { return 60; }
bool Port_Config_GetConsoleParity(void) { return true; }
bool Port_Config_PortSettingsMenuEnabled(void) { return false; }
bool Port_Config_GetHoldToAdvanceText(void) { return false; }
bool Port_Config_GetDebugFlagNotifications(void) { return false; }
void Port_Config_CycleTargetFps(int direction) { (void)direction; }
bool Port_Config_GetLeftStick(float* outX, float* outY) { if (outX) *outX = 0; if (outY) *outY = 0; return false; }
float Port_Config_GetAnalogDeadzone(void) { return 0.25f; }
void Port_Config_SetActiveSaveProfile(const char* path) { (void)path; }
const char* Port_DebugQuery_FlagName(int bank, int index) { (void)bank; (void)index; return NULL; }
const char* Port_DebugQuery_FlagDesc(int bank, int index) { (void)bank; (void)index; return NULL; }
void Port_DebugMenu_ToastFromExternal(const char* msg) { (void)msg; }
void Port_BugReport_NoteBadHitbox(unsigned kind, unsigned id, unsigned type, unsigned long long ptr) { (void)kind; (void)id; (void)type; (void)ptr; }
void Port_LevelEditor_OnRoomLoad(void) {}

/* ---- Window/UI toggles that only exist on PC ---- */
const char* Port_PPU_PresentationModeName(void) { return "PS2"; }
bool Port_PPU_IsFullscreen(void) { return true; }
unsigned char Port_PPU_WindowScale(void) { return 1; }
void Port_PPU_ToggleFullscreen(void) {}
void Port_PPU_CycleWindowScale(int direction) { (void)direction; }
void Port_PPU_CyclePresentationMode(int direction) { (void)direction; }
bool Port_Voxel_IsDrawing(void) { return false; }

/* ---- Port extras ---- */
bool Port_Reborn_IsEnabled(RebornFeature f) { (void)f; return false; }
void Port_Reborn_NotifyJustResumed(void) {}
bool Port_Reborn_ConsumeJustResumed(void) { return false; }
void Port_TTS_Speak(const char* text, const PortTtsOptions* opts) { (void)text; (void)opts; }
bool Port_TTS_GetEnabled(void) { return false; }
void Port_TTS_Stop(void) {}
uint8_t Port_SoftSlots_GetEffectiveBItem(uint8_t saved) { return saved; }
bool Port_SoftSlots_IsBHeld(void) { return false; }
void Port_SoftSlots_SetAssignment(int slot, uint8_t itemId) { (void)slot; (void)itemId; }
uint8_t Port_SoftSlots_GetAssignment(int slot) { (void)slot; return 0; }
void Port_SoftSlots_NotifyPauseActive(void) {}
int Port_SoftSlots_GetActiveSlot(void) { return -1; }

/* ---- Audio: the m4a backend lives in ps2_m4a.cpp (agbplay_core) + ps2_audio.c (audsrv thread) ---- */
#include "port_m4a_backend.h"
void Port_Audio_Reset(void) { Port_M4A_Backend_Reset(); } /* like the PC port: a sound reset rebuilds the engine */
bool Port_AudioMute_ShouldSuppress(unsigned int soundReq) { (void)soundReq; return false; }

/* ---- Randomizer: always inactive (identity behaviour) ---- */
bool Rando_IsActive(void) { return false; }
bool Rando_IsLogicSeed(void) { return false; }
void Rando_Reset(void) {}
RandomizerSettings Rando_GetSettings(void) { RandomizerSettings s; memset(&s, 0, sizeof(s)); return s; }
RandomizerSettings Rando_DefaultSettings(void) { RandomizerSettings s; memset(&s, 0, sizeof(s)); return s; }
uint64_t Rando_GetSeed64(void) { return 0; }
uint64_t Rando_GetLogicFingerprint(void) { return 0; }
bool Rando_OverrideLocationKey(uint32_t location_key, uint8_t* type, uint8_t* subtype) { (void)location_key; (void)type; (void)subtype; return false; }
bool Rando_OverrideItem(uint8_t* type, uint8_t* subtype) { (void)type; (void)subtype; return false; }
const uint16_t* Rando_GetRandomizedItemTable(void) { return NULL; }
const uint8_t* Rando_GetRandomizedItemSubtypeTable(void) { return NULL; }
const RandoLocationDef* Rando_GetLocationDef(RandoLocationId id) { (void)id; return NULL; }
size_t Rando_GetLocationCount(void) { return 0; }
bool Rando_ActivateTable(uint64_t seed, RandomizerSettings settings, const uint16_t* table, const uint8_t* subtype_table, size_t count) { (void)seed; (void)settings; (void)table; (void)subtype_table; (void)count; return false; }
bool Rando_ActivateLogicTable(uint64_t seed, RandomizerSettings settings, const uint16_t* table, const uint8_t* subtype_table, size_t count, uint64_t fingerprint) { (void)seed; (void)settings; (void)table; (void)subtype_table; (void)count; (void)fingerprint; return false; }
void Rando_Entrance_SetAssignment(int loc_idx, int interior_idx) { (void)loc_idx; (void)interior_idx; }
int Rando_Entrance_GetAssignment(int loc_idx) { (void)loc_idx; return -1; }
void Rando_Entrance_ClearAssignments(void) {}
void Rando_Entrance_RemapHole(uint8_t cur_area, uint8_t* area, uint8_t* room, uint8_t* layer, int16_t* x, int16_t* y) { (void)cur_area; (void)area; (void)room; (void)layer; (void)x; (void)y; }
void Rando_Entrance_RemapGreenWarp(uint8_t cur_area, uint32_t warp_type, uint8_t* area, uint8_t* room, int16_t* x, int16_t* y) { (void)cur_area; (void)warp_type; (void)area; (void)room; (void)x; (void)y; }
void Rando_Entrance_RemapExit(uint8_t cur_area, uint8_t* area, uint8_t* room, int16_t* x, int16_t* y, uint8_t* layer, uint8_t* spawn_type, uint8_t* facing) { (void)cur_area; (void)area; (void)room; (void)x; (void)y; (void)layer; (void)spawn_type; (void)facing; }
uint64_t RandoLogic_SourceFingerprint(void) { return 0; }
uint32_t RandoLogic_GetLocationCountRaw(void) { return 0; }
void RandoLogic_SetOverride(const char* define, const char* value) { (void)define; (void)value; }
bool RandoLogic_LoadDefaultFiles(void) { return false; }
bool RandoLogic_IsLoaded(void) { return false; }
uint32_t RandoLogic_GetOverrideCount(void) { return 0; }
bool RandoLogic_GetOverride(uint32_t index, const char** out_name, const char** out_value) { (void)index; (void)out_name; (void)out_value; return false; }
int RandoLogic_FindLocationByKey(uint32_t key) { (void)key; return -1; }
void RandoLogic_ClearOverrides(void) {}
void Port_RandoFileMenu_ToggleSidebar(void) {}
bool Port_RandoFileMenu_ShouldOpenForNewFile(void) { return false; }
void Port_RandoFileMenu_Open(int save_slot) { (void)save_slot; }
bool Port_RandoFileMenu_IsOpen(void) { return false; }
