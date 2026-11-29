/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * scsi_target.h — the SCSI target a block device emulates behind HD_SCSICMD: a
 * direct-access disk of the host's blocks, for HDToolBox and the other tools
 * that talk SCSI to a unit.
 *
 * The host describes the unit (struct ScsiTarget) and keeps its sense data
 * (enum ScsiSense); ScsiTargetCommand() answers what it can from those and
 * hands the rest back as one block operation (struct ScsiTransfer) for the
 * host's own I/O, which ScsiTargetDone() finishes. Either way the SCSICmd ends
 * the way HD_SCSICMD's clients read it: scsi_Actual, scsi_CmdActual,
 * scsi_Status, the autosense data, and io_Error 0 or HFERR_BadStatus.
 *
 * No I/O, no allocation and no state of its own: ROM-clean, and callable from
 * any task. The wire formats are scsi_wire.h's; the geometry the mode pages and
 * READ CAPACITY's PMI give is ../geometry/chs_geometry.h's.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#ifndef SCSI_TARGET_H
#define SCSI_TARGET_H

#include <exec/types.h>
#include <exec/io.h>
#include <devices/scsidisk.h>
#include <stdint.h>

#include "scsi_wire.h"
#include "../geometry/chs_geometry.h"

/* Sense data in one ULONG: SCSI_SENSE(key, ASC << 8 | ASCQ). */
#define SCSI_SENSE(key, asc)        (((ULONG)(key) << 16) | (asc))
#define SCSI_SENSE_KEY(sense)       ((UBYTE)((ULONG)(sense) >> 16))
#define SCSI_SENSE_ASC(sense)       ((UBYTE)((ULONG)(sense) >> 8))
#define SCSI_SENSE_ASCQ(sense)      ((UBYTE)(sense))

/* The sense data a command ends with; SENSE_NONE is success. */
enum ScsiSense : ULONG
{
	SENSE_NONE = SCSI_SENSE(SCSI_KEY_NO_SENSE, SCSI_ASC_NONE),
	SENSE_NOT_READY = SCSI_SENSE(SCSI_KEY_NOT_READY, SCSI_ASC_NOT_READY),
	SENSE_NOT_PRESENT = SCSI_SENSE(SCSI_KEY_NOT_READY, SCSI_ASC_MEDIUM_NOT_PRESENT),
	SENSE_WRITE_ERROR = SCSI_SENSE(SCSI_KEY_MEDIUM_ERROR, SCSI_ASC_WRITE_ERROR),
	SENSE_READ_ERROR = SCSI_SENSE(SCSI_KEY_MEDIUM_ERROR, SCSI_ASC_UNRECOVERED_READ),
	SENSE_PARAMETER_LENGTH = SCSI_SENSE(SCSI_KEY_ILLEGAL_REQUEST, SCSI_ASC_PARAMETER_LENGTH),
	SENSE_BAD_OPCODE = SCSI_SENSE(SCSI_KEY_ILLEGAL_REQUEST, SCSI_ASC_INVALID_OPCODE),
	SENSE_BAD_LBA = SCSI_SENSE(SCSI_KEY_ILLEGAL_REQUEST, SCSI_ASC_LBA_OUT_OF_RANGE),
	SENSE_BAD_FIELD = SCSI_SENSE(SCSI_KEY_ILLEGAL_REQUEST, SCSI_ASC_INVALID_FIELD_IN_CDB),
	SENSE_BAD_PARAMETER = SCSI_SENSE(SCSI_KEY_ILLEGAL_REQUEST, SCSI_ASC_INVALID_PARAMETER),
	SENSE_SAVING_UNSUPPORTED = SCSI_SENSE(SCSI_KEY_ILLEGAL_REQUEST, SCSI_ASC_SAVING_UNSUPPORTED),
	SENSE_WRITE_PROTECTED = SCSI_SENSE(SCSI_KEY_DATA_PROTECT, SCSI_ASC_WRITE_PROTECTED),
	SENSE_NO_RESOURCES = SCSI_SENSE(SCSI_KEY_ABORTED_COMMAND, SCSI_ASC_NO_RESOURCES),
};

/* The INQUIRY strings of a target, space-padded and not terminated
 * (ScsiIdentitySet()). */
struct ScsiIdentity
{
	char vendor[8] __attribute__((nonstring));      /* T10 vendor identification */
	char product[16] __attribute__((nonstring));    /* product identification */
	char revision[4] __attribute__((nonstring));    /* product revision level */
	char serial[20] __attribute__((nonstring));     /* unit serial number; all spaces: none */
};

