/* Real-ROM regression/benchmark: the PS2 backend, including its command queue,
 * mixes all mapped songs/SFX. No ROM, extracted sample or music is embedded. */
#include "port_m4a_backend.h"
#include "ps2_m4a.h"
#include "ps2_song_table.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>

extern "C" {
struct MusicPlayer { void* info; void* tracks; uint8_t nTracks; uint16_t priority; };
#define P(n,p) {nullptr,nullptr,n,p}
extern const MusicPlayer gMusicPlayers[32] = {
    P(2,1),P(1,1),P(1,1),P(2,1),P(2,1),P(2,1),P(2,1),P(2,1),
    P(2,1),P(2,1),P(2,1),P(2,1),P(2,1),P(2,1),P(2,1),P(2,1),
    P(2,1),P(2,1),P(2,1),P(2,1),P(2,1),P(2,1),P(2,1),P(2,1),
    P(2,1),P(2,1),P(2,1),P(2,1),P(2,1),P(2,1),P(12,0),P(12,0)
};
uint8_t* gRomData;
uint32_t gRomSize;
}
static uint32_t Read32(size_t p) {
    assert(p+4<=gRomSize);
    return gRomData[p]|(uint32_t(gRomData[p+1])<<8)|(uint32_t(gRomData[p+2])<<16)|(uint32_t(gRomData[p+3])<<24);
}
int main(int argc,char**argv) {
    if (argc!=4) { std::fprintf(stderr,"usage: audio_rom_test ROM.gba 24000|48000 output.csv\n");return 2; }
    const unsigned rate=std::strtoul(argv[2],nullptr,10);
    assert(rate==24000||rate==48000);
    std::ifstream in(argv[1],std::ios::binary);
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(in)),std::istreambuf_iterator<char>());
    assert(rom.size()>=0xe00000);
    gRomData=rom.data();gRomSize=uint32_t(rom.size());
    assert(Read32(0xac)==0x454d5a42u); /* BZME (USA layout) */
    FILE* csv=std::fopen(argv[3],"w"); assert(csv);
    std::fprintf(csv,"song,player,hash,nonzero,peak\n");
    const unsigned frames=rate/60;
    std::vector<int16_t> out(frames*2);
    uint64_t totalNs=0, maxNs=0, blocks=0, nonzeroSongs=0, songs=0;
    assert(Port_M4A_Backend_Init(rate));
    for (unsigned song=0;song<PS2_SONG_COUNT;song++) {
        if (!kPs2SongHeaderPos[song]) continue;
        const unsigned player=gRomData[0xa11dbc+song*8+4];
        assert(player<32);
        assert((Read32(0xa11dbc+song*8)&0x1ffffffu)==kPs2SongHeaderPos[song]);
        Port_M4A_Backend_SoundInit(0x0095f800);
        assert(Port_M4A_Backend_StartSongById(uint8_t(player),uint16_t(song)));
        uint64_t hash=1469598103934665603ull, nonzero=0;
        unsigned peak=0;
        for (unsigned block=0;block<120;block++) {
            if (block==20) Port_M4A_Backend_SetTrackVolume(player,0xffff,128);
            if (block==40) Port_M4A_Backend_SetTrackPan(player,0xffff,-32);
            if (block==60) Port_M4A_Backend_StopPlayer(player);
            if (block==65) Port_M4A_Backend_ContinuePlayer(player);
            if (block==70) Port_M4A_Backend_StartSongById(player,song);
            if (block==90) { Port_M4A_Backend_SetTrackVolume(player,0xffff,255);Port_M4A_Backend_SetTrackPan(player,0xffff,0); }
            if (block==105) Port_M4A_Backend_SetVSyncEnabled(false);
            if (block==110) Port_M4A_Backend_SetVSyncEnabled(true);
            const auto start=std::chrono::steady_clock::now();
            Port_PS2_M4A_RenderS16(out.data(),frames);
            const auto end=std::chrono::steady_clock::now();
            uint64_t ns=std::chrono::duration_cast<std::chrono::nanoseconds>(end-start).count();
            totalNs+=ns;maxNs=std::max(maxNs,ns);blocks++;
            for (int16_t v:out) { unsigned a=v<0 ? unsigned(-int(v)):unsigned(v);peak=std::max(peak,a);nonzero+=v!=0;hash^=uint16_t(v);hash*=1099511628211ull; }
        }
        assert(peak<32767 && Port_PS2_M4A_Dropped()==0);
        songs++;nonzeroSongs+=nonzero>0;
        std::fprintf(csv,"%u,%u,%016llx,%llu,%u\n",song,player,(unsigned long long)hash,(unsigned long long)nonzero,peak);
    }
    std::fclose(csv);
    std::printf("songs=%llu audible=%llu rate=%u blocks=%llu avg_us=%.3f max_us=%.3f dropped=%u\n",
        (unsigned long long)songs,(unsigned long long)nonzeroSongs,rate,(unsigned long long)blocks,
        totalNs/double(blocks)/1000.0,maxNs/1000.0,Port_PS2_M4A_Dropped());
    assert(nonzeroSongs>400);
    Port_M4A_Backend_Shutdown();
}
