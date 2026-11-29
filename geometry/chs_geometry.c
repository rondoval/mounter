/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * chs_geometry.c — the geometry rule of chs_geometry.h: a table for the floppy
 * sizes, a search for the cylinder size otherwise.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#include "chs_geometry.h"

#define ALIGN_BYTES         ((ULONG)4096)           /* every cylinder boundary is a multiple of this */
#define BEST_ALIGN_BYTES    ((ULONG)1 << 20)        /* more alignment than this is not preferred */
#define CYLINDER_BYTES_MAX  ((ULONG)4 << 20)        /* the largest cylinder preferred: 128 x 64 at 512 bytes */
#define MIN_CYLINDERS       ((ULONG)1024)           /* a small medium keeps at least these, for fine partitioning */
#define PREFERRED_SECTORS   ((ULONG)64)             /* a track as near this as the cylinder allows */
#define CYLINDER_MAX        ((ULONG)CHS_MAX_HEADS * CHS_MAX_SECTORS)    /* the largest cylinder, in blocks */
#define TOTAL_SECTORS_MAX   ((ULONG)0xFFFFFFFF)     /* dg_TotalSectors */

/* A standard floppy format, found by its size. */
struct FloppyFormat
{
	UWORD blocks;               /* the medium's size */
	UWORD blockSize;            /* in bytes */
	UBYTE cylinders;
	UBYTE heads;
	UBYTE sectors;              /* per track */
};

static const struct FloppyFormat floppy_formats[] = {
	{ .blocks = 720, .blockSize = 512, .cylinders = 40, .heads = 2, .sectors = 9 },     /* 360 KB */
	{ .blocks = 1440, .blockSize = 512, .cylinders = 80, .heads = 2, .sectors = 9 },    /* 720 KB */
	{ .blocks = 1760, .blockSize = 512, .cylinders = 80, .heads = 2, .sectors = 11 },   /* Amiga DD, 880 KB */
	{ .blocks = 2400, .blockSize = 512, .cylinders = 80, .heads = 2, .sectors = 15 },   /* 1.2 MB */
	{ .blocks = 2880, .blockSize = 512, .cylinders = 80, .heads = 2, .sectors = 18 },   /* 1.44 MB */
	{ .blocks = 3360, .blockSize = 512, .cylinders = 80, .heads = 2, .sectors = 21 },   /* 1.68 MB DMF */
	{ .blocks = 3520, .blockSize = 512, .cylinders = 80, .heads = 2, .sectors = 22 },   /* Amiga HD, 1.76 MB */
	{ .blocks = 5760, .blockSize = 512, .cylinders = 80, .heads = 2, .sectors = 36 },   /* 2.88 MB */
	{ .blocks = 1232, .blockSize = 1024, .cylinders = 77, .heads = 2, .sectors = 8 },   /* 1.2 MB, PC-98 */
};

/* A cylinder size under consideration (cylinder_search()). */
struct Candidate
{
	ULONG size;                 /* blocks per cylinder, a multiple of the alignment step */
	ULONG loss;                 /* blocks past the last whole cylinder */
	ULONG alignment;            /* bytes every cylinder boundary is a multiple of, up to BEST_ALIGN_BYTES */
	BOOL beyondCap;             /* larger than cylinder_cap(): taken only when no smaller one is exact */
};

/**
 * floppy_geometry() - Look a medium up among the standard floppy formats.
 * @blocks:    the medium's size in blocks
 * @blockSize: its block size in bytes
 * @chs:       written when found
 *
 * Return: TRUE when @blocks and @blockSize are a format of floppy_formats[]
 */
static BOOL floppy_geometry(uint64_t blocks, ULONG blockSize, struct ChsGeometry *chs)
{
	for (ULONG i = 0; i < sizeof(floppy_formats) / sizeof(floppy_formats[0]); i++)
	{
		const struct FloppyFormat *format = &floppy_formats[i];
		if (format->blocks == blocks && format->blockSize == blockSize)
		{
			*chs = (struct ChsGeometry){
				.cylinders = format->cylinders,
				.heads = format->heads,
				.sectors = format->sectors,
			};
			return TRUE;
		}
	}
	return FALSE;
}