/* What a target unit is; read for each command, never written. */
struct ScsiTarget
{
	uint64_t blocks;            /* the medium's size; 0 when there is none */
	const struct ScsiIdentity *identity;    /* never NULL */
	const struct ChsGeometry *geometry;     /* what the mode pages and PMI give; NULL: ChsFromBlocks()'s */
	ULONG optimalTransfer;      /* blocks per transfer the host prefers; 0: none */
	UWORD unmapDescriptors;     /* UNMAP block descriptors per command; 0: no UNMAP */
	UBYTE blockShift;           /* log2 of the block size, 9 (512) to 16 */
	UBYTE flags;                /* TARGET_* */
};

#define TARGET_ONLINE           0x01    /* a medium is present */
#define TARGET_REMOVABLE        0x02    /* the medium is removable */
#define TARGET_WRITE_PROTECTED  0x04    /* writes and UNMAP end with DATA PROTECT */
#define TARGET_THIN_PROVISIONED 0x08    /* with UNMAP: blocks may lack backing storage; else every block has it */

/* What ScsiTargetCommand() leaves to do. */
enum ScsiOutcome : UBYTE
{
	TARGET_DONE,                /* finished; the host replies the request */
	TARGET_TRANSFER,            /* the host does the transfer, then ScsiTargetDone() */
};

/* The block operation a command hands to the host. */
enum ScsiOperation : UBYTE
{
	TRANSFER_READ,              /* blocks from the medium into the buffer */
	TRANSFER_WRITE,             /* blocks from the buffer onto the medium */
	TRANSFER_FLUSH,             /* the host's write cache onto the medium */
	TRANSFER_UNMAP,             /* the descriptors' blocks deallocated */
};

/* A command's block operation (TARGET_TRANSFER). */
struct ScsiTransfer
{
	uint64_t lba;               /* READ, WRITE: the first block */
	ULONG blocks;               /* READ, WRITE: the blocks, at least 1 */
	APTR data;                  /* READ, WRITE: scsi_Data, at least blocks << blockShift bytes */
	const struct SCSIUnmapDescriptor *descriptors;  /* UNMAP: within the medium, in scsi_Data */
	UWORD descriptorCount;      /* UNMAP: at least 1, at most the target's unmapDescriptors */
	enum ScsiOperation operation;
};

/* What a READ, WRITE, VERIFY or WRITE SAME CDB does with its blocks. */
enum ScsiCdbKind : UBYTE
{
	CDB_READ,
	CDB_VERIFY,                 /* moves no blocks */
	CDB_WRITE,                  /* WRITE, WRITE AND VERIFY */
	CDB_WRITE_SAME,
};

/* The blocks a READ, WRITE, VERIFY or WRITE SAME CDB names (ScsiCdbRange()). */
struct ScsiCdbRange
{
	uint64_t lba;               /* the first block */
	ULONG blocks;               /* their count; 0 with WRITE SAME: to the end of the medium */
	enum ScsiCdbKind kind;
	UBYTE flags;                /* the CDB's flags byte (SCSI_VERIFY_BYTCHK); 0 for a 6-byte one */
};

/* Emulate an HD_SCSICMD: answer it, or hand back its block operation. */
enum ScsiOutcome ScsiTargetCommand(const struct ScsiTarget *target, enum ScsiSense *unitSense,
                                   struct IOStdReq *io, struct ScsiTransfer *transfer);

/* Finish a command after its block operation. */
void ScsiTargetDone(enum ScsiSense *unitSense, struct IOStdReq *io, enum ScsiSense sense);

/* Set CHECK CONDITION and the autosense data, nothing else. */
void ScsiCheckCondition(struct SCSICmd *scsi, enum ScsiSense sense);

/* Give the sense data for a trackdisk or exec error of a block operation. */
enum ScsiSense ScsiSenseOf(enum ScsiOperation operation, BYTE error);

/* Decode the block range of a READ, WRITE, VERIFY or WRITE SAME CDB. */
BOOL ScsiCdbRange(const UBYTE *cdb, UWORD length, struct ScsiCdbRange *range);

/* Fill an identity from C strings, cut and space-padded. */
void ScsiIdentitySet(struct ScsiIdentity *identity, const char *vendor, const char *product,
                     const char *revision, const char *serial);

#endif
