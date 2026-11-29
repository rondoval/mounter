/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * scsi_target.c — the SCSI target of scsi_target.h: a table of the commands it
 * emulates, each answered from the host's description of the unit or handed
 * back as a block operation, and the one completion every outcome goes through.
 * The handlers live by command family: scsi_inquiry.c, scsi_mode.c,
 * scsi_block.c; CDB decoding in scsi_cdb.c.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#include "scsi_target_internal.h"

/* A command the target emulates. */
struct CommandEntry
{
	UBYTE opcode;               /* the CDB's operation code */
	BOOL withoutMedium;         /* answered with no medium present: INQUIRY, REQUEST SENSE */
	enum ScsiOutcome (*handler)(const struct Command *command);     /* its emulation */
};

/* ---- outcomes ---------------------------------------------------------------- */

/**
 * target_sense_build() - Build fixed-format sense data.
 * @data:  written in full
 * @sense: the sense key, ASC and ASCQ
 *
 * A current error (SCSI_SENSE_CURRENT) with no information field; every field
 * the sense does not name is zero.
 */
void target_sense_build(struct SCSISense *data, enum ScsiSense sense)
{
	memset(data, 0, sizeof(*data));
	data->responseCode = SCSI_SENSE_CURRENT;
	data->key = SCSI_SENSE_KEY(sense);
	data->additionalLength = (UBYTE)(sizeof(*data) - offsetof(struct SCSISense, commandInformation));
	data->asc = SCSI_SENSE_ASC(sense);
	data->ascq = SCSI_SENSE_ASCQ(sense);
}

/**
 * ScsiCheckCondition() - Set CHECK CONDITION and the autosense data in an SCSICmd.
 * @scsi:  scsi_Status becomes SCSI_STATUS_CHECK_CONDITION; with SCSIF_AUTOSENSE,
 *         a scsi_SenseData buffer and a nonzero scsi_SenseLength the sense goes
 *         there, as much as fits, and scsi_SenseActual counts it, else
 *         scsi_SenseActual is 0
 * @sense: the sense key, ASC and ASCQ
 *
 * Neither io_Error nor a unit's sense data is touched: ScsiTargetDone() sets
 * those for the target's own commands; the parent fence (VDriveScsiAllowed())
 * refuses with this alone, and its host sets io_Error.
 */
void ScsiCheckCondition(struct SCSICmd *scsi, enum ScsiSense sense)
{
	scsi->scsi_Status = SCSI_STATUS_CHECK_CONDITION;
	scsi->scsi_SenseActual = 0;
	if ((scsi->scsi_Flags & SCSIF_AUTOSENSE) && scsi->scsi_SenseData && scsi->scsi_SenseLength)
	{
		struct SCSISense data;
		target_sense_build(&data, sense);
		UWORD count = scsi->scsi_SenseLength < sizeof(data) ? scsi->scsi_SenseLength : (UWORD)sizeof(data);
		memcpy(scsi->scsi_SenseData, &data, count);
		scsi->scsi_SenseActual = count;
	}
}

/**
 * ScsiTargetDone() - Finish a command.
 * @unitSense: the unit's sense data; set to @sense on a failure
 * @io:        the request: io_Data is its struct SCSICmd; io_Error is written
 * @sense:     SENSE_NONE for success, else the failure's sense data
 *
 * Every outcome of ScsiTargetCommand() ends here, and a host finishes a
 * TARGET_TRANSFER here too. Success is SCSI_STATUS_GOOD and io_Error 0, with
 * scsi_Actual as it stands: ScsiTargetCommand() set it to the transfer's full
 * length, and a host that moved less sets it first. A failure is CHECK
 * CONDITION with the autosense data, io_Error HFERR_BadStatus, scsi_Actual 0,
 * and @sense left for REQUEST SENSE. An abort is the host's: io_Error
 * IOERR_ABORTED, without calling this. The caller replies @io.
 */
void ScsiTargetDone(enum ScsiSense *unitSense, struct IOStdReq *io, enum ScsiSense sense)
{
	struct SCSICmd *scsi = (struct SCSICmd *)io->io_Data;
	if (sense == SENSE_NONE)
	{
		scsi->scsi_Status = SCSI_STATUS_GOOD;
		io->io_Error = 0;
		return;
	}
	*unitSense = sense;
	scsi->scsi_Actual = 0;
	ScsiCheckCondition(scsi, sense);
	io->io_Error = HFERR_BadStatus;
}

/**
 * target_fail() - End a command under emulation with CHECK CONDITION.
 * @command: the command
 * @sense:   its sense data
 *
 * Return: TARGET_DONE
 */
enum ScsiOutcome target_fail(const struct Command *command, enum ScsiSense sense)
{
	ScsiTargetDone(command->unitSense, command->io, sense);
	return TARGET_DONE;
}