/**
 * track_fits() - Try one track size for a cylinder.
 * @size:    blocks per cylinder
 * @sectors: the track size to try
 * @lowest:  the smallest track size that leaves CHS_MAX_HEADS heads or fewer
 * @highest: the largest track size there is: CHS_MAX_SECTORS, or @size
 * @chs:     its heads and sectors are written when it fits
 *
 * Return: TRUE when @sectors lies within @lowest..@highest and divides @size
 */
static BOOL track_fits(ULONG size, ULONG sectors, ULONG lowest, ULONG highest, struct ChsGeometry *chs)
{
	if (sectors < lowest || sectors > highest || size % sectors)
		return FALSE;
	chs->sectors = (UBYTE)sectors;
	chs->heads = (UBYTE)(size / sectors);
	return TRUE;
}

/**
 * track_split() - Split a cylinder size into heads and sectors per track.
 * @size: blocks per cylinder
 * @chs:  its heads and sectors are written on success; cylinders is not touched
 *
 * Sectors per track is the divisor of @size nearest PREFERRED_SECTORS (the
 * larger one on a tie) that leaves at most CHS_MAX_HEADS heads. The search
 * goes outward from PREFERRED_SECTORS, the larger side first, so the first
 * divisor it meets is that one: a few divisions instead of one per track size.
 *
 * Return: TRUE on success; FALSE when no divisor up to CHS_MAX_SECTORS leaves
 * CHS_MAX_HEADS heads or fewer
 */
static BOOL track_split(ULONG size, struct ChsGeometry *chs)
{
	const ULONG lowest = (size + CHS_MAX_HEADS - 1) / CHS_MAX_HEADS;
	const ULONG highest = size < CHS_MAX_SECTORS ? size : CHS_MAX_SECTORS;
	for (ULONG distance = 0; PREFERRED_SECTORS + distance <= highest || distance < PREFERRED_SECTORS; distance++)
	{
		if (track_fits(size, PREFERRED_SECTORS + distance, lowest, highest, chs))
			return TRUE;
		if (distance && distance < PREFERRED_SECTORS &&
		    track_fits(size, PREFERRED_SECTORS - distance, lowest, highest, chs))
			return TRUE;
	}
	return FALSE;
}

/**
 * remainder_of() - Find the blocks a cylinder size leaves past the last cylinder.
 * @blocks: the medium's size in blocks
 * @size:   blocks per cylinder, nonzero
 *
 * A medium within 32 bits takes a 32-bit division.
 *
 * Return: @blocks modulo @size
 */
static ULONG remainder_of(uint64_t blocks, ULONG size)
{
	if (blocks > TOTAL_SECTORS_MAX)
		return (ULONG)(blocks % size);
	return (ULONG)blocks % size;
}

/**
 * alignment_of() - Find the alignment a cylinder size gives its boundaries.
 * @size:      blocks per cylinder, nonzero
 * @blockSize: bytes per block
 *
 * Return: the largest power of two in bytes that every multiple of @size is a
 * multiple of, BEST_ALIGN_BYTES at most
 */
static ULONG alignment_of(ULONG size, ULONG blockSize)
{
	ULONG lowest = size & (~size + 1);          /* the lowest bit set */
	if (lowest >= BEST_ALIGN_BYTES / blockSize)
		return BEST_ALIGN_BYTES;
	return lowest * blockSize;
}

/**
 * candidate_better() - Tell whether a cylinder size ranks above the best so far.
 * @next: the size under consideration
 * @best: the best one so far, a smaller size
 *
 * Ranked by fewer blocks lost, then a size within the cap, then more
 * alignment, then the larger size within the cap or the smaller one beyond it.
 *
 * Return: TRUE when @next ranks above @best
 */
