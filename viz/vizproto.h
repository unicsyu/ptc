#ifndef VIZPROTO_H
#define VIZPROTO_H
/*
 * What host.elf sends the stage preview (viz/ptcviz), over UDP:
 *
 *  - ArtDmx (standard Art-Net, opcode 0x5000) with the 512 output slots, on
 *    change and at least once a second. Any Art-Net visualizer can take it.
 *  - "PTC-Viz" patch packets: what each patched channel is (address and the
 *    type's map), so the preview can decode the DMX. Sent on change and every
 *    second, split in parts of at most VIZ_PART_MAX bytes.
 *
 * Patch packet, little endian:
 *   char  magic[8] = "PTC-Viz\0"
 *   u8    version = VIZ_VERSION
 *   u32   gen       patch generation: parts of one generation form one patch
 *   u8    part, parts
 *   u16   n         fixtures in this part, then n records:
 *     u16 chan, address, chan_count
 *     u16 offset[VIZ_PROPS]     1-based, 0 = none (dim r g b w pan tilt focus)
 *     u16 pan_range, tilt_range degrees
 *     u16 wheel_offset          1-based, 0 = none
 *     u8  n_wheel, then n_wheel x {u8 dmx, r, g, b}
 */
#define VIZ_PORT 6454 /* the Art-Net port */
#define VIZ_MAGIC "PTC-Viz"
#define VIZ_VERSION 1
#define VIZ_PROPS 8
#define VIZ_PART_MAX 1200
#define VIZ_HDR 17
#define VIZ_REC_MAX (2 * 3 + 2 * VIZ_PROPS + 2 * 3 + 1 + 4 * 16)

#endif
