/* PS2 backend for the game's m4a layer (port/port_m4a_stubs.c), built on libs/agbplay_core (the same MP2K engine
 * the PC port uses; LGPL-3.0, see libs/agbplay_core/LICENSE).
 *
 * Threading model (single-core EE, two threads):
 *   - game thread: only ENQUEUES commands (lock-free single-producer ring) and reads one published bitmask;
 *   - audio thread (ps2_audio.c) or the host test: the ONLY code that ever touches the agbplay context. It drains
 *     the ring at every mixer chunk and renders PCM.
 * So there are no locks anywhere: the game tick can never block on the audio render (the PC port needed a whole
 * try-lock/queue scheme for the same reason).  Everything here is plain C++20 with no SDL/mutex/filesystem.
 *
 * Differences from port/port_m4a_backend.cpp (PC): song header positions come from a table baked at build time
 * (ps2_song_table.h, ROM USA) instead of parsing sounds.json at run time; NEAREST resampling (the GBA's own
 * sample-and-hold, and the cheapest on the EE; -DTMC_AUDIO_ENHANCED selects BLAMP/BLEP like the PC default);
 * output is clamped/soft-limited to int16 here because there is no SDL post-process chain. */
#include "port_m4a_backend.h"
#include "ps2_m4a.h"
#include "ps2_song_table.h"

#include "AgbTypes.hpp"
#include "MP2KContext.hpp"
#include "Rom.hpp"
#include "Types.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <vector>

extern "C" {
typedef struct MusicPlayerInfo MusicPlayerInfo;
typedef struct MusicPlayerTrack MusicPlayerTrack;
typedef struct MusicPlayer { /* layout of include/gba/m4a.h (the PC backend re-declares it the same way) */
    MusicPlayerInfo* info;
    MusicPlayerTrack* tracks;
    uint8_t nTracks;
    uint16_t unk_A;
} MusicPlayer;
extern const MusicPlayer gMusicPlayers[];
extern uint8_t* gRomData;
extern uint32_t gRomSize;
}

