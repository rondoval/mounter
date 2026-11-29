/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * test_chs_geometry.c — ChsFromBlocks() and ChsToDriveGeometry(): a golden table
 * of media, the rule's invariants over generated populations of media, and an
 * exhaustive search over every heads x sectors pair as the oracle for the
 * ranking.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#include "check.h"
#include "chs_geometry.h"

#include <stddef.h>

#ifndef ORACLE_SAMPLES
#define ORACLE_SAMPLES      200         /* media the oracle checks; the 68k build takes fewer */
#endif
#ifndef POPULATION
#define POPULATION          500         /* media per generated population */
#endif

#define SECTOR              512
#define SECTOR_4K           4096
#define ALIGN_BYTES         4096        /* the rule's cylinder alignment */
#define BEST_ALIGN_BYTES    (1 << 20)   /* the most alignment it prefers */
#define CYLINDER_BYTES_MAX  (4 << 20)   /* the largest cylinder it prefers */
#define MIN_CYLINDERS       1024        /* the cylinders it keeps on a small medium */
#define PREFERRED_SECTORS   64          /* the track size it prefers */
#define HDTOOLBOX_ROUNDS    (1 << 23)   /* HDToolBox 3.2 rounds blocks per cylinder above this */
#define HDTOOLBOX_MULTIPLE  8           /* to a multiple of this */

/* IDEMA's LBA count for a 512-byte disk of a given decimal capacity. */
#define IDEMA_BASE_BLOCKS   97696368ULL     /* at 50 GB */
#define IDEMA_GB_BLOCKS     1953504ULL      /* per GB above it */
#define IDEMA_BASE_GB       50
#define IDEMA_LAST_GB       2000            /* the 512-byte population: 50 GB to 2 TB */
#define IDEMA_4K_FIRST_GB   2000            /* the 4 KiB-block population: 2 TB to 20 TB */
#define IDEMA_4K_LAST_GB    20000
#define IDEMA_4K_STEP_GB    50
#define SD_BLOCKS_PER_UNIT  1024            /* SDHC/SDXC: (C_SIZE + 1) x 512 KiB */
#define SD_UNITS_MIN        4096            /* 2 GB */
#define SD_UNITS_MAX        4000000         /* 2 TB */
#define CF_CYLINDERS_MIN    100             /* ATA geometry of a CF card: 16 heads */
#define CF_CYLINDERS_MAX    16384
#define CF_HEADS            16
#define CF_SECTORS_MAX      64
#define MIB_BLOCKS          2048            /* 1 MiB in 512-byte blocks */
#define VDRIVE_MIB_MAX      2000000         /* virtual drives up to 2 TB */
#define ORACLE_BLOCKS_MAX   (1ULL << 33)    /* the oracle's arbitrary sizes: up to 4 TiB */
#define ORACLE_GB_MAX       4000            /* its IDEMA sizes: up to 4 TB */
#define ORACLE_4K_EVERY     4               /* every fourth arbitrary size has 4 KiB blocks */

/* The arbitrary sizes' ranges, in blocks, and the losses the rule keeps within
 * on them: an 8-block cylinder always fits below EIGHT_BLOCKS_FIT, so nothing
 * past a size's remainder modulo 8 is lost; above, the bounds hold for this
 * generator's sizes. */
#define EIGHT_BLOCKS_FIT    (1ULL << 27)    /* 8 x (CHS_MAX_CYLINDERS + 1) */
#define BLOCKS_32_BIT       (1ULL << 32)
#define BLOCKS_64_TIB       (1ULL << 37)    /* at 512 bytes */
#define LOSS_TO_64_GIB      7
#define LOSS_TO_2_TIB       128
#define LOSS_TO_64_TIB      512
#define LOSS_4KN            64

/* One medium and the geometry it must get. */
struct GoldenCase
{
	const char *medium;         /* what it stands for */
	uint64_t blocks;            /* its size */
	ULONG blockSize;            /* in bytes */
	ULONG cylinders;            /* the geometry expected */
	UBYTE heads;
	UBYTE sectors;
	ULONG lost;                 /* blocks past the last cylinder */
};

