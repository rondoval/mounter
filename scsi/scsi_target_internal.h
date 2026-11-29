/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * scsi_target_internal.h — what the SCSI target's files share: the command
 * under emulation, the outcomes every handler ends in, and the handlers the
 * dispatch table names (scsi_target.c). Hosts use scsi_target.h.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#ifndef SCSI_TARGET_INTERNAL_H
#define SCSI_TARGET_INTERNAL_H

#include "scsi_target.h"

#include <exec/errors.h>
#include <devices/trackdisk.h>
#include <stddef.h>
#include <string.h>

/* One command under emulation, as its handler sees it. */
struct Command
{
	const struct ScsiTarget *target;    /* the unit, from the host */
	enum ScsiSense *unitSense;  /* the unit's sense data, for REQUEST SENSE */
	struct IOStdReq *io;        /* the client's request */
	struct SCSICmd *scsi;       /* its io_Data */
	const UBYTE *cdb;           /* scsi_Command, as long as its group code says */
	struct ScsiTransfer *transfer;      /* written by a handler returning TARGET_TRANSFER */
};

/* Outcomes (scsi_target.c) */
void target_sense_build(struct SCSISense *data, enum ScsiSense sense);
enum ScsiOutcome target_fail(const struct Command *command, enum ScsiSense sense);
void target_respond(struct SCSICmd *scsi, const void *data, ULONG length, ULONG allocation);

/* CDB decoding (scsi_cdb.c) */
UBYTE target_cdb_length(UBYTE opcode);
BOOL target_range_within(const struct ScsiTarget *target, uint64_t lba, ULONG blocks);

/**
 * target_unmap_offered() - Tell whether a target takes UNMAP.
 * @target: the unit
 *
 * Return: TRUE when its unmapDescriptors is nonzero
 */
static inline BOOL target_unmap_offered(const struct ScsiTarget *target)
{
	return target->unmapDescriptors != 0;
}

/* The handlers the dispatch table names */
/* REQUEST SENSE and INQUIRY (scsi_inquiry.c) */
enum ScsiOutcome target_request_sense(const struct Command *command);
enum ScsiOutcome target_inquiry(const struct Command *command);
/* MODE SENSE and READ CAPACITY (scsi_mode.c) */
enum ScsiOutcome target_mode_sense_6(const struct Command *command);
enum ScsiOutcome target_mode_sense_10(const struct Command *command);
enum ScsiOutcome target_read_capacity_10(const struct Command *command);
enum ScsiOutcome target_service_action_in(const struct Command *command);
/* Block operations (scsi_block.c) */
enum ScsiOutcome target_block_command(const struct Command *command);
enum ScsiOutcome target_synchronize_cache(const struct Command *command);
enum ScsiOutcome target_unmap(const struct Command *command);

#endif /* SCSI_TARGET_INTERNAL_H */
