/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * scsi_cdb.c — CDB decoding for the SCSI target: the opcodes that
 * address blocks, their LBA and length, and the range check against the medium.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#include "scsi_target_internal.h"


/* A CDB's length by its group code (SCSI_GROUP()); groups 3, 6 and 7 are
 * reserved or vendor-specific, and none of those is emulated. */
static const UBYTE cdb_size[SCSI_GROUPS] = {
	sizeof(struct SCSICdb6),            /* group 0: 00h-1Fh */
	sizeof(struct SCSICdb10),           /* group 1: 20h-3Fh */
	sizeof(struct SCSICdb10),           /* group 2: 40h-5Fh */
	sizeof(struct SCSICdb6),            /* group 3: 60h-7Fh, reserved */
	sizeof(struct SCSICdb16),           /* group 4: 80h-9Fh */
	sizeof(struct SCSICdb12),           /* group 5: A0h-BFh */
	sizeof(struct SCSICdb6),            /* group 6: C0h-DFh, vendor-specific */
	sizeof(struct SCSICdb6),            /* group 7: E0h-FFh, vendor-specific */
};

/**
 * target_cdb_length() - Tell a CDB's length from its operation code.
 * @opcode: the CDB's operation code
 *
 * Return: the bytes its group code (SCSI_GROUP()) says the CDB has
 */
UBYTE target_cdb_length(UBYTE opcode)
{
	return cdb_size[SCSI_GROUP(opcode)];
}

/* The CDBs that name a block range, and what they do with it. */
static const struct
{
	UBYTE opcode;               /* the CDB's operation code */
	enum ScsiCdbKind kind;      /* what it does with its blocks */
} cdb_kinds[] = {
	{ SCSI_READ_6, CDB_READ },
	{ SCSI_READ_10, CDB_READ },
	{ SCSI_READ_12, CDB_READ },
	{ SCSI_READ_16, CDB_READ },
	{ SCSI_WRITE_6, CDB_WRITE },
	{ SCSI_WRITE_10, CDB_WRITE },
	{ SCSI_WRITE_12, CDB_WRITE },
	{ SCSI_WRITE_16, CDB_WRITE },
	{ SCSI_WRITE_VERIFY_10, CDB_WRITE },
	{ SCSI_WRITE_VERIFY_12, CDB_WRITE },
	{ SCSI_WRITE_VERIFY_16, CDB_WRITE },
	{ SCSI_VERIFY_10, CDB_VERIFY },
	{ SCSI_VERIFY_12, CDB_VERIFY },
	{ SCSI_VERIFY_16, CDB_VERIFY },
	{ SCSI_WRITE_SAME_10, CDB_WRITE_SAME },
	{ SCSI_WRITE_SAME_16, CDB_WRITE_SAME },
};

/**
 * cdb_kind() - Tell what a CDB does with the block range it names.
 * @opcode: the CDB's operation code
 * @kind:   written on TRUE
 *
 * Where the range sits follows from the CDB's length (target_cdb_length()).
 *
 * Return: TRUE for READ, WRITE, WRITE AND VERIFY, VERIFY and WRITE SAME
 * (cdb_kinds[]); FALSE when the CDB names no block range
 */
static BOOL cdb_kind(UBYTE opcode, enum ScsiCdbKind *kind)
{
	for (ULONG i = 0; i < sizeof(cdb_kinds) / sizeof(cdb_kinds[0]); i++)
	{
		if (cdb_kinds[i].opcode == opcode)
		{
			*kind = cdb_kinds[i].kind;
			return TRUE;
		}
	}
	return FALSE;
}

/**
 * ScsiCdbRange() - Decode the block range of a READ, WRITE, VERIFY or WRITE SAME.
 * @cdb:    the CDB, @length bytes
 * @length: its length (scsi_CmdLength); 0 accepted
 * @range:  the result, written only on TRUE
 *
 * The CDB decoder shared by the emulation and the virtual drives' parent fence
 * (VDriveScsiAllowed()). Known: READ and WRITE (6), (10), (12), (16); WRITE AND
 * VERIFY and VERIFY (10), (12), (16); WRITE SAME (10), (16). A 6-byte CDB's
 * transfer length 0 is SCSI_CDB6_BLOCKS_0 blocks; every other count is taken
 * as given. Every VERIFY counts as moving no blocks, whatever its BYTCHK.
 *
 * Return: TRUE when @cdb is one of those and @length holds all of it; FALSE
 * otherwise, @length 0 included
 */
BOOL ScsiCdbRange(const UBYTE *cdb, UWORD length, struct ScsiCdbRange *range)
{
	enum ScsiCdbKind kind;
	if (!length || !cdb_kind(cdb[0], &kind) || length < target_cdb_length(cdb[0]))
		return FALSE;
	range->kind = kind;

	switch (target_cdb_length(cdb[0]))
	{
	case sizeof(struct SCSICdb6):
	{
		const struct SCSICdb6 *cdb6 = (const struct SCSICdb6 *)cdb;
		range->lba = ((ULONG)(cdb6->lbaHigh & SCSI_CDB6_LBA_HIGH) << 16) | cdb6->lbaLow;
		range->blocks = cdb6->length ? cdb6->length : SCSI_CDB6_BLOCKS_0;
		range->flags = 0;
		break;
	}
	case sizeof(struct SCSICdb10):
	{
		const struct SCSICdb10 *cdb10 = (const struct SCSICdb10 *)cdb;
		range->lba = cdb10->lba;
		range->blocks = cdb10->length;
		range->flags = cdb10->flags;
		break;
	}
	case sizeof(struct SCSICdb12):
	{
		const struct SCSICdb12 *cdb12 = (const struct SCSICdb12 *)cdb;
		range->lba = cdb12->lba;
		range->blocks = cdb12->length;
		range->flags = cdb12->flags;
		break;
	}
	default:
	{
		const struct SCSICdb16 *cdb16 = (const struct SCSICdb16 *)cdb;
		range->lba = cdb16->lba;
		range->blocks = cdb16->length;
		range->flags = cdb16->flags;
		break;
	}
	}
	return TRUE;
}

/**
 * target_range_within() - Tell whether a block range lies on the medium.
 * @target: the unit
 * @lba:    the first block
 * @blocks: their count
 *
 * Return: TRUE when @lba + @blocks does not pass the medium's end
 */
BOOL target_range_within(const struct ScsiTarget *target, uint64_t lba, ULONG blocks)
{
	return lba <= target->blocks && blocks <= target->blocks - lba;
}