namespace {

constexpr uint32_t kPlayerCount = 32;
constexpr uint32_t kMaxTracks = 16;
constexpr uint32_t kQueueSize = 512; /* power of two */

/* ---- game thread -> audio thread command ring ---- */
enum class CmdType : uint8_t { Start, Stop, Continue, SetVolume, SetPan, Rebuild, SetMode, SetVSync };
struct Command {
    CmdType type;
    uint8_t player;
    uint16_t songId;
    uint16_t trackBits;
    uint16_t volume;
    int8_t pan;
    uint32_t arg;
};
Command sQueue[kQueueSize];
volatile uint32_t sHead; /* written by the game thread only */
volatile uint32_t sTail; /* written by the audio thread only */
volatile uint32_t sActiveMask; /* bit N = player N audibly active; written by the audio thread */
volatile uint32_t sGameSoundMode; /* last mode the game set (game thread; used to re-arm after a reset) */
volatile int sInitialized;
volatile uint32_t sDropped;
uint32_t sSampleRate = 48000;

void Push(const Command& c) {
    const uint32_t head = sHead;
    if (head - sTail >= kQueueSize) {
        sDropped = sDropped + 1; /* ring full: ~500 commands inside one mixer chunk; never seen in practice */
        return;
    }
    sQueue[head & (kQueueSize - 1)] = c;
    __sync_synchronize(); /* the slot must be visible before the new head is */
    sHead = head + 1;
}

/* ---- audio-thread-only state ---- */
struct AudioState {
    std::unique_ptr<Rom> rom;
    std::unique_ptr<MP2KContext> ctx;
    uint32_t soundMode = 0;
    bool vsyncEnabled = true;
    uint8_t trackVolumes[kPlayerCount][kMaxTracks];
    int8_t trackPans[kPlayerCount][kMaxTracks];
    uint16_t currentSongId[kPlayerCount];
    std::vector<float> accL, accR;
    std::vector<float> pending; /* interleaved L/R, int16 scale, unclamped */
    size_t pendingOffset = 0;   /* frames already handed out */
    size_t pendingFrames = 0;
    uint32_t warned = 0;
};
AudioState sA;

void Warn(const char* where, const char* what) {
    if (sA.warned < 8) {
        std::fprintf(stderr, "[AUDIO] %s: %s\n", where, what ? what : "unknown");
        sA.warned++;
    }
}

MP2KSoundMode MakeSoundMode() {
    MP2KSoundMode mode;
    mode.vol = 0x0f;
    mode.rev = 0x80;
    mode.freq = 0x05;
    mode.maxChannels = 0x08;
    mode.dacConfig = 0x09;
    return mode;
}

AgbplaySoundMode MakeAgbplayMode() {
    AgbplaySoundMode mode;
#ifdef TMC_AUDIO_ENHANCED
    mode.resamplerTypeNormal = ResamplerType::BLAMP;
    mode.resamplerTypeFixed = ResamplerType::BLEP;
#else
    mode.resamplerTypeNormal = ResamplerType::NEAREST; /* GBA-accurate and cheap */
    mode.resamplerTypeFixed = ResamplerType::NEAREST;
#endif
    mode.reverbType = ReverbType::NORMAL;
    mode.reverbForce = 0;
    mode.cgbPolyphony = CGBPolyphony::MONO_STRICT;
    mode.dmaBufferLen = 0x630;
    mode.accurateCh3Quantization = true;
    mode.accurateCh3Volume = true;
    mode.emulateCgbSustainBug = true;
    return mode;
}

PlayerTableInfo BuildPlayerTable() {
    PlayerTableInfo table;
    table.reserve(kPlayerCount);
    for (uint32_t i = 0; i < kPlayerCount; i++) {
        PlayerInfo info;
        info.maxTracks = gMusicPlayers[i].nTracks;
        info.usePriority = gMusicPlayers[i].unk_A != 0;
        table.push_back(info);
    }
    return table;
}

void ResetTrackMix() {
    for (uint32_t i = 0; i < kPlayerCount; i++) {
        sA.currentSongId[i] = 0;
        for (uint32_t j = 0; j < kMaxTracks; j++) {
            sA.trackVolumes[i][j] = 0xff;
            sA.trackPans[i][j] = 0;
        }
    }
}

void Rebuild(uint32_t soundMode) {
    sA.soundMode = soundMode;
    sA.vsyncEnabled = true;
    ResetTrackMix();
    sA.pendingOffset = sA.pendingFrames = 0;
    sActiveMask = 0;
    sA.ctx.reset(); /* ctx first: it references rom */
    sA.rom.reset();
    if (gRomData == nullptr || gRomSize == 0) {
        return;
    }
    try {
        SongTableInfo songTableInfo;
        songTableInfo.pos = SongTableInfo::POS_AUTO;
        songTableInfo.count = 0;
        songTableInfo.tableIdx = 0;
        std::span<uint8_t> romSpan(gRomData, gRomSize);
        sA.rom = std::make_unique<Rom>(Rom::LoadFromBufferRef(romSpan));
        sA.ctx = std::make_unique<MP2KContext>(sSampleRate, -1, *sA.rom, MakeSoundMode(), MakeAgbplayMode(),
                                               songTableInfo, BuildPlayerTable());
        sA.ctx->m4aSoundMode(soundMode);
        const size_t n = sA.ctx->mixer.GetSamplesPerBuffer();
        sA.accL.assign(n, 0.0f);
        sA.accR.assign(n, 0.0f);
        sA.pending.assign(n * 2, 0.0f);
    } catch (const std::exception& e) {
        Warn("Rebuild", e.what()); /* malformed ROM/song data: stay silent instead of crashing the game */
        sA.ctx.reset();
        sA.rom.reset();
    }
}

void StartSong(uint8_t player, uint16_t songId) {
    if (!sA.ctx || player >= sA.ctx->players.size()) {
        return;
    }
    try {
        const size_t pos = songId < PS2_SONG_COUNT ? kPs2SongHeaderPos[songId] : 0;
        if (pos == 0 || pos >= gRomSize) {
            sA.ctx->m4aMPlayStop(player);
            if (player < kPlayerCount) sA.currentSongId[player] = 0;
            return;
        }
        /* Same rule as the PC backend: re-issuing the BGM that is already playing (every room change does it) must
         * not restart it. SFX (id >= 100) legitimately retrigger. */
        if (songId >= 1 && songId <= 99 && player < kPlayerCount && sA.currentSongId[player] == songId) {
            return;
        }
        sA.ctx->m4aMPlayStart(player, pos);
        if (player < kPlayerCount) sA.currentSongId[player] = songId;
    } catch (const std::exception& e) {
        Warn("StartSong", e.what());
        if (sA.ctx && player < sA.ctx->players.size()) sA.ctx->m4aMPlayStop(player);
        if (player < kPlayerCount) sA.currentSongId[player] = 0;
    }
}

void Apply(const Command& c) {
    switch (c.type) {
        case CmdType::Start:
            StartSong(c.player, c.songId);
            break;
        case CmdType::Stop:
            if (sA.ctx && c.player < sA.ctx->players.size()) {
                sA.ctx->m4aMPlayStop(c.player);
                if (c.player < kPlayerCount) sA.currentSongId[c.player] = 0;
            }
            break;
        case CmdType::Continue:
            if (sA.ctx && c.player < sA.ctx->players.size()) sA.ctx->m4aMPlayContinue(c.player);
            break;
        case CmdType::SetVolume:
            if (c.player < kPlayerCount) {
                const uint8_t v = c.volume > 0xff ? 0xff : (uint8_t)c.volume;
                for (uint32_t t = 0; t < kMaxTracks; t++)
                    if ((c.trackBits >> t) & 1u) sA.trackVolumes[c.player][t] = v;
            }
            break;
        case CmdType::SetPan:
            if (c.player < kPlayerCount) {
                for (uint32_t t = 0; t < kMaxTracks; t++)
                    if ((c.trackBits >> t) & 1u) sA.trackPans[c.player][t] = c.pan;
            }
            break;
        case CmdType::Rebuild:
            Rebuild(c.arg);
            break;
        case CmdType::SetMode:
            sA.soundMode = c.arg;
            if (sA.ctx) sA.ctx->m4aSoundMode(c.arg);
            break;
        case CmdType::SetVSync:
            sA.vsyncEnabled = c.arg != 0;
            break;
    }
}

void Drain() {
    uint32_t tail = sTail;
    while (tail != sHead) {
        __sync_synchronize();
        const Command c = sQueue[tail & (kQueueSize - 1)];
        tail++;
        sTail = tail; /* free the slot before running a possibly long command */
        Apply(c);
    }
}

bool HasActivePlayback() {
    for (const auto& player : sA.ctx->players)
        if (player.playing || !player.finished) return true;
    return !sA.ctx->sndChannels.empty() || !sA.ctx->sq1Channels.empty() || !sA.ctx->sq2Channels.empty() ||
           !sA.ctx->waveChannels.empty() || !sA.ctx->noiseChannels.empty();
}

void PublishActiveMask() {
    uint32_t mask = 0;
    const size_t n = std::min<size_t>(kPlayerCount, sA.ctx->players.size());
    for (size_t p = 0; p < n; ++p) {
        const auto& player = sA.ctx->players[p];
        if (!player.playing) continue;
        for (const auto& trk : player.tracks) {
            if (trk.enabled || trk.activeNotes.any()) {
                mask |= (1u << p);
                break;
            }
        }
    }
    sActiveMask = mask;
}

/* One mixer chunk (GetSamplesPerBuffer() frames = 1/4 of a GBA frame): sequencer tick + channel mix. Track-outer /
 * sample-inner exactly like the PC backend so the result is the same float mix. */
/* The crash screen showed SequenceReader::ctx == 1 (heap block of MP2KContext overwritten by someone). Detect it and
 * rebuild instead of dereferencing garbage; the corrupt object is leaked on purpose (destroying it would crash). */
static bool CtxIntact() {
    if (!sA.ctx) return false;
    MP2KContext* c = sA.ctx.get();
    void* first = nullptr;
    memcpy(&first, (const void*)&c->reader, sizeof(first));
    if (first == (void*)c) return true;
    printf("AUDIO: MP2KContext corrupted (reader.ctx=%p ctx=%p) -> rebuild\n", first, (void*)c);
    (void)sA.ctx.release();
    return false;
}

void RenderChunk() {
    if (!CtxIntact()) {
        Rebuild(sA.soundMode);
        if (!sA.ctx) return;
    }
    const size_t n = sA.ctx->mixer.GetSamplesPerBuffer();
    std::fill(sA.pending.begin(), sA.pending.end(), 0.0f);
    sA.pendingOffset = 0;
    sA.pendingFrames = n;
    if (!sA.vsyncEnabled || !HasActivePlayback()) {
        PublishActiveMask();
        return;
    }
    try {
        sA.ctx->m4aSoundMain();
        std::fill(sA.accL.begin(), sA.accL.end(), 0.0f);
        std::fill(sA.accR.begin(), sA.accR.end(), 0.0f);
        const uint32_t playerCount = std::min<uint32_t>(kPlayerCount, (uint32_t)sA.ctx->players.size());
        for (uint32_t p = 0; p < playerCount; p++) {
            const auto& player = sA.ctx->players[p];
            const size_t trackCount = std::min<size_t>(kMaxTracks, player.tracks.size());
            for (size_t t = 0; t < trackCount; t++) {
                const auto& track = player.tracks[t];
#ifdef AGBPLAY_SKIP_IDLE_TRACKS
                if (track.mixIdle) continue; /* parked by SoundMixer: all zeros, nothing to add */
#endif
                const float gain = (float)sA.trackVolumes[p][t] / 255.0f;
                if (track.muted || gain <= 0.0f) continue;
                const float pan = (float)sA.trackPans[p][t] / 64.0f;
                float panL = 1.0f, panR = 1.0f;
                if (pan > 0.0f) panL = 1.0f - std::min(pan, 1.0f);
                else if (pan < 0.0f) panR = 1.0f - std::min(-pan, 1.0f);
                const size_t cnt = std::min(n, track.audioBuffer.size());
                const auto* buf = track.audioBuffer.data();
                const float gl = gain * panL, gr = gain * panR;
                for (size_t i = 0; i < cnt; i++) {
                    sA.accL[i] += buf[i].left * gl;
                    sA.accR[i] += buf[i].right * gr;
                }
            }
        }
        for (size_t i = 0; i < n; i++) {
            sA.pending[i * 2 + 0] = sA.accL[i] * 32767.0f;
            sA.pending[i * 2 + 1] = sA.accR[i] * 32767.0f;
        }
    } catch (const std::exception& e) {
        Warn("RenderChunk", e.what());
        std::fill(sA.pending.begin(), sA.pending.end(), 0.0f);
    }
    PublishActiveMask();
}

/* Soft limiter: identity up to 25000, then a rational knee that approaches 32767 (tanh is far too slow on the EE). */
inline int16_t ToS16(float x) {
    const float kThr = 25000.0f, kRoom = 32767.0f - kThr;
    float a = x < 0.0f ? -x : x;
    if (a > kThr) {
        const float over = a - kThr;
        a = kThr + kRoom * over / (kRoom + over);
    }
    return (int16_t)(x < 0.0f ? -a : a);
}

} // namespace