static const struct GoldenCase golden[] = {
	{ "empty", 0, SECTOR, 0, 0, 0, 0 },
	{ "one block", 1, SECTOR, 1, 1, 1, 0 },
	{ "below the alignment step", 7, SECTOR, 7, 1, 1, 0 },
	{ "one past the step", 9, SECTOR, 1, 1, 8, 1 },
	{ "360 KB floppy", 720, SECTOR, 40, 2, 9, 0 },
	{ "720 KB floppy", 1440, SECTOR, 80, 2, 9, 0 },
	{ "Amiga DD floppy", 1760, SECTOR, 80, 2, 11, 0 },
	{ "1.2 MB floppy", 2400, SECTOR, 80, 2, 15, 0 },
	{ "1.44 MB floppy", 2880, SECTOR, 80, 2, 18, 0 },
	{ "1.68 MB DMF floppy", 3360, SECTOR, 80, 2, 21, 0 },
	{ "Amiga HD floppy", 3520, SECTOR, 80, 2, 22, 0 },
	{ "2.88 MB floppy", 5760, SECTOR, 80, 2, 36, 0 },
	{ "PC-98 1.2 MB floppy", 1232, 1024, 77, 2, 8, 0 },
	{ "4 MB card", 8192, SECTOR, 1024, 1, 8, 0 },
	{ "16 MB CF card", 31488, SECTOR, 1968, 1, 16, 0 },
	{ "64 MB CF card, 980 x 4 x 32", 125440, SECTOR, 1960, 1, 64, 0 },
	{ "CF card, 1001 x 15 x 63", 945945, SECTOR, 1219, 8, 97, 1 },
	{ "Zip 100", 196608, SECTOR, 1536, 2, 64, 0 },
	{ "1 GiB virtual drive", 2097152, SECTOR, 1024, 32, 64, 0 },
	{ "stick, 2^10 x 3 x 5089", 15633408, SECTOR, 2181, 112, 64, 0 },
	{ "stick, odd count", 15633409, SECTOR, 2181, 112, 64, 1 },
	{ "stick, 2 x odd", 15633410, SECTOR, 2181, 112, 64, 2 },
	{ "virtual drive, odd count", 20000001, SECTOR, 3125, 100, 64, 1 },
	{ "32 GB SDHC card", 62333952, SECTOR, 20291, 48, 64, 0 },
	{ "stick, 4 x odd", 125045422, SECTOR, 161141, 8, 97, 6 },
	{ "120 GB disk", 234441648, SECTOR, 77527, 48, 63, 0 },
	{ "256 GB disk (WD SN740)", 500118192, SECTOR, 165383, 48, 63, 0 },
	{ "1 TB disk", 1953525168, SECTOR, 646007, 48, 63, 0 },
	{ "2 TB disk", 3907029168ULL, SECTOR, 1292007, 48, 63, 0 },
	{ "largest 32-bit count", 4294967295ULL, SECTOR, 2304167, 233, 8, 7 },
	{ "4 TB disk, 64-bit count", 7814037168ULL, SECTOR, 2584007, 48, 63, 0 },
	{ "4 TB disk, 4 KiB blocks", 976754646, SECTOR_4K, 2584007, 6, 63, 0 },
	{ "650 MB CD", 333000, 2048, 1125, 4, 74, 0 },
	{ "64 TiB, past the cap", 137438953472ULL, SECTOR, 8388608, 128, 128, 0 },
	{ "beyond any geometry", 1099511627783ULL, SECTOR, CHS_MAX_CYLINDERS, 255, 255, 0xFFFFFFFF },
};

/**
 * test_golden() - Check every golden case.
 */
static void test_golden(void)
{
	for (size_t i = 0; i < sizeof(golden) / sizeof(golden[0]); i++)
	{
		const struct GoldenCase *expected = &golden[i];
		struct ChsGeometry chs;
		ULONG lost = ChsFromBlocks(expected->blocks, expected->blockSize, &chs);
		CHECK(chs.cylinders == expected->cylinders && chs.heads == expected->heads &&
		      chs.sectors == expected->sectors && lost == expected->lost,
		      "%s: %lu x %u x %u lost %lu, expected %lu x %u x %u lost %lu", expected->medium,
		      (unsigned long)chs.cylinders, chs.heads, chs.sectors, (unsigned long)lost,
		      (unsigned long)expected->cylinders, expected->heads, expected->sectors,
		      (unsigned long)expected->lost);
	}
}

/* A floppy format the rule knows, by its size. */
struct FloppySize
{
	ULONG blocks;               /* the medium's size */
	ULONG blockSize;            /* in bytes */
};

