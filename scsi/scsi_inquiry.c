/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * scsi_inquiry.c — REQUEST SENSE and INQUIRY for the SCSI target,
 * with the VPD pages it offers.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#include "scsi_target_internal.h"

#define VPD_PAYLOAD_MAX     sizeof(struct SCSIBlockLimits)  /* the largest VPD page body */

/* A VPD page the target offers. */
struct VpdPage
{
	UBYTE code;                 /* SCSI_VPD_* */
	BOOL (*offered)(const struct ScsiTarget *target);   /* NULL: by every target */
	UWORD (*build)(const struct ScsiTarget *target, UBYTE *payload);    /* body after the header;
	                                                                       returns its bytes */
};


/**
 * target_request_sense() - Return the unit's sense data and clear it.
 * @command: the command
 *
 * Fixed format only: DESC set is invalid field in CDB.
 *
 * Return: TARGET_DONE
 */
enum ScsiOutcome target_request_sense(const struct Command *command)
{
	const struct SCSICdbRequestSense *request = (const struct SCSICdbRequestSense *)command->cdb;
	if (request->flags & SCSI_REQUEST_SENSE_DESC)
		return target_fail(command, SENSE_BAD_FIELD);
	struct SCSISense data;
	target_sense_build(&data, *command->unitSense);
	target_respond(command->scsi, &data, sizeof(data), request->allocationLength);
	*command->unitSense = SENSE_NONE;
	return TARGET_DONE;
}

/**
 * serial_offered() - Tell whether a target has a serial number.
 * @target: the unit
 *
 * Return: TRUE when its identity's serial is not all spaces
 */
static BOOL serial_offered(const struct ScsiTarget *target)
{
	for (ULONG i = 0; i < sizeof(target->identity->serial); i++)
		if (target->identity->serial[i] != ' ')
			return TRUE;
	return FALSE;
}

/**
 * vpd_serial() - Build the unit serial number page's body.
 * @target:  the unit, with a serial number
 * @payload: written
 *
 * Return: the bytes built
 */
static UWORD vpd_serial(const struct ScsiTarget *target, UBYTE *payload)
{
	memcpy(payload, target->identity->serial, sizeof(target->identity->serial));
	return sizeof(target->identity->serial);
}

/**
 * vpd_identification() - Build the device identification page's body.
 * @target:  the unit
 * @payload: written
 *
 * One T10 vendor ID based designator of the logical unit: the vendor, the
 * product, and the serial number when there is one.
 *
 * Return: the bytes built
 */
static UWORD vpd_identification(const struct ScsiTarget *target, UBYTE *payload)
{
	const struct ScsiIdentity *identity = target->identity;
	UBYTE *designator = payload + sizeof(struct SCSIDesignator);
	UWORD length = 0;
	memcpy(designator + length, identity->vendor, sizeof(identity->vendor));
	length += sizeof(identity->vendor);
	memcpy(designator + length, identity->product, sizeof(identity->product));
	length += sizeof(identity->product);
	if (serial_offered(target))
	{
		memcpy(designator + length, identity->serial, sizeof(identity->serial));
		length += sizeof(identity->serial);
	}
	struct SCSIDesignator header = {
		.codeSet = SCSI_CODE_SET_ASCII,
		.type = SCSI_DESIGNATOR_T10,
		.length = (UBYTE)length,
	};
	memcpy(payload, &header, sizeof(header));
	return (UWORD)(sizeof(header) + length);
}

/**
 * vpd_block_limits() - Build the block limits page's body.
 * @target:  the unit
 * @payload: written
 *
 * No maximum transfer length: the hosts split what their hardware cannot take
 * in one. The optimal transfer length is the host's preference; the UNMAP
 * limits are its descriptor count, with any number of blocks in each.
 *
 * Return: the bytes built
 */
static UWORD vpd_block_limits(const struct ScsiTarget *target, UBYTE *payload)
{
	struct SCSIBlockLimits limits;
	memset(&limits, 0, sizeof(limits));
	limits.optimalTransfer = target->optimalTransfer;
	if (target_unmap_offered(target))
	{
		limits.maxUnmapBlocks = SCSI_BLOCKS_NO_LIMIT;
		limits.maxUnmapDescriptors = target->unmapDescriptors;
	}
	memcpy(payload, &limits, sizeof(limits));
	return sizeof(limits);
}

/**
 * vpd_provisioning() - Build the logical block provisioning page's body.
 * @target:  the unit, taking UNMAP
 * @payload: written
 *
 * UNMAP offered (LBPU); thin provisioned for a TARGET_THIN_PROVISIONED target,
 * else resource provisioned, which an SSD is: deallocating frees flash, never
 * the room a block needs.
 *
 * Return: the bytes built
 */
