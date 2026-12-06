#ifndef PTCLUA_H
#define PTCLUA_H
/*
 * ptclua: Lua 5.4 for PTC scripts, the same on the Pi and the host.
 *
 * Each ptclua_t is a Lua state living in its own fixed memory arena, so a
 * script can never take memory from the engine, and running out is an
 * ordinary Lua error ("not enough memory"). Every run or call has an
 * instruction budget: a script that loops forever is stopped with an error
 * instead of stalling DMX output.
 *
 * The libraries are a sandbox: base (without dofile/loadfile, and load()
 * takes text only), table, math and coroutine. No io, os, string, package or
 * debug. Math and number formatting come from lua/port/pmath.c on both
 * platforms, so results are bit-identical on the Pi and in the host mirror.
 */
#include <stdint.h>

struct lua_State;
typedef struct ptclua ptclua_t;

#define PTCLUA_DEFAULT_BUDGET 1000000u /* VM instructions per run/call */
#define PTCLUA_ERR_LEN 160

/* A new state with `arena_bytes` of memory. NULL if that can't be had. */
ptclua_t *ptclua_new(uint32_t arena_bytes);
void ptclua_close(ptclua_t *p);
struct lua_State *ptclua_L(ptclua_t *p); /* for binding engine functions */

/* Compile and run source text. budget 0 = PTCLUA_DEFAULT_BUDGET.
 * 0 on success; -1 with the message (e.g. "fx:3: ...") in err. */
int ptclua_run(ptclua_t *p, const char *name, const char *src, uint32_t len, uint32_t budget,
               char *err, uint32_t errsz);

/* Call the global function `fn` with numeric arguments; up to nret numeric
 * results are stored in ret (missing or non-numeric ones read 0).
 * Returns 0, or -1 with the message in err. */
int ptclua_call(ptclua_t *p, const char *fn, const double *args, int nargs, double *ret, int nret,
                uint32_t budget, char *err, uint32_t errsz);

/* Instruction budget for the next protected call made directly on
 * ptclua_L() (0 = PTCLUA_DEFAULT_BUDGET). ptclua_run/call set their own. */
void ptclua_set_budget(ptclua_t *p, uint32_t budget);

/* memory, in bytes of the arena */
uint32_t ptclua_mem_used(ptclua_t *p);
uint32_t ptclua_mem_peak(ptclua_t *p);
uint32_t ptclua_mem_size(ptclua_t *p);

/* Where print() goes. Default: printk, one line at a time. */
typedef void (*ptclua_out_t)(const char *line); /* a full line, without '\n' */
void ptclua_set_output(ptclua_out_t fn);

/* The speed / correctness benchmark shared by pos/luatest.c (Pi) and
 * tests/luatest.c (host). Prints a report; returns the number of failed
 * checks. usec() is the platform's microsecond clock. */
int ptclua_bench(uint32_t (*usec)(void));

#endif