static const struct FloppySize floppy_sizes[] = {
	{ 720, SECTOR }, { 1440, SECTOR }, { 1760, SECTOR }, { 2400, SECTOR }, { 2880, SECTOR },
	{ 3360, SECTOR }, { 3520, SECTOR }, { 5760, SECTOR }, { 1232, 1024 },
};

/**
 * floppy_size() - Tell whether a size is one of the rule's floppy formats.
 * @blocks:    the medium's size in blocks
 * @blockSize: bytes per block
 *
 * Return: TRUE for a size of floppy_sizes[]
 */
static BOOL floppy_size(uint64_t blocks, ULONG blockSize)
{
	for (size_t i = 0; i < sizeof(floppy_sizes) / sizeof(floppy_sizes[0]); i++)
		if (floppy_sizes[i].blocks == blocks && floppy_sizes[i].blockSize == blockSize)
			return TRUE;
	return FALSE;
}

/**
 * check_invariants() - Check what every geometry the rule builds must hold.
 * @blocks:    the medium's size in blocks, at least the alignment step; a floppy
 *             size is skipped
 * @blockSize: bytes per block
 * @lossBound: the most blocks it may leave past the last cylinder
 *
 * Every field within its limit, the cylinders and the loss adding up to the
 * medium, the cylinder a multiple of 4 KiB (of one block for 4 KiB blocks) and,
 * on a disk HDToolBox 3.2 rounds, of 8 blocks.
 */
static void check_invariants(uint64_t blocks, ULONG blockSize, ULONG lossBound)
{
	if (floppy_size(blocks, blockSize))
		return;
	struct ChsGeometry chs;
	ULONG lost = ChsFromBlocks(blocks, blockSize, &chs);
	ULONG size = (ULONG)chs.heads * chs.sectors;
	const ULONG step = blockSize < ALIGN_BYTES ? ALIGN_BYTES / blockSize : 1;
	CHECK(chs.heads >= 1 && chs.sectors >= 1 && chs.cylinders >= 1 && chs.cylinders <= CHS_MAX_CYLINDERS,
	      "%s blocks of %lu: %lu x %u x %u", check_u64(blocks), (unsigned long)blockSize,
	      (unsigned long)chs.cylinders, chs.heads, chs.sectors);
	CHECK((uint64_t)chs.cylinders * size + lost == blocks, "%s blocks of %lu: %lu x %lu + %lu", check_u64(blocks),
	      (unsigned long)blockSize, (unsigned long)chs.cylinders, (unsigned long)size, (unsigned long)lost);
	CHECK(lost <= lossBound, "%s blocks of %lu: lost %lu, bound %lu", check_u64(blocks), (unsigned long)blockSize,
	      (unsigned long)lost, (unsigned long)lossBound);
	CHECK(size % step == 0, "%s blocks of %lu: cylinder %lu not a multiple of %lu", check_u64(blocks),
	      (unsigned long)blockSize, (unsigned long)size, (unsigned long)step);
	if (blocks > HDTOOLBOX_ROUNDS && blockSize == SECTOR)
		CHECK(size % HDTOOLBOX_MULTIPLE == 0, "%s blocks: HDToolBox 3.2 would round %lu", check_u64(blocks),
		      (unsigned long)size);
}

/* splitmix64: the generated populations, the same on every build. */
static uint64_t random_state = 0x2545F4914F6CDD1DULL;

/**
 * random_next() - Take the next value of the generator.
 *
 * Return: 64 random bits
 */
static uint64_t random_next(void)
{
	uint64_t z = (random_state += 0x9E3779B97F4A7C15ULL);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
	return z ^ (z >> 31);
}

/**
 * random_between() - Take a random value in a range.
 * @low:  the smallest
 * @high: one past the largest
 *
 * Return: a value in @low..@high - 1
 */
static uint64_t random_between(uint64_t low, uint64_t high)
{
	return low + random_next() % (high - low);
}

/**
 * idema_blocks() - Give IDEMA's LBA count for a 512-byte disk.
 * @gb: its capacity in decimal GB, IDEMA_BASE_GB or more
 *
 * Return: the disk's size in 512-byte blocks
 */
static uint64_t idema_blocks(ULONG gb)
{
	return IDEMA_BASE_BLOCKS + IDEMA_GB_BLOCKS * (gb - IDEMA_BASE_GB);
}

/**
 * test_real_media() - Check that every real medium's size gets an exact geometry.
 *
 * IDEMA disk sizes from 50 GB to 2 TB, and as 4 KiB-block disks from 2 TB to
 * 20 TB; SD cards; CF cards with 16 heads; virtual drives sized in MiB.
 */