static BOOL candidate_better(const struct Candidate *next, const struct Candidate *best)
{
	if (next->loss != best->loss)
		return next->loss < best->loss;
	if (next->beyondCap != best->beyondCap)
		return !next->beyondCap;
	if (next->alignment != best->alignment)
		return next->alignment > best->alignment;
	return !next->beyondCap;
}

/**
 * cylinder_cap() - Find the largest cylinder size preferred for a medium.
 * @blocks:    the medium's size in blocks
 * @blockSize: bytes per block
 * @step:      the alignment step in blocks, the smallest cap
 *
 * Return: CYLINDER_BYTES_MAX in blocks, less on a medium too small to keep
 * MIN_CYLINDERS cylinders of it, and never below @step
 */
static ULONG cylinder_cap(uint64_t blocks, ULONG blockSize, ULONG step)
{
	uint64_t cap = blocks / MIN_CYLINDERS;
	const ULONG largest = CYLINDER_BYTES_MAX / blockSize;
	if (cap > largest)
		cap = largest;
	return cap < step ? step : (ULONG)cap;
}

/**
 * smallest_cylinder() - Find the smallest cylinder size a medium can take.
 * @blocks: the medium's size in blocks
 * @step:   the alignment step in blocks
 *
 * Return: the smallest multiple of @step that leaves CHS_MAX_CYLINDERS whole
 * cylinders or fewer; above CYLINDER_MAX when none does
 */
static ULONG smallest_cylinder(uint64_t blocks, ULONG step)
{
	uint64_t least = blocks / ((uint64_t)CHS_MAX_CYLINDERS + 1) + 1;
	if (least > CYLINDER_MAX)
		return CYLINDER_MAX + 1;
	return ((ULONG)least + step - 1) / step * step;
}

/**
 * search_done() - Tell whether no larger cylinder size can rank higher.
 * @best: the best size so far
 * @next: the next size the search would try, larger
 *
 * Return: TRUE once @next is past the cap and @best is an exact size within it
 */
static BOOL search_done(const struct Candidate *best, const struct Candidate *next)
{
	return next->beyondCap && !best->beyondCap && !best->loss;
}

/**
 * cylinder_search() - Choose the cylinder size of a medium.
 * @blocks:    the medium's size in blocks, nonzero
 * @blockSize: bytes per block, nonzero
 * @best:      written on success: the size chosen
 * @chs:       written on success: its heads and sectors (track_split())
 *
 * Tries every multiple of the alignment step (ALIGN_BYTES in blocks, 1 for a
 * block of ALIGN_BYTES or more) from smallest_cylinder() up to CYLINDER_MAX and
 * @blocks, and keeps the one candidate_better() ranks first among those
 * track_split() can split; it ends at the cap once it has an exact size
 * (search_done()).
 *
 * Return: TRUE on success; FALSE when no size fits: @blocks is below the
 * alignment step, or beyond CHS_MAX_CYLINDERS cylinders of CYLINDER_MAX
 */
static BOOL cylinder_search(uint64_t blocks, ULONG blockSize, struct Candidate *best, struct ChsGeometry *chs)
{
	const ULONG step = blockSize < ALIGN_BYTES ? ALIGN_BYTES / blockSize : 1;
	const ULONG cap = cylinder_cap(blocks, blockSize, step);
	BOOL found = FALSE;
	for (ULONG size = smallest_cylinder(blocks, step); size <= CYLINDER_MAX && size <= blocks; size += step)
	{
		const struct Candidate next = {
			.size = size,
			.loss = remainder_of(blocks, size),
			.alignment = alignment_of(size, blockSize),
			.beyondCap = size > cap,
		};
		if (found && search_done(best, &next))
			break;
		struct ChsGeometry shape;
		if ((!found || candidate_better(&next, best)) && track_split(size, &shape))
		{
			*best = next;
			*chs = shape;
			found = TRUE;
		}
	}
	return found;
}

