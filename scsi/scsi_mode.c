/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * scsi_mode.c — MODE SENSE and READ CAPACITY for the SCSI target: the
 * block descriptor, the format and geometry pages, and the capacity with PMI.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#include "scsi_target_internal.h"

#define CAPACITY_10_MAX     ((ULONG)0xFFFFFFFF)     /* READ CAPACITY(10)'s "ask (16)" */
#define BLOCKS_32_MAX       ((ULONG)0xFFFFFFFF)     /* a block descriptor's "more" */
#define MODE_PAGES_MAX      (sizeof(struct SCSIFormatPage) + sizeof(struct SCSIGeometryPage))

/* The data MODE SENSE returns after its header. */
struct ModeData
{
	struct SCSIBlockDescriptor descriptor;  /* without DBD only */
	UBYTE pages[MODE_PAGES_MAX];            /* the pages asked for */
} __attribute__((packed));


/**
 * target_geometry() - Find the geometry a target reports.
 * @target: the unit, with a medium
 * @chs:    written
 *
 * The host's, when it gives one (a device's own exact geometry); else the
 * shared rule's for the medium (ChsFromBlocks()).
 */
static void target_geometry(const struct ScsiTarget *target, struct ChsGeometry *chs)
{
	if (target->geometry)
		*chs = *target->geometry;
	else
		ChsFromBlocks(target->blocks, 1UL << target->blockShift, chs);
}

/**
 * format_page() - Build mode page 3, format device.
 * @chs:       the geometry
 * @blockSize: bytes per block
 * @values:    FALSE for changeable values: every parameter zero
 * @page:      written: room for a SCSIFormatPage
 *
 * Sectors per track and bytes per block; the rest is zero.
 *
 * Return: the bytes built
 */
static ULONG format_page(const struct ChsGeometry *chs, ULONG blockSize, BOOL values, UBYTE *page)
{
	struct SCSIFormatPage format;
	memset(&format, 0, sizeof(format));
	format.header.code = SCSI_PAGE_FORMAT;
	format.header.length = sizeof(format) - sizeof(format.header);
	if (values)
	{
		format.sectorsPerTrack = chs->sectors;
		format.bytesPerSector = (UWORD)blockSize;
	}
	memcpy(page, &format, sizeof(format));
	return sizeof(format);
}

/**
 * geometry_page() - Build mode page 4, rigid disk geometry.
 * @chs:    the geometry
 * @values: FALSE for changeable values: every parameter zero
 * @page:   written: room for a SCSIGeometryPage
 *
 * Cylinders and heads; the rest is zero.
 *
 * Return: the bytes built
 */
static ULONG geometry_page(const struct ChsGeometry *chs, BOOL values, UBYTE *page)
{
	struct SCSIGeometryPage rigid;
	memset(&rigid, 0, sizeof(rigid));
	rigid.header.code = SCSI_PAGE_GEOMETRY;
	rigid.header.length = sizeof(rigid) - sizeof(rigid.header);
	if (values)
	{
		rigid.cylindersHigh = (UBYTE)(chs->cylinders >> 16);
		rigid.cylinders = (UWORD)chs->cylinders;
		rigid.heads = chs->heads;
	}
	memcpy(page, &rigid, sizeof(rigid));
	return sizeof(rigid);
}

/**
 * mode_pages() - Build the mode pages a MODE SENSE asks for.
 * @target:  the unit, whose geometry (target_geometry()) the pages give
 * @code:    the page code: SCSI_PAGE_FORMAT, SCSI_PAGE_GEOMETRY or SCSI_PAGE_ALL
 * @control: SCSI_MODE_CURRENT, SCSI_MODE_DEFAULT (the same values) or
 *           SCSI_MODE_CHANGEABLE (none: every parameter zero)
 * @pages:   written: room for MODE_PAGES_MAX bytes
 *
 * Return: the bytes built
 */
static ULONG mode_pages(const struct ScsiTarget *target, UBYTE code, UBYTE control, UBYTE *pages)
{
	const ULONG blockSize = 1UL << target->blockShift;
	struct ChsGeometry chs;
	target_geometry(target, &chs);
	const BOOL values = control != SCSI_MODE_CHANGEABLE;
	ULONG length = 0;

	if (code == SCSI_PAGE_FORMAT || code == SCSI_PAGE_ALL)
		length += format_page(&chs, blockSize, values, pages + length);
	if (code == SCSI_PAGE_GEOMETRY || code == SCSI_PAGE_ALL)
		length += geometry_page(&chs, values, pages + length);
	return length;
}

