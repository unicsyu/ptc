/*
 * luaport.c: the C library functions Lua's core calls that the Pi's lib does
 * not already provide (lib has memcpy, memset, memmove, strlen, strstr; ctype is done
 * with macros in luaconf.h).
 * Pi only; the host uses its libc. Plain, portable C: nothing here touches
 * hardware.
 */
#if PLATFORM == 1
#include <stddef.h>

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = a, *q = b;
    for (; n; n--, p++, q++)
        if (*p != *q)
            return *p - *q;
    return 0;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (; n && *a && *a == *b; n--)
        a++, b++;
    return n ? (unsigned char)*a - (unsigned char)*b : 0;
}

char *strchr(const char *s, int c)
{
    for (;; s++)
    {
        if (*s == (char)c)
            return (char *)s;
        if (!*s)
            return 0;
    }
}

char *strcpy(char *d, const char *s)
{
    char *r = d;
    while ((*d++ = *s++))
        ;
    return r;
}

size_t strspn(const char *s, const char *accept)
{
    size_t n = 0;
    for (; s[n] && strchr(accept, s[n]); n++)
        ;
    return n;
}

char *strpbrk(const char *s, const char *accept)
{
    for (; *s; s++)
        if (strchr(accept, *s))
            return (char *)s;
    return 0;
}

int abs(int x) { return x < 0 ? -x : x; }

/* Reached only if a Lua error has no protected call to land in, which
 * ptclua.c never allows. Stop loudly rather than run on corrupted state. */
void printk(const char *fmt, ...);
void rpi_reboot(void);
void abort(void)
{
    printk("lua: abort (unprotected error), rebooting\n");
    rpi_reboot();
    for (;;)
        ;
}
#endif
