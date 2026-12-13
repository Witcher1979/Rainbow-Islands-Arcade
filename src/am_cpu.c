/* A second, independent 68000 for the Amiga music player (amiga_music.c): the same interpreter as the
   arcade CPU, compiled again with every global renamed so the two never share state. */
#define D AM_D
#define A AM_A
#define PC AM_PC
#define USP AM_USP
#define SSP AM_SSP
#define XF AM_XF
#define NF AM_NF
#define ZF AM_ZF
#define VF AM_VF
#define CF AM_CF
#define SF AM_SF
#define TF AM_TF
#define IPL AM_IPL
#define STOPPED AM_STOPPED
#define CYCLES AM_CYCLES
#define ICOUNT AM_ICOUNT
#define PCS AM_PCS
#define MEM AM_MEM
#define BATCH AM_BATCH
#define RT_BATCH AM_RT_BATCH
#define INTERP_COUNT AM_INTERP_COUNT
#define bus_rb am_bus_rb
#define bus_rw am_bus_rw
#define bus_rl am_bus_rl
#define bus_wb am_bus_wb
#define bus_ww am_bus_ww
#define bus_wl am_bus_wl
#define rt_fatal am_rt_fatal
#define rt_end_batch am_rt_end_batch
#define rt_interpret am_rt_interpret
#define cpu_run am_cpu_run
#define rt_is_translated am_rt_is_translated
#include "interp.c"