/**
 * mode_check() - Check what a MODE SENSE asks for.
 * @code:    the page code
 * @control: the page control (SCSI_MODE_CONTROL)
 * @subpage: the subpage code
 *
 * Return: SENSE_NONE for pages 3, 4 or 3Fh, subpage 0 or FFh with 3Fh, any
 * values but saved ones; saving parameters not supported for saved values;
 * invalid field in CDB for anything else
 */
static enum ScsiSense mode_check(UBYTE code, UBYTE control, UBYTE subpage)
{
	if (control == SCSI_MODE_SAVED)
		return SENSE_SAVING_UNSUPPORTED;
	if (code != SCSI_PAGE_FORMAT && code != SCSI_PAGE_GEOMETRY && code != SCSI_PAGE_ALL)
		return SENSE_BAD_FIELD;
	if (subpage != 0 && !(code == SCSI_PAGE_ALL && subpage == SCSI_MODE_SUBPAGES_ALL))
		return SENSE_BAD_FIELD;
	return SENSE_NONE;
}

/**
 * mode_data() - Build what MODE SENSE returns after its header.
 * @command: the command, MODE SENSE (6) or (10)
 * @flags:   the CDB's flags byte (SCSI_MODE_DBD)
 * @page:    the CDB's page byte: page control and page code
 * @subpage: the CDB's subpage code
 * @data:    written
 * @length:  written on TRUE: the bytes of @data built
 *
 * The short block descriptor unless DBD is set, then pages 3 and 4, or both for
 * 3Fh; subpage 0, or FFh with 3Fh. Saved values are not offered.
 *
 * Return: TRUE on success; FALSE with the command failed: saving parameters
 * not supported for saved values, invalid field in CDB for any other page or
 * subpage
 */
static BOOL mode_data(const struct Command *command, UBYTE flags, UBYTE page, UBYTE subpage,
                      struct ModeData *data, ULONG *length)
{
	const UBYTE code = page & SCSI_MODE_PAGE_CODE;
	const UBYTE control = page & SCSI_MODE_CONTROL;
	enum ScsiSense sense = mode_check(code, control, subpage);
	if (sense != SENSE_NONE)
	{
		target_fail(command, sense);
		return FALSE;
	}
	const struct ScsiTarget *target = command->target;
	ULONG used = 0;
	if (!(flags & SCSI_MODE_DBD))
	{
		const ULONG blockLength = 1UL << target->blockShift;
		data->descriptor.blocks = target->blocks > BLOCKS_32_MAX ? BLOCKS_32_MAX : (ULONG)target->blocks;
		data->descriptor.reserved = 0;
		data->descriptor.blockLengthHigh = (UBYTE)(blockLength >> 16);
		data->descriptor.blockLength = (UWORD)blockLength;
		used = sizeof(data->descriptor);
	}
	*length = used + mode_pages(target, code, control, (UBYTE *)data + used);
	return TRUE;
}

/**
 * device_specific() - Give a MODE SENSE header's device-specific parameter.
 * @target: the unit
 *
 * Return: SCSI_MODE_WP for a write-protected unit, else 0
 */
static UBYTE device_specific(const struct ScsiTarget *target)
{
	return (target->flags & TARGET_WRITE_PROTECTED) ? SCSI_MODE_WP : 0;
}

/**
 * target_mode_sense_6() - Answer MODE SENSE(6).
 * @command: the command
 *
 * Return: TARGET_DONE
 */
enum ScsiOutcome target_mode_sense_6(const struct Command *command)
{
	const struct SCSICdbModeSense6 *request = (const struct SCSICdbModeSense6 *)command->cdb;
	struct
	{
		struct SCSIModeHeader6 header;  /* the mode parameter header */
		struct ModeData body;           /* the block descriptor and pages */
	} __attribute__((packed)) data;

	ULONG length;
	if (!mode_data(command, request->flags, request->page, request->subpage, &data.body, &length))
		return TARGET_DONE;

	data.header.dataLength = (UBYTE)(sizeof(data.header) - sizeof(data.header.dataLength) + length);
	data.header.mediumType = 0;
	data.header.deviceSpecific = device_specific(command->target);
	data.header.descriptorsLength = (request->flags & SCSI_MODE_DBD) ? 0 : (UBYTE)sizeof(struct SCSIBlockDescriptor);
	target_respond(command->scsi, &data, (ULONG)sizeof(data.header) + length, request->allocationLength);
	return TARGET_DONE;
}

/**
 * target_mode_sense_10() - Answer MODE SENSE(10).
 * @command: the command
 *
 * Short block descriptors only: LLBAA is ignored.
 *
 * Return: TARGET_DONE
 */
