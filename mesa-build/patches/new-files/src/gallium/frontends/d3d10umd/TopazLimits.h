/**************************************************************************
 *
 * TopazLimits.h --
 *    Shared resource slot layout for the TopazGpu D3D11 UMD.
 *
 * TopazGpu H38:
 *   - D3D11 UAV u# 0..7      -> SSBO descriptors 0..7
 *   - D3D11 SRV buffer t#    -> SSBO descriptors 8..30 (t0..t22)
 *   - BUFINFO metadata SSBO  -> descriptor 31
 *   - typed texture UAVs are mapped to TGSI images (bindless IMAGE offset)
 *
 **************************************************************************/

#ifndef TOPAZ_LIMITS_H
#define TOPAZ_LIMITS_H

#define TOPAZ_UAV_SLOT_LIMIT    8
#define TOPAZ_SRV_BUFFER_BASE   8
#define TOPAZ_SRV_BUFFER_COUNT  23
#define TOPAZ_UAV_META_SLOT     31

/* TopazGpu H40: metadata SSBO layout (two uints per slot: element count, stride):
 *   meta slot 0..TOPAZ_UAV_SLOT_LIMIT-1            -> UAV u#
 *   meta slot TOPAZ_UAV_SLOT_LIMIT + t# (t# 0..22) -> SRV structured/raw t#
 */
#define TOPAZ_META_UAV_COUNT    TOPAZ_UAV_SLOT_LIMIT
#define TOPAZ_META_SLOT_COUNT   (TOPAZ_UAV_SLOT_LIMIT + TOPAZ_SRV_BUFFER_COUNT)
#define TOPAZ_META_UINT_COUNT   (TOPAZ_META_SLOT_COUNT * 2)

#endif /* TOPAZ_LIMITS_H */
