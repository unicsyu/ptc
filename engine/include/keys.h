#ifndef KEYS_H
#define KEYS_H
/*
 * Platform-neutral key codes and command-line token bytes (CMD.md section 1).
 * Platforms translate their native key events (X11 keysyms, USB HID) into
 * these codes before handing them to cmdline_key().
 *
 * Printable keys are their ASCII value. The token bytes below are exactly the
 * bytes stored in the command buffer and sent to the Pi.
 */

/* typed tokens */
#define TOK_CHAN 'c'
#define TOK_THRU 't'
#define TOK_AT 'a'
#define TOK_AND '+'
#define TOK_CUE 'q'
#define TOK_PATCH 'p'
#define TOK_RECORD 'r'
#define TOK_UPDATE 'u'
#define TOK_GOTO 'g'
#define TOK_MOVE 'm'
#define TOK_DELETE 'd'
#define TOK_SAVE 's'
#define TOK_LOAD 'S'
#define TOK_COLOR 'i'
#define TOK_POS 'l'
#define TOK_FOCUS 'k'
#define TOK_FULL 'f'
#define TOK_OUT 'o'
#define TOK_TIME 'T'
#define TOK_DEFAULT 'D'
#define TOK_RANGE 'R'
#define TOK_COPY 'C'
#define TOK_EFFECT 'e'    /* FX.md */
#define TOK_FXLOAD 'E'    /* Load Effect: fx/NN-*.lua from the host */
#define TOK_BUMP 'b'      /* Bump [Cue n]: fire a cue's effects again; Pause = the current cue */
/* The hit: F11 on the console, F1 on the X-Touch. Bumps cue 99, where a show
 * keeps its hit (the final's: a white flash on everything, fx/13-hit.lua). */
#define HIT_LINE "bq99"
#define TOK_WHEEL 'w' /* color wheel table in a type definition */
#define TOK_DOT '.'
#define TOK_SEP ' '

/* internal tokens: sent on the wire, never typed */
#define TOK_NEXT '>'
#define TOK_PREV '<'
#define TOK_CLEARSEL '!'

/* non-printable keys */
#define KEY_ENTER 0x100
#define KEY_BKSP 0x101
#define KEY_ESC 0x102
#define KEY_PGUP 0x103
#define KEY_PGDN 0x104
#define KEY_UP 0x105
#define KEY_DOWN 0x106
#define KEY_LEFT 0x107
#define KEY_RIGHT 0x108
#define KEY_PAGE_FWD 0x109  /* Ctrl+F */
#define KEY_PAGE_BACK 0x10a /* Ctrl+B */
#define KEY_PAUSE 0x10b     /* Bump the current cue (immediate), next to PgUp/PgDn */
#define KEY_F(n) (0x110 + (n)) /* F1..F12 */

#endif