static UWORD vpd_provisioning(const struct ScsiTarget *target, UBYTE *payload)
{
	struct SCSIProvisioning provisioning;
	memset(&provisioning, 0, sizeof(provisioning));
	provisioning.flags = SCSI_PROVISIONING_LBPU;
	provisioning.type = (target->flags & TARGET_THIN_PROVISIONED) ? SCSI_PROVISIONING_THIN : SCSI_PROVISIONING_RESOURCE;
	memcpy(payload, &provisioning, sizeof(provisioning));
	return sizeof(provisioning);
}

static UWORD vpd_supported(const struct ScsiTarget *target, UBYTE *payload);

/* The VPD pages, in ascending order of their codes as page 0 lists them. */
static const struct VpdPage vpd_pages[] = {
	{ .code = SCSI_VPD_SUPPORTED, .offered = NULL, .build = vpd_supported },
	{ .code = SCSI_VPD_SERIAL, .offered = serial_offered, .build = vpd_serial },
	{ .code = SCSI_VPD_IDENTIFICATION, .offered = NULL, .build = vpd_identification },
	{ .code = SCSI_VPD_BLOCK_LIMITS, .offered = NULL, .build = vpd_block_limits },
	{ .code = SCSI_VPD_PROVISIONING, .offered = target_unmap_offered, .build = vpd_provisioning },
};

/**
 * vpd_page() - Look up a VPD page a target offers.
 * @target: the unit
 * @code:   the page code
 *
 * Return: the page; NULL when the target does not offer it
 */
static const struct VpdPage *vpd_page(const struct ScsiTarget *target, UBYTE code)
{
	for (ULONG i = 0; i < sizeof(vpd_pages) / sizeof(vpd_pages[0]); i++)
		if (vpd_pages[i].code == code && (!vpd_pages[i].offered || vpd_pages[i].offered(target)))
			return &vpd_pages[i];
	return NULL;
}

/**
 * vpd_supported() - Build the supported VPD pages page's body.
 * @target:  the unit
 * @payload: written
 *
 * Return: the bytes built: one code for each page @target offers
 */
static UWORD vpd_supported(const struct ScsiTarget *target, UBYTE *payload)
{
	UWORD count = 0;
	for (ULONG i = 0; i < sizeof(vpd_pages) / sizeof(vpd_pages[0]); i++)
		if (vpd_page(target, vpd_pages[i].code))
			payload[count++] = vpd_pages[i].code;
	return count;
}

/**
 * inquiry_vpd() - Return a VPD page.
 * @command: the command, an INQUIRY with EVPD
 *
 * Return: TARGET_DONE; invalid field in CDB for a page the target does not
 * offer
 */
static enum ScsiOutcome inquiry_vpd(const struct Command *command)
{
	const struct SCSICdbInquiry *request = (const struct SCSICdbInquiry *)command->cdb;
	const struct VpdPage *page = vpd_page(command->target, request->pageCode);
	if (!page)
		return target_fail(command, SENSE_BAD_FIELD);

	struct
	{
		struct SCSIVpdHeader header;    /* the page's code and length */
		UBYTE payload[VPD_PAYLOAD_MAX]; /* its body */
	} __attribute__((packed)) data;
	UWORD length = page->build(command->target, data.payload);
	data.header.deviceType = SCSI_TYPE_DIRECT_ACCESS;
	data.header.pageCode = page->code;
	data.header.pageLength = length;
	target_respond(command->scsi, &data, (ULONG)sizeof(data.header) + length, request->allocationLength);
	return TARGET_DONE;
}

/**
 * target_inquiry() - Return standard INQUIRY data or a VPD page.
 * @command: the command
 *
 * Standard data: a direct-access device of SPC-3, RMB for a removable medium,
 * the identity's strings. Without EVPD the page code must be 0.
 *
 * Return: TARGET_DONE
 */
enum ScsiOutcome target_inquiry(const struct Command *command)
{
	const struct SCSICdbInquiry *request = (const struct SCSICdbInquiry *)command->cdb;
	if (request->flags & SCSI_INQUIRY_EVPD)
		return inquiry_vpd(command);

	if (request->pageCode)
		return target_fail(command, SENSE_BAD_FIELD);

	const struct ScsiIdentity *identity = command->target->identity;
	struct SCSIInquiry data;
	memset(&data, 0, sizeof(data));
	data.deviceType = SCSI_TYPE_DIRECT_ACCESS;
	data.removable = (command->target->flags & TARGET_REMOVABLE) ? SCSI_INQUIRY_RMB : 0;
	data.version = SCSI_VERSION_SPC3;
	data.responseFormat = SCSI_INQUIRY_FORMAT;
	data.additionalLength = (UBYTE)(sizeof(data) - offsetof(struct SCSIInquiry, flags));
	memcpy(data.vendor, identity->vendor, sizeof(data.vendor));
	memcpy(data.product, identity->product, sizeof(data.product));
	memcpy(data.revision, identity->revision, sizeof(data.revision));
	target_respond(command->scsi, &data, sizeof(data), request->allocationLength);
	return TARGET_DONE;
}
