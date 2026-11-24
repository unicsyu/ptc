/*
 * sdtest.c -- read-only check of the show-slot storage (pos/src/showfs.c):
 * initializes the SD card, lists the FAT32 root directory and probes slot 1.
 * Writes nothing. Output on the mini UART at the bootloader baud.
 *
 *   make -C pos sdtest && pi --reboot pos/sdtest.bin < /dev/null
 */
#include "types.h"
#include "cstr.h"
#include "pictl.h"
#include "mem.h"
#include "showfs.h"

void notmain(void)
{
    kalloc_init();
    printk("sdtest: start\n");
    uint32_t t0 = timer_get_msec();
    if (showfs_init() == 0)
    {
        printk("sdtest: init took %u ms; root directory:\n", timer_get_msec() - t0);
        showfs_list();
        t0 = timer_get_msec();
        int e = showfs_exists(1);
        printk("sdtest: SHOW1.PTC %s (lookup %u ms)\n", e ? "exists" : "missing", timer_get_msec() - t0);
    }
    printk("sdtest: done\n");
    delay_ms(200);
    rpi_reboot();
}

void render_put_pixel(int x, int y, uint32_t color)
{
    (void)x, (void)y, (void)color;
}