/* ======================= public: audio thread / host test ======================= */

extern "C" void Port_PS2_M4A_RenderS16(int16_t* out, uint32_t frames) {
    while (frames > 0) {
        if (sA.pendingOffset >= sA.pendingFrames) {
            Drain();
            if (!sA.ctx) {
                std::memset(out, 0, (size_t)frames * 2 * sizeof(int16_t));
                return;
            }
            try {
                RenderChunk();
            } catch (const std::exception& e) { /* backstop (bad_alloc...): go silent rather than take the game down */
                Warn("Render", e.what());
                sA.ctx.reset();
                sA.rom.reset();
                std::memset(out, 0, (size_t)frames * 2 * sizeof(int16_t));
                return;
            }
        }
        size_t avail = sA.pendingFrames - sA.pendingOffset;
        if (avail == 0) {
            std::memset(out, 0, (size_t)frames * 2 * sizeof(int16_t));
            return;
        }
        const size_t cnt = std::min<size_t>(avail, frames);
        const float* src = &sA.pending[sA.pendingOffset * 2];
        for (size_t i = 0; i < cnt * 2; i++) out[i] = ToS16(src[i]);
        out += cnt * 2;
        frames -= (uint32_t)cnt;
        sA.pendingOffset += cnt;
    }
}

extern "C" uint32_t Port_PS2_M4A_Dropped(void) {
    return sDropped;
}

