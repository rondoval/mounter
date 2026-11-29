/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * vdrive_scsi.c — a virtual unit's SCSI target behind HD_SCSICMD: the shared
 * emulation (../scsi/scsi_target.h) over the unit's view, its block operations
 * drafted as wrapped requests for the caller to forward to the parent.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#include "vdrive_internal.h"

/* The INQUIRY strings of every virtual unit: no serial number. */
static const struct ScsiIdentity identity = {
	.vendor = "VIRTUAL ",
	.product = "Virtual drive   ",
	.revision = "1.0 ",
	.serial = "                    ",
};

/**
 * vd_scsi_command() - Emulate an HD_SCSICMD on a virtual unit.
 * @unit:  the unit; its sense data is the target's
 * @io:    the request: io_Data is a struct SCSICmd, not NULL (the caller
 *         checks); io_Error is written
 * @view:  the unit's view, taken by the caller
 * @draft: drafted in full when the command goes to the parent
 *
 * The target is the view: its length and block size, online or not, removable
 * as the parent is, no UNMAP. What ScsiTargetCommand() hands back goes to the
 * parent: a READ or WRITE as NSCMD_TD_READ64 or NSCMD_TD_WRITE64 at
 * (start + LBA) << shift, a SYNCHRONIZE CACHE as CMD_UPDATE; vd_scsi_done()
 * completes it.
 *
 * Return: TRUE if the command finished here and the caller replies @io; FALSE
 * if it goes to the parent as @draft
 */
BOOL vd_scsi_command(struct VDUnit *unit, struct IOStdReq *io, const struct VDView *view,
                     struct VDWrappedIO *draft)
{
	const struct ScsiTarget target = {
		.blocks = view->length,
		.identity = &identity,
		.blockShift = view->blockShift,
		.flags = (UBYTE)((view->online ? TARGET_ONLINE : 0) | (view->removable ? TARGET_REMOVABLE : 0)),
	};
	struct ScsiTransfer transfer;
	if (ScsiTargetCommand(&target, &unit->sense, io, &transfer) == TARGET_DONE)
		return TRUE;
	memset(draft, 0, sizeof(*draft));
	draft->client = io;
	draft->unit = unit;
	draft->scsi = (struct SCSICmd *)io->io_Data;
	if (transfer.operation == TRANSFER_FLUSH)
	{
		draft->forwarded.io_Command = CMD_UPDATE;
		return FALSE;
	}
	const uint64_t parentOffset = (view->start + transfer.lba) << view->blockShift;
	draft->forwarded.io_Command = transfer.operation == TRANSFER_WRITE ? NSCMD_TD_WRITE64 : NSCMD_TD_READ64;
	draft->forwarded.io_Data = transfer.data;
	draft->forwarded.io_Length = transfer.blocks << view->blockShift;
	draft->forwarded.io_Offset = (ULONG)parentOffset;
	draft->forwarded.io_Actual = (ULONG)(parentOffset >> 32);
	return FALSE;
}

/**
 * vd_scsi_done() - Complete an emulated HD_SCSICMD from its forwarded request.
 * @unit:      the unit; on an error its sense data becomes the failure's
 * @io:        the client's request; io_Error is written, the caller replies it
 * @scsi:      the command (io_Data): scsi_Actual becomes the forwarded
 *             request's io_Actual
 * @forwarded: the forwarded request, back from the parent
 *
 * An abort (vd_forward_abort()) is io_Error IOERR_ABORTED with no sense; the
 * rest goes through ScsiTargetDone(), with the sense ScsiSenseOf() gives the
 * parent's io_Error. Runs in the host's task (VDriveComplete()).
 */
void vd_scsi_done(struct VDUnit *unit, struct IOStdReq *io, struct SCSICmd *scsi,
                  const struct IOStdReq *forwarded)
{
	scsi->scsi_Actual = forwarded->io_Actual;
	if (forwarded->io_Error == IOERR_ABORTED)
	{
		io->io_Error = IOERR_ABORTED;           /* the client's AbortIO(), passed on */
		return;
	}
	enum ScsiOperation operation = TRANSFER_WRITE;
	if (forwarded->io_Command == NSCMD_TD_READ64)
		operation = TRANSFER_READ;
	else if (forwarded->io_Command == CMD_UPDATE)
		operation = TRANSFER_FLUSH;
	ScsiTargetDone(&unit->sense, io, ScsiSenseOf(operation, forwarded->io_Error));
}