static void test_real_media(void)
{
	for (ULONG gb = IDEMA_BASE_GB; gb <= IDEMA_LAST_GB; gb++)
		check_invariants(idema_blocks(gb), SECTOR, 0);
	for (ULONG gb = IDEMA_4K_FIRST_GB; gb <= IDEMA_4K_LAST_GB; gb += IDEMA_4K_STEP_GB)
		check_invariants(idema_blocks(gb) / (SECTOR_4K / SECTOR), SECTOR_4K, 0);
	for (ULONG i = 0; i < POPULATION; i++)
	{
		check_invariants(random_between(SD_UNITS_MIN, SD_UNITS_MAX) * SD_BLOCKS_PER_UNIT, SECTOR, 0);
		check_invariants(random_between(CF_CYLINDERS_MIN, CF_CYLINDERS_MAX) * CF_HEADS *
		                 random_between(1, CF_SECTORS_MAX), SECTOR, 0);
		check_invariants(random_between(1, VDRIVE_MIB_MAX) * MIB_BLOCKS, SECTOR, 0);
	}
}

/**
 * test_arbitrary() - Check the invariants on arbitrary sizes, with a loss bound.
 */
static void test_arbitrary(void)
{
	for (ULONG i = 0; i < POPULATION; i++)
	{
		check_invariants(random_between(ALIGN_BYTES / SECTOR, EIGHT_BLOCKS_FIT), SECTOR, LOSS_TO_64_GIB);
		check_invariants(random_between(EIGHT_BLOCKS_FIT, BLOCKS_32_BIT), SECTOR, LOSS_TO_2_TIB);
		check_invariants(random_between(BLOCKS_32_BIT, BLOCKS_64_TIB), SECTOR, LOSS_TO_64_TIB);
		check_invariants(random_between(1, BLOCKS_32_BIT), SECTOR_4K, LOSS_4KN);
	}
}

/* The oracle's ranking of one heads x sectors pair: lower ranks first, field by
 * field. */
struct OracleRank
{
	ULONG lost;                 /* blocks past the last cylinder */
	ULONG beyondCap;            /* 1: the cylinder is past the preferred cap */
	ULONG misalignment;         /* BEST_ALIGN_BYTES less the alignment in bytes */
	uint64_t size;              /* within the cap: larger first; beyond: smaller first */
	ULONG trackDistance;        /* sectors from PREFERRED_SECTORS */
	ULONG trackSmaller;         /* CHS_MAX_SECTORS less sectors: larger first */
};

/**
 * rank_below() - Tell whether one rank sorts before another.
 * @a: the rank under consideration
 * @b: the best so far
 *
 * Return: TRUE when @a sorts first
 */
static BOOL rank_below(const struct OracleRank *a, const struct OracleRank *b)
{
	const uint64_t left[] = { a->lost, a->beyondCap, a->misalignment, a->size, a->trackDistance, a->trackSmaller };
	const uint64_t right[] = { b->lost, b->beyondCap, b->misalignment, b->size, b->trackDistance, b->trackSmaller };
	for (size_t i = 0; i < sizeof(left) / sizeof(left[0]); i++)
		if (left[i] != right[i])
			return left[i] < right[i];
	return FALSE;
}

/**
 * oracle_rank() - Rank one heads x sectors pair for a medium, as the rule reads.
 * @blocks:    the medium's size
 * @blockSize: bytes per block
 * @heads:     heads
 * @sectors:   sectors per track
 * @rank:      written when the pair is allowed
 *
 * Return: FALSE when the pair is not allowed: its cylinder not a multiple of
 * the alignment step, larger than the medium, or leaving more than
 * CHS_MAX_CYLINDERS cylinders
 */
