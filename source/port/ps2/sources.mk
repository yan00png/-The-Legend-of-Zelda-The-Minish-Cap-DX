# Source selection shared by Makefile.ps2 (EE ELF) and Makefile.hostcheck (x86-32 validation).
# Game core = every src/*.c the PC build compiles; port layer = the SDL-free C files; PPU; PS2 glue.
SRC_EXCLUDE := src/eeprom.c src/gba/m4a.c
PORT_SRCS := \
  port/data_stubs_autogen.c \
  port/flag_remap_generated.c \
  port/port_a11y_audio.c \
  port/port_a11y_cues.c \
  port/port_analog_movement.c \
  port/port_android_log.c \
  port/port_animation.c \
  port/port_asset_index.c \
  port/port_bios.c \
  port/port_bugreport_state.c \
  port/port_debug_actions.c \
  port/port_debug_entities.c \
  port/port_debug_memory_watch.c \
  port/port_debug_verbose.c \
  port/port_draw.c \
  port/port_figurines.c \
  port/port_filter.c \
  port/port_gameplay_stubs.c \
  port/port_gba_mem.c \
  port/port_gba_shadow.c \
  port/port_gpu_obj_cull.c \
  port/port_hdma.c \
  port/port_inline_ptrs.c \
  port/port_linked_stubs.c \
  port/port_m4a_stubs.c \
  port/port_math.c \
  port/port_menu_background.c \
  port/port_offset_remap.c \
  port/port_practice.c \
  port/port_region_data.c \
  port/port_roll_attack_macro.c \
  port/port_rom.c \
  port/port_rom_stubs.c \
  port/port_room_funcs.c \
  port/port_save.c \
  port/port_script_addrs.c \
  port/port_script_funcs.c \
  port/port_shm_framebuffer.c \
  port/port_stubs.c \
  port/port_text_render.c \
  port/port_upscale.c \
  port/rando/rando_keymap.c \
  port/rando/rando_music.c \
  port/rando/rando_newfile.c \
  port/rando/rando_runtime.c \
  port/rando/rando_save.c \
  port/stubs_autogen.c
PPU_SRCS := port/ppu/src/mode1.c port/ppu/src/virtuappu.c
CORE_SRCS := $(filter-out $(SRC_EXCLUDE),$(shell find src -name '*.c' | sort)) $(PORT_SRCS) $(PPU_SRCS)
PS2_SRCS := port/ps2/port_ps2.c port/ps2/ps2_main.c port/ps2/ps2_bios.c port/ps2/ps2_stubs.c port/ps2/ps2_audio.c port/ps2/ps2_menu.c port/ps2/gbarender.c port/ps2/gfx_cache.c port/ps2/backend_gs.c port/ps2/ps2_crash.c
HOST_SRCS := port/ps2/ps2_main.c port/ps2/ps2_bios.c port/ps2/ps2_stubs.c port/ps2/host/host_port.c port/ps2/gs_ppu.c port/ps2/host/gs_model.c
# Audio: the MP2K engine of the PC port (libs/agbplay_core, C++20) + our backend. Shared by the ELF and the host check.
AUDIO_CXX_SRCS := port/ps2/ps2_m4a.cpp $(sort $(wildcard libs/agbplay_core/*.cpp))
