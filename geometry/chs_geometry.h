/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * chs_geometry.h — the cylinder/head/sector geometry a block device reports for
 * a medium that has none of its own: an NVMe namespace, a virtual drive, a USB
 * disk that gives no usable mode pages. One rule for every host, so a medium of
 * the same size has the same geometry on any of them.
 *
 * The geometry depends only on the block count and the block size. Every field
 * fits every place it goes: heads and sectors in a byte (MODE SENSE pages 4 and
 * 5), cylinders in 24 bits (page 4). The cylinder is a multiple of 4 KiB, so
 * every cylinder boundary, and with it every partition a cylinder-based tool
 * makes, is 4 KiB-aligned; HDToolBox 3.2, which rounds blocks per cylinder down
 * to a multiple of 8 on a disk of more than 2^23 blocks, then keeps it as it is.
 * Within that, the cylinder divides the block count wherever one can: no block
 * is left past the last whole cylinder. Standard floppy sizes get their real
 * geometry.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#ifndef CHS_GEOMETRY_H
#define CHS_GEOMETRY_H

#include <exec/types.h>
#include <devices/trackdisk.h>
#include <stdint.h>

#define CHS_MAX_HEADS       255                 /* MODE SENSE page 4 and page 5: one byte */
#define CHS_MAX_SECTORS     255                 /* page 5: one byte (page 3 allows 16 bits) */
#define CHS_MAX_CYLINDERS   ((ULONG)0xFFFFFF)   /* page 4: 24 bits */

/* A geometry: cylinders x heads x sectors blocks, from block 0. */
struct ChsGeometry
{
	ULONG cylinders;            /* 1..CHS_MAX_CYLINDERS; 0 only for an empty medium */
	UBYTE heads;                /* 1..CHS_MAX_HEADS */
	UBYTE sectors;              /* per track, 1..CHS_MAX_SECTORS */
};

/* Build the geometry of a medium; returns the blocks past its last cylinder. */
ULONG ChsFromBlocks(uint64_t blocks, ULONG blockSize, struct ChsGeometry *chs);

/* Fill a DriveGeometry's size and geometry fields from a geometry. */
void ChsToDriveGeometry(const struct ChsGeometry *chs, uint64_t blocks, ULONG blockSize,
                        struct DriveGeometry *geometry);

#endif