extern "C" uint32_t Port_PS2_M4A_SampleRate(void) {
    return sSampleRate;
}

/* ======================= public: the game-facing API (game thread) ======================= */

extern "C" {

bool Port_M4A_Backend_Init(uint32_t sampleRate) {
    sSampleRate = sampleRate;
    sInitialized = 1;
    return true;
}

void Port_M4A_Backend_Shutdown(void) {
    sInitialized = 0;
}

void Port_M4A_Backend_Reset(void) {
    if (!sInitialized) return;
    Command c{};
    c.type = CmdType::Rebuild;
    c.arg = sGameSoundMode;
    Push(c);
}

void Port_M4A_Backend_SoundInit(uint32_t soundMode) {
    sGameSoundMode = soundMode;
    if (!sInitialized) return;
    Command c{};
    c.type = CmdType::Rebuild;
    c.arg = soundMode;
    Push(c);
}

void Port_M4A_Backend_SetSoundMode(uint32_t soundMode) {
    sGameSoundMode = soundMode;
    if (!sInitialized) return;
    Command c{};
    c.type = CmdType::SetMode;
    c.arg = soundMode;
    Push(c);
}

void Port_M4A_Backend_SetVSyncEnabled(bool enabled) {
    if (!sInitialized) return;
    Command c{};
    c.type = CmdType::SetVSync;
    c.arg = enabled ? 1u : 0u;
    Push(c);
}

bool Port_M4A_Backend_StartSongById(uint8_t playerIndex, uint16_t songId) {
    if (sInitialized) {
        Command c{};
        c.type = CmdType::Start;
        c.player = playerIndex;
        c.songId = songId;
        Push(c);
    }
    return true; /* optimistic like the PC backend: the m4a stub keeps its bookkeeping consistent */
}

void Port_M4A_Backend_StopPlayer(uint8_t playerIndex) {
    if (!sInitialized) return;
    Command c{};
    c.type = CmdType::Stop;
    c.player = playerIndex;
    Push(c);
}

void Port_M4A_Backend_ContinuePlayer(uint8_t playerIndex) {
    if (!sInitialized) return;
    Command c{};
    c.type = CmdType::Continue;
    c.player = playerIndex;
    Push(c);
}

void Port_M4A_Backend_SetTrackVolume(uint8_t playerIndex, uint16_t trackBits, uint16_t volume) {
    if (!sInitialized) return;
    Command c{};
    c.type = CmdType::SetVolume;
    c.player = playerIndex;
    c.trackBits = trackBits;
    c.volume = volume;
    Push(c);
}

void Port_M4A_Backend_SetTrackPan(uint8_t playerIndex, uint16_t trackBits, int8_t pan) {
    if (!sInitialized) return;
    Command c{};
    c.type = CmdType::SetPan;
    c.player = playerIndex;
    c.trackBits = trackBits;
    c.pan = pan;
    Push(c);
}

bool Port_M4A_Backend_IsPlayerActive(uint8_t playerIndex) {
    if (playerIndex >= kPlayerCount) return false;
    return ((sActiveMask >> playerIndex) & 1u) != 0u;
}

} // extern "C"
