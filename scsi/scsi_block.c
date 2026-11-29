/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * scsi_block.c — the SCSI target's block operations: READ, WRITE and
 * VERIFY handed to the host, SYNCHRONIZE CACHE, and UNMAP with its descriptors.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#include "scsi_target_internal.h"


/**
 * block_transfer() - Hand a READ or WRITE of one or more blocks to the host.
 * @command: the command
 * @range:   its blocks, on the medium
 *
 * scsi_Data and scsi_Length must hold all of it (invalid field in CDB);
 * scsi_Actual is set to its length.
 *
 * Return: TARGET_TRANSFER with the transfer drafted; TARGET_DONE on a failure
 */
static enum ScsiOutcome block_transfer(const struct Command *command, const struct ScsiCdbRange *range)
{
	struct SCSICmd *scsi = command->scsi;
	const uint64_t bytes = (uint64_t)range->blocks << command->target->blockShift;
	if (!scsi->scsi_Data || bytes > scsi->scsi_Length)
		return target_fail(command, SENSE_BAD_FIELD);

	*command->transfer = (struct ScsiTransfer){
		.lba = range->lba,
		.blocks = range->blocks,
		.data = scsi->scsi_Data,
		.operation = range->kind == CDB_WRITE ? TRANSFER_WRITE : TRANSFER_READ,
	};
	scsi->scsi_Actual = (ULONG)bytes;
	return TARGET_TRANSFER;
}

/**
 * target_block_command() - Check a READ, WRITE, WRITE AND VERIFY or VERIFY.
 * @command: the command
 *
 * The range must lie on the medium (LBA out of range). VERIFY only checks the
 * range, and with BYTCHK set is refused: no compare is done here. A write to a
 * write-protected unit is DATA PROTECT. A transfer of no blocks succeeds
 * doing nothing; any other goes to the host (block_transfer()). WRITE AND
 * VERIFY writes without verifying.
 *
 * Return: TARGET_TRANSFER with the transfer drafted; TARGET_DONE otherwise
 */
enum ScsiOutcome target_block_command(const struct Command *command)
{
	const struct ScsiTarget *target = command->target;
	struct SCSICmd *scsi = command->scsi;
	struct ScsiCdbRange range;
	ScsiCdbRange(command->cdb, scsi->scsi_CmdLength, &range);     /* TRUE: the dispatch checked both */
	if (!target_range_within(target, range.lba, range.blocks))
		return target_fail(command, SENSE_BAD_LBA);
	if (range.kind == CDB_VERIFY)
		return (range.flags & SCSI_VERIFY_BYTCHK) ? target_fail(command, SENSE_BAD_FIELD) : TARGET_DONE;
	if (range.kind == CDB_WRITE && (target->flags & TARGET_WRITE_PROTECTED))
		return target_fail(command, SENSE_WRITE_PROTECTED);
	if (!range.blocks)
		return TARGET_DONE;
	return block_transfer(command, &range);
}

/**
 * target_synchronize_cache() - Hand SYNCHRONIZE CACHE (10) or (16) to the host.
 * @command: the command
 *
 * The whole cache is flushed, whatever range the CDB names.
 *
 * Return: TARGET_TRANSFER with a TRANSFER_FLUSH
 */
enum ScsiOutcome target_synchronize_cache(const struct Command *command)
{
	memset(command->transfer, 0, sizeof(*command->transfer));
	command->transfer->operation = TRANSFER_FLUSH;
	return TARGET_TRANSFER;
}

/**
 * unmap_list() - Check an UNMAP's parameter list.
 * @command: the command, an UNMAP with a nonzero parameter list length
 * @length:  that length
 * @count:   written on success: the block descriptors, perhaps 0
 *
 * Return: SENSE_NONE on success; parameter list length error for a list
 * shorter than its header or than its header says; invalid field in CDB for a
 * buffer shorter than the CDB says; invalid field in parameter list for a
 * descriptor length that is not whole descriptors, or more descriptors than
 * the target takes; LBA out of range for a descriptor past the medium
 */
static enum ScsiSense unmap_list(const struct Command *command, UWORD length, UWORD *count)
{
	const struct SCSICmd *scsi = command->scsi;
	if (length < sizeof(struct SCSIUnmapHeader))
		return SENSE_PARAMETER_LENGTH;
	if (!scsi->scsi_Data || scsi->scsi_Length < length)
		return SENSE_BAD_FIELD;
	const struct SCSIUnmapHeader *header = (const struct SCSIUnmapHeader *)scsi->scsi_Data;

	if (header->descriptorsLength % sizeof(struct SCSIUnmapDescriptor))
		return SENSE_BAD_PARAMETER;
	if (header->descriptorsLength > length - sizeof(*header))
		return SENSE_PARAMETER_LENGTH;

	*count = (UWORD)(header->descriptorsLength / sizeof(struct SCSIUnmapDescriptor));
	if (*count > command->target->unmapDescriptors)
		return SENSE_BAD_PARAMETER;
	const struct SCSIUnmapDescriptor *descriptors = (const struct SCSIUnmapDescriptor *)(header + 1);
	for (UWORD i = 0; i < *count; i++)
		if (!target_range_within(command->target, descriptors[i].lba, descriptors[i].blocks))
			return SENSE_BAD_LBA;
	return SENSE_NONE;
}

/**
 * target_unmap() - Check an UNMAP and hand its descriptors to the host.
 * @command: the command
 *
 * Offered only by a target with unmapDescriptors (else invalid command
 * operation code), never with ANCHOR (invalid field in CDB), and not on a
 * write-protected unit (DATA PROTECT). A parameter list length of 0, or a list
 * of no descriptors, succeeds doing nothing; the list must pass unmap_list().
 * scsi_Actual is set to the list's length.
 *
 * Return: TARGET_TRANSFER with a TRANSFER_UNMAP drafted; TARGET_DONE otherwise
 */
enum ScsiOutcome target_unmap(const struct Command *command)
{
	const struct SCSICdbUnmap *request = (const struct SCSICdbUnmap *)command->cdb;
	if (!target_unmap_offered(command->target))
		return target_fail(command, SENSE_BAD_OPCODE);
	if (request->flags & SCSI_UNMAP_ANCHOR)
		return target_fail(command, SENSE_BAD_FIELD);
	if (command->target->flags & TARGET_WRITE_PROTECTED)
		return target_fail(command, SENSE_WRITE_PROTECTED);
	if (!request->parameterLength)
		return TARGET_DONE;

	UWORD count = 0;
	enum ScsiSense sense = unmap_list(command, request->parameterLength, &count);
	if (sense != SENSE_NONE)
		return target_fail(command, sense);

	command->scsi->scsi_Actual = request->parameterLength;
	if (!count)
		return TARGET_DONE;

	*command->transfer = (struct ScsiTransfer){
		.descriptors = (const struct SCSIUnmapDescriptor *)((const UBYTE *)command->scsi->scsi_Data +
		                                                    sizeof(struct SCSIUnmapHeader)),
		.descriptorCount = count,
		.operation = TRANSFER_UNMAP,
	};
	return TARGET_TRANSFER;
}