/**
 * flat_geometry() - Build the geometry of a medium no cylinder size fits.
 * @blocks: the medium's size in blocks, nonzero
 * @chs:    written in full
 *
 * A medium below the alignment step gets one block per cylinder; one too large
 * for any geometry gets the largest there is.
 *
 * Return: the blocks past the last cylinder, up to 0xFFFFFFFF
 */
static ULONG flat_geometry(uint64_t blocks, struct ChsGeometry *chs)
{
	if (blocks <= CHS_MAX_CYLINDERS)
	{
		*chs = (struct ChsGeometry){ .cylinders = (ULONG)blocks, .heads = 1, .sectors = 1 };
		return 0;
	}
	chs->cylinders = CHS_MAX_CYLINDERS;
	chs->heads = CHS_MAX_HEADS;
	chs->sectors = CHS_MAX_SECTORS;
	uint64_t lost = blocks - (uint64_t)CHS_MAX_CYLINDERS * CYLINDER_MAX;
	return lost > TOTAL_SECTORS_MAX ? TOTAL_SECTORS_MAX : (ULONG)lost;
}

/**
 * ChsFromBlocks() - Build the geometry of a medium.
 * @blocks:    the medium's size in blocks
 * @blockSize: bytes per block
 * @chs:       written in full; all zero for an empty medium or a zero @blockSize
 *
 * A standard floppy size gets its format's geometry (floppy_formats[]). Any
 * other medium gets a cylinder of heads x sectors blocks with both within a
 * byte, at most CHS_MAX_CYLINDERS cylinders, and a cylinder a multiple of 4 KiB
 * (of one block, for blocks of 4 KiB or more). Among those the cylinder size
 * ranks by, in turn: the fewest blocks past the last cylinder (none when the
 * size divides @blocks); no larger than 4 MiB, or than leaves 1024 cylinders;
 * the most alignment of its boundaries up to 1 MiB; the largest within that cap,
 * else the smallest beyond it. Sectors per track is the divisor of the cylinder
 * nearest 64. The result depends on @blocks and @blockSize alone.
 *
 * Return: the blocks past the last cylinder, which no cylinder-based partition
 * can use; 0 for every medium whose size has a fitting divisor
 */
ULONG ChsFromBlocks(uint64_t blocks, ULONG blockSize, struct ChsGeometry *chs)
{
	*chs = (struct ChsGeometry){ 0 };
	if (!blocks || !blockSize)
		return 0;
	if (floppy_geometry(blocks, blockSize, chs))
		return 0;
	struct Candidate best;
	if (!cylinder_search(blocks, blockSize, &best, chs))
		return flat_geometry(blocks, chs);
	chs->cylinders = (ULONG)(blocks / best.size);
	return best.loss;
}

/**
 * ChsToDriveGeometry() - Fill a DriveGeometry's size and geometry fields.
 * @chs:       the geometry (ChsFromBlocks())
 * @blocks:    the medium's size in blocks
 * @blockSize: bytes per block
 * @geometry:  dg_SectorSize, dg_TotalSectors, dg_Cylinders, dg_CylSectors,
 *             dg_Heads and dg_TrackSectors are written; the rest is the
 *             caller's
 *
 * dg_TotalSectors stops at 0xFFFFFFFF; the cylinders still cover a larger
 * medium.
 */
void ChsToDriveGeometry(const struct ChsGeometry *chs, uint64_t blocks, ULONG blockSize,
                        struct DriveGeometry *geometry)
{
	geometry->dg_SectorSize = blockSize;
	geometry->dg_TotalSectors = blocks > TOTAL_SECTORS_MAX ? TOTAL_SECTORS_MAX : (ULONG)blocks;
	geometry->dg_Cylinders = chs->cylinders;
	geometry->dg_CylSectors = (ULONG)chs->heads * chs->sectors;
	geometry->dg_Heads = chs->heads;
	geometry->dg_TrackSectors = chs->sectors;
}