/**
 * target_good() - End a command under emulation with GOOD status.
 * @command: the command, unused: scsi_Status is GOOD from the start
 *
 * TEST UNIT READY, START STOP UNIT and PREVENT ALLOW MEDIUM REMOVAL: a medium
 * is present, and there is nothing to start, eject or lock.
 *
 * Return: TARGET_DONE
 */
static enum ScsiOutcome target_good(const struct Command *command)
{
	(void)command;
	return TARGET_DONE;
}

/**
 * target_respond() - Copy an emulated command's response to scsi_Data.
 * @scsi:       the command; scsi_Actual becomes the bytes copied
 * @data:       the response
 * @length:     its length in bytes
 * @allocation: the CDB's allocation length
 *
 * Copies the least of @length, @allocation and scsi_Length; with a NULL
 * scsi_Data, nothing. The length fields inside the response keep giving the
 * whole of it, so a client learns to ask for more.
 */
void target_respond(struct SCSICmd *scsi, const void *data, ULONG length, ULONG allocation)
{
	ULONG count = length < allocation ? length : allocation;
	if (count > scsi->scsi_Length)
		count = scsi->scsi_Length;
	if (!scsi->scsi_Data)
		count = 0;
	if (count)
		memcpy(scsi->scsi_Data, data, count);
	scsi->scsi_Actual = count;
}

/**
 * ScsiSenseOf() - Give the sense data for an error of a block operation.
 * @operation: what the host was doing
 * @error:     its io_Error: a trackdisk or exec error, or 0
 *
 * IOERR_ABORTED is not mapped: an aborted request ends with io_Error
 * IOERR_ABORTED and no sense (ScsiTargetDone()).
 *
 * Return: SENSE_NONE for 0; DATA PROTECT for TDERR_WriteProt; NOT READY,
 * medium not present for TDERR_DiskChanged; LBA out of range for
 * IOERR_BADADDRESS; NOT READY for IOERR_UNITBUSY; insufficient resources for
 * TDERR_NoMem; else MEDIUM ERROR, an unrecovered read error for a read and a
 * write error for the rest
 */
enum ScsiSense ScsiSenseOf(enum ScsiOperation operation, BYTE error)
{
	switch (error)
	{
	case 0:
		return SENSE_NONE;
	case TDERR_WriteProt:
		return SENSE_WRITE_PROTECTED;
	case TDERR_DiskChanged:
		return SENSE_NOT_PRESENT;
	case IOERR_BADADDRESS:
		return SENSE_BAD_LBA;
	case IOERR_UNITBUSY:
		return SENSE_NOT_READY;
	case TDERR_NoMem:
		return SENSE_NO_RESOURCES;
	default:
		return operation == TRANSFER_READ ? SENSE_READ_ERROR : SENSE_WRITE_ERROR;
	}
}

/* ---- dispatch ---------------------------------------------------------------- */

/* The commands emulated; anything else is invalid command operation code,
 * WRITE SAME included. */
static const struct CommandEntry commands[] = {
	{ .opcode = SCSI_TEST_UNIT_READY, .withoutMedium = FALSE, .handler = target_good },
	{ .opcode = SCSI_REQUEST_SENSE, .withoutMedium = TRUE, .handler = target_request_sense },
	{ .opcode = SCSI_READ_6, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_WRITE_6, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_INQUIRY, .withoutMedium = TRUE, .handler = target_inquiry },
	{ .opcode = SCSI_MODE_SENSE_6, .withoutMedium = FALSE, .handler = target_mode_sense_6 },
	{ .opcode = SCSI_START_STOP_UNIT, .withoutMedium = FALSE, .handler = target_good },
	{ .opcode = SCSI_PREVENT_ALLOW_REMOVAL, .withoutMedium = FALSE, .handler = target_good },
	{ .opcode = SCSI_READ_CAPACITY_10, .withoutMedium = FALSE, .handler = target_read_capacity_10 },
	{ .opcode = SCSI_READ_10, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_WRITE_10, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_WRITE_VERIFY_10, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_VERIFY_10, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_SYNCHRONIZE_CACHE_10, .withoutMedium = FALSE, .handler = target_synchronize_cache },
	{ .opcode = SCSI_UNMAP, .withoutMedium = FALSE, .handler = target_unmap },
	{ .opcode = SCSI_MODE_SENSE_10, .withoutMedium = FALSE, .handler = target_mode_sense_10 },
	{ .opcode = SCSI_READ_16, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_WRITE_16, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_WRITE_VERIFY_16, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_VERIFY_16, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_SYNCHRONIZE_CACHE_16, .withoutMedium = FALSE, .handler = target_synchronize_cache },
	{ .opcode = SCSI_SERVICE_ACTION_IN_16, .withoutMedium = FALSE, .handler = target_service_action_in },
	{ .opcode = SCSI_READ_12, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_WRITE_12, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_WRITE_VERIFY_12, .withoutMedium = FALSE, .handler = target_block_command },
	{ .opcode = SCSI_VERIFY_12, .withoutMedium = FALSE, .handler = target_block_command },
};