enum ScsiOutcome target_mode_sense_10(const struct Command *command)
{
	const struct SCSICdbModeSense10 *request = (const struct SCSICdbModeSense10 *)command->cdb;
	struct
	{
		struct SCSIModeHeader10 header; /* the mode parameter header */
		struct ModeData body;           /* the block descriptor and pages */
	} __attribute__((packed)) data;

	ULONG length;
	if (!mode_data(command, request->flags, request->page, request->subpage, &data.body, &length))
		return TARGET_DONE;

	memset(&data.header, 0, sizeof(data.header));
	data.header.dataLength = (UWORD)(sizeof(data.header) - sizeof(data.header.dataLength) + length);
	data.header.deviceSpecific = device_specific(command->target);
	data.header.descriptorsLength = (request->flags & SCSI_MODE_DBD) ? 0 : (UWORD)sizeof(struct SCSIBlockDescriptor);
	target_respond(command->scsi, &data, (ULONG)sizeof(data.header) + length, request->allocationLength);
	return TARGET_DONE;
}

/**
 * capacity_last() - Find the block a READ CAPACITY returns.
 * @target: the unit, with a medium
 * @pmi:    the CDB's PMI bit (SCSI_READ_CAPACITY_PMI)
 * @lba:    the CDB's LBA
 * @last:   written on success
 *
 * Without PMI the LBA must be 0, and the answer is the medium's last block.
 * With PMI, SBC-2 asks for the last block after @lba before a substantial
 * delay, which HDToolBox reads as the last block of the track holding @lba
 * (NDK HDToolBox release notes): that is the answer, the track laid out as
 * target_geometry() says, cut at the medium's last block.
 *
 * Return: SENSE_NONE on success; invalid field in CDB for an LBA without PMI,
 * LBA out of range for one past the medium
 */
static enum ScsiSense capacity_last(const struct ScsiTarget *target, BOOL pmi, uint64_t lba, uint64_t *last)
{
	const uint64_t mediumLast = target->blocks - 1;
	if (!pmi)
	{
		*last = mediumLast;
		return lba ? SENSE_BAD_FIELD : SENSE_NONE;
	}

	if (lba > mediumLast)
		return SENSE_BAD_LBA;

	struct ChsGeometry chs;
	target_geometry(target, &chs);
	uint64_t trackEnd = (lba / chs.sectors + 1) * chs.sectors - 1;
	*last = trackEnd < mediumLast ? trackEnd : mediumLast;
	return SENSE_NONE;
}

/**
 * target_read_capacity_10() - Answer READ CAPACITY(10).
 * @command: the command
 *
 * A last block past 32 bits is CAPACITY_10_MAX, which sends the client to
 * READ CAPACITY(16).
 *
 * Return: TARGET_DONE
 */
enum ScsiOutcome target_read_capacity_10(const struct Command *command)
{
	const struct SCSICdbReadCapacity10 *request = (const struct SCSICdbReadCapacity10 *)command->cdb;
	uint64_t last;
	enum ScsiSense sense = capacity_last(command->target, (request->pmi & SCSI_READ_CAPACITY_PMI) != 0,
	                                     request->lba, &last);
	if (sense != SENSE_NONE)
		return target_fail(command, sense);

	struct SCSICapacity10 data;
	data.lastBlock = last > CAPACITY_10_MAX ? CAPACITY_10_MAX : (ULONG)last;
	data.blockLength = 1UL << command->target->blockShift;
	target_respond(command->scsi, &data, sizeof(data), sizeof(data));
	return TARGET_DONE;
}

/**
 * target_service_action_in() - Answer SERVICE ACTION IN(16): READ CAPACITY(16).
 * @command: the command
 *
 * LBPME is set for a target that takes UNMAP. Any other service action is
 * invalid field in CDB.
 *
 * Return: TARGET_DONE
 */
enum ScsiOutcome target_service_action_in(const struct Command *command)
{
	const struct SCSICdbServiceAction16 *request = (const struct SCSICdbServiceAction16 *)command->cdb;
	if ((request->serviceAction & SCSI_SERVICE_ACTION) != SCSI_READ_CAPACITY_16)
		return target_fail(command, SENSE_BAD_FIELD);

	uint64_t last;
	enum ScsiSense sense = capacity_last(command->target, (request->flags & SCSI_READ_CAPACITY_PMI) != 0,
	                                     request->lba, &last);
	if (sense != SENSE_NONE)
		return target_fail(command, sense);

	struct SCSICapacity16 data;
	memset(&data, 0, sizeof(data));
	data.lastBlock = last;
	data.blockLength = 1UL << command->target->blockShift;
	data.lowestAligned = target_unmap_offered(command->target) ? SCSI_CAPACITY_LBPME : 0;
	target_respond(command->scsi, &data, sizeof(data), request->allocationLength);
	return TARGET_DONE;
}