static BOOL oracle_rank(uint64_t blocks, ULONG blockSize, ULONG heads, ULONG sectors, struct OracleRank *rank)
{
	const uint64_t size = (uint64_t)heads * sectors;
	const uint64_t step = blockSize < ALIGN_BYTES ? ALIGN_BYTES / blockSize : 1;
	if (size % step || size > blocks || blocks / size > CHS_MAX_CYLINDERS)
		return FALSE;
	uint64_t cap = blocks / MIN_CYLINDERS;
	if (cap > CYLINDER_BYTES_MAX / blockSize)
		cap = CYLINDER_BYTES_MAX / blockSize;
	if (cap < step)
		cap = step;
	uint64_t alignment = (size & (~size + 1)) * blockSize;
	if (alignment > BEST_ALIGN_BYTES)
		alignment = BEST_ALIGN_BYTES;
	*rank = (struct OracleRank){
		.lost = (ULONG)(blocks % size),
		.beyondCap = size > cap,
		.misalignment = (ULONG)(BEST_ALIGN_BYTES - alignment),
		.size = size > cap ? size : UINT64_MAX - size,
		.trackDistance = sectors > PREFERRED_SECTORS ? sectors - PREFERRED_SECTORS : PREFERRED_SECTORS - sectors,
		.trackSmaller = CHS_MAX_SECTORS - sectors,
	};
	return TRUE;
}

/**
 * oracle_check() - Compare ChsFromBlocks() with an exhaustive search.
 * @blocks:    the medium's size: at least the alignment step, not a floppy size
 * @blockSize: bytes per block
 *
 * Every heads x sectors pair is ranked by oracle_rank(), and the first must be
 * the rule's.
 */
static void oracle_check(uint64_t blocks, ULONG blockSize)
{
	struct OracleRank best = { 0 };
	ULONG bestHeads = 0;
	ULONG bestSectors = 0;
	for (ULONG heads = 1; heads <= CHS_MAX_HEADS; heads++)
	{
		for (ULONG sectors = 1; sectors <= CHS_MAX_SECTORS; sectors++)
		{
			struct OracleRank rank;
			if (oracle_rank(blocks, blockSize, heads, sectors, &rank) && (!bestHeads || rank_below(&rank, &best)))
			{
				best = rank;
				bestHeads = heads;
				bestSectors = sectors;
			}
		}
	}
	struct ChsGeometry chs;
	ChsFromBlocks(blocks, blockSize, &chs);
	CHECK(chs.heads == bestHeads && chs.sectors == bestSectors, "%s blocks of %lu: %u x %u, oracle %lu x %lu",
	      check_u64(blocks), (unsigned long)blockSize, chs.heads, chs.sectors, (unsigned long)bestHeads,
	      (unsigned long)bestSectors);
}

/**
 * test_oracle() - Check the rule against the exhaustive search on sampled media.
 */
static void test_oracle(void)
{
	for (ULONG i = 0; i < ORACLE_SAMPLES; i++)
	{
		uint64_t blocks = random_between(ALIGN_BYTES / SECTOR, ORACLE_BLOCKS_MAX);
		ULONG blockSize = (i % ORACLE_4K_EVERY) ? SECTOR : SECTOR_4K;
		if (!floppy_size(blocks, blockSize))
			oracle_check(blocks, blockSize);
		oracle_check(idema_blocks((ULONG)random_between(IDEMA_BASE_GB, ORACLE_GB_MAX)), SECTOR);
	}
}

/**
 * test_drive_geometry() - Check ChsToDriveGeometry() within and past 32 bits.
 */
static void test_drive_geometry(void)
{
	const uint64_t sizes[] = { 500118192, 7814037168ULL };
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
	{
		struct ChsGeometry chs;
		ChsFromBlocks(sizes[i], SECTOR, &chs);
		struct DriveGeometry geometry = { 0 };
		ChsToDriveGeometry(&chs, sizes[i], SECTOR, &geometry);
		const ULONG total = sizes[i] >= BLOCKS_32_BIT ? 0xFFFFFFFF : (ULONG)sizes[i];
		CHECK(geometry.dg_SectorSize == SECTOR && geometry.dg_TotalSectors == total &&
		      geometry.dg_Cylinders == chs.cylinders && geometry.dg_Heads == chs.heads &&
		      geometry.dg_TrackSectors == chs.sectors &&
		      geometry.dg_CylSectors == (ULONG)chs.heads * chs.sectors,
		      "%s blocks: total %lu, %lu x %lu x %lu, cylinder %lu", check_u64(sizes[i]),
		      (unsigned long)geometry.dg_TotalSectors, (unsigned long)geometry.dg_Cylinders,
		      (unsigned long)geometry.dg_Heads, (unsigned long)geometry.dg_TrackSectors,
		      (unsigned long)geometry.dg_CylSectors);
	}
}

/**
 * main() - Run the suite.
 *
 * Return: check_report()'s exit code
 */
int main(void)
{
	test_golden();
	test_real_media();
	test_arbitrary();
	test_oracle();
	test_drive_geometry();
	return check_report("chs_geometry");
}
