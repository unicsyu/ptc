#ifndef FXVM_H
#define FXVM_H
/*
 * fxvm: the Lua side of effects (FX.md). One fxvm_t per engine holds every
 * loaded definition, each in its own environment, plus the C helpers
 * (wave, pulse, noise, hash, hsv, lerp, clamp, step). The engine talks to it
 * in plain C types only; Lua stays behind this header.
 *
 * Values are in command-line units: dim/colors/focus in %, pan/tilt in
 * degrees. Properties are indexed in engine.h's prop_t order.
 */
#include <stdint.h>

#define FXVM_PROPS 8       /* dim red green blue white pan tilt focus */
#define FX_MAX_PARAMS 8
#define FX_NAME_LEN 16     /* including the NUL */
#define FX_PNAME_LEN 12
#define FX_UNIT_LEN 8
#define FX_ERR_LEN 160

typedef enum
{
    FXB_NONE = 0, /* the effect does not write this property */
    FXB_ADD,      /* base + effect */
    FXB_REPLACE,  /* effect */
    FXB_SCALE,    /* base * effect / 100 */
} fx_blend_t;

typedef struct
{
    char name[FX_PNAME_LEN];
    char unit[FX_UNIT_LEN];
    double def, min, max;
} fx_param_t;

/* What a definition's fx { ... } header declares. */
typedef struct
{
    char name[FX_NAME_LEN];
    uint8_t mode[FXVM_PROPS]; /* fx_blend_t */
    uint8_t retrigger;        /* starting it again restarts t (a flash), instead of keeping the phase */
    uint8_t n_params;
    fx_param_t param[FX_MAX_PARAMS];
} fx_info_t;

/* One channel as render() sees it. The caller fills chan/has/base; fxvm
 * fills out/outmask (bit p set = the script wrote a number for prop p). */
typedef struct
{
    uint16_t chan;
    uint8_t has;     /* bit p: the fixture has prop p */
    uint8_t outmask;
    double base[FXVM_PROPS];
    double out[FXVM_PROPS];
} fx_fix_t;

typedef struct fxvm fxvm_t;

extern const char *const fx_prop_names[FXVM_PROPS];

fxvm_t *fxvm_new(uint32_t arena_bytes);
void fxvm_close(fxvm_t *vm);

/* Compile and run a definition into slot (1..32), check its header, fill
 * info. `name` names the chunk in errors ("01-wave.lua:7: ..."). On error
 * the slot keeps what it had. 0 or -1 with the message in err. */
int fxvm_load(fxvm_t *vm, uint32_t slot, const char *name, const char *src, uint32_t len, fx_info_t *info,
              char *err, uint32_t errsz);
void fxvm_unload(fxvm_t *vm, uint32_t slot);

/* Run slot's render(t, fix, p) over n channels. params are in header
 * order (info.n_params of them, already clamped). budget = VM instructions.
 * 0 or -1 with the message in err. Allocates nothing once warmed up. */
int fxvm_render(fxvm_t *vm, uint32_t slot, double t, fx_fix_t *fix, uint32_t n, const double *params,
                uint32_t budget, char *err, uint32_t errsz);

/* The globals every render sees: `beat` (beats since the tempo's beat 0,
 * fractional) and `bpm`. Set once per FX tick, before the renders. */
void fxvm_set_clock(fxvm_t *vm, double beat, double bpm);

uint32_t fxvm_mem_used(fxvm_t *vm);

#endif