/**
 * command_entry() - Look up a command the target emulates.
 * @opcode: the CDB's operation code
 *
 * Return: its entry; NULL when it is not emulated
 */
static const struct CommandEntry *command_entry(UBYTE opcode)
{
	for (ULONG i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
		if (commands[i].opcode == opcode)
			return &commands[i];
	return NULL;
}

/**
 * ScsiTargetCommand() - Emulate an HD_SCSICMD.
 * @target:    the unit, as the host describes it now
 * @unitSense: the unit's sense data: REQUEST SENSE returns and clears it, a
 *             failure sets it
 * @io:        the request: io_Data is a struct SCSICmd, not NULL (the caller
 *             checks); io_Error is written. io_Length is not looked at, nor
 *             should a host: hdwrench.library (HDToolBox 3.9) sets it to the
 *             CDB's length
 * @transfer:  written in full on TARGET_TRANSFER
 *
 * Emulated: TEST UNIT READY, START STOP UNIT and PREVENT ALLOW MEDIUM REMOVAL
 * (nothing to do); REQUEST SENSE; INQUIRY, standard data and the VPD pages;
 * MODE SENSE (6) and (10), pages 3, 4 and 3Fh; READ CAPACITY (10) and (16);
 * READ, WRITE, WRITE AND VERIFY and VERIFY (6 for the first two, 10, 12, 16);
 * SYNCHRONIZE CACHE (10) and (16); UNMAP. A CDB shorter than its group code
 * says is invalid field in CDB; anything else is invalid command operation
 * code. With no medium only INQUIRY and REQUEST SENSE answer; the rest is NOT
 * READY, medium not present.
 *
 * scsi_CmdActual becomes the CDB length; scsi_Actual, scsi_SenseActual and
 * scsi_Status start at 0, io_Error at 0.
 *
 * Return: TARGET_DONE when the command finished here (ScsiTargetDone()): the
 * caller replies @io; TARGET_TRANSFER when @transfer is the host's to do, and
 * ScsiTargetDone() its to call once done
 */
enum ScsiOutcome ScsiTargetCommand(const struct ScsiTarget *target, enum ScsiSense *unitSense,
                                   struct IOStdReq *io, struct ScsiTransfer *transfer)
{
	struct SCSICmd *scsi = (struct SCSICmd *)io->io_Data;
	const struct Command command = {
		.target = target,
		.unitSense = unitSense,
		.io = io,
		.scsi = scsi,
		.cdb = (const UBYTE *)scsi->scsi_Command,
		.transfer = transfer,
	};
	scsi->scsi_Actual = 0;
	scsi->scsi_SenseActual = 0;
	scsi->scsi_CmdActual = scsi->scsi_CmdLength;
	scsi->scsi_Status = SCSI_STATUS_GOOD;
	io->io_Error = 0;

	if (!command.cdb || !scsi->scsi_CmdLength)
		return target_fail(&command, SENSE_BAD_OPCODE);

	const UBYTE opcode = command.cdb[0];
	if (scsi->scsi_CmdLength < target_cdb_length(opcode))
		return target_fail(&command, SENSE_BAD_FIELD);

	const struct CommandEntry *entry = command_entry(opcode);
	if (!entry)
		return target_fail(&command, SENSE_BAD_OPCODE);

	const BOOL present = (target->flags & TARGET_ONLINE) && target->blocks;
	if (!present && !entry->withoutMedium)
		return target_fail(&command, SENSE_NOT_PRESENT);
	return entry->handler(&command);
}

/**
 * field_set() - Copy a C string into a space-padded field.
 * @field:  the field, @length bytes; written in full
 * @length: its size
 * @text:   the string, cut at @length; NULL leaves all spaces
 */
static void field_set(char *field, ULONG length, const char *text)
{
	ULONG used = 0;
	while (text && used < length && text[used])
		used++;
	if (used)
		memcpy(field, text, used);
	memset(field + used, ' ', length - used);
}

/**
 * ScsiIdentitySet() - Fill an identity from C strings.
 * @identity: written in full
 * @vendor:   the T10 vendor identification, up to 8 characters
 * @product:  the product identification, up to 16
 * @revision: the product revision level, up to 4
 * @serial:   the unit serial number, up to 20; NULL or "" for none
 *
 * Each string is cut at its field's size and padded with spaces; NULL leaves
 * the field all spaces.
 */
void ScsiIdentitySet(struct ScsiIdentity *identity, const char *vendor, const char *product,
                     const char *revision, const char *serial)
{
	field_set(identity->vendor, sizeof(identity->vendor), vendor);
	field_set(identity->product, sizeof(identity->product), product);
	field_set(identity->revision, sizeof(identity->revision), revision);
	field_set(identity->serial, sizeof(identity->serial), serial);
}
