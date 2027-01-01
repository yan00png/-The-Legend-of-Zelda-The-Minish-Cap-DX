#ifndef SDK_MOCK_H
#define SDK_MOCK_H
#include <stdint.h>
typedef uint8_t u8;
typedef struct { void* server; } SifRpcClientData_t;
typedef struct { int freq, bits, channels; } audsrv_fmt_t;
typedef struct { void *func, *stack, *gp_reg; int stack_size, initial_priority; } ee_thread_t;
typedef struct { int current_priority; } ee_thread_status_t;
#define AUDSRV_ERR_NOERROR 0
#define MAX_VOLUME 100
int audsrv_wait_audio(int);
int audsrv_play_audio(const char*, int);
int audsrv_init(void);
int audsrv_quit(void);
int audsrv_stop_audio(void);
int audsrv_set_format(audsrv_fmt_t*);
int audsrv_set_volume(int);
const char* audsrv_get_error_string(void);
int SifLoadModule(const char*, int, const char*);
int SifExecModuleBuffer(void*, unsigned, unsigned, const char*, int*);
int SifBindRpc(SifRpcClientData_t*, unsigned, int);
int sbv_patch_enable_lmb(void);
int GetThreadId(void);
int ReferThreadStatus(int, ee_thread_status_t*);
int ChangeThreadPriority(int, int);
int CreateThread(ee_thread_t*);
int StartThread(int, void*);
int DeleteThread(int);
void ExitDeleteThread(void);
void SyncDCache(void*, void*);
#endif
