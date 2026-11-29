/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * test_scsi_target.c — the SCSI target emulation: every command's outcome
 * (scsi_Actual, scsi_Status, the autosense data, io_Error, the unit's sense),
 * the block operations it hands to the host and their completion, and the wire
 * offsets the partitioning tools read.
 *
 * CDBs are built and responses read through scsi_wire.h's structures, so the
 * checks hold in either byte order; the offsets are checked apart, and on the
 * 68k the structures are the wire.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#include "check.h"
#include "scsi_target.h"
#include "chs_geometry.h"

#include <exec/errors.h>
#include <devices/trackdisk.h>
#include <stddef.h>
#include <string.h>

#define BLOCK_SHIFT         9
#define BLOCK_SIZE          (1UL << BLOCK_SHIFT)
#define DATA_SIZE           8192        /* the client's buffer */
#define SENSE_SIZE          32          /* the client's sense buffer, more than fixed sense data */
#define MEDIUM_BLOCKS       500118192   /* a WD SN740 */
#define LARGE_BLOCKS        7814037168ULL   /* past 32 bits */
#define UNMAP_DESCRIPTORS   4           /* the test target's UNMAP descriptor limit */
#define OPTIMAL_TRANSFER    256         /* its preferred transfer, blocks */
#define HDWRENCH_FLAGS      (SCSIF_READ | SCSIF_AUTOSENSE)  /* what hdwrench sends a block read with */

/* What the tools read at fixed offsets, checked apart from the byte order. */
_Static_assert(offsetof(struct SCSISense, key) == 2, "sense key at byte 2");
_Static_assert(offsetof(struct SCSISense, asc) == 12, "ASC at byte 12");
_Static_assert(offsetof(struct SCSISense, ascq) == 13, "ASCQ at byte 13");
_Static_assert(offsetof(struct SCSIGeometryPage, cylindersHigh) == 2, "page 4 cylinders at bytes 2-4");
_Static_assert(offsetof(struct SCSIGeometryPage, heads) == 5, "page 4 heads at byte 5");
_Static_assert(offsetof(struct SCSIFormatPage, sectorsPerTrack) == 10, "page 3 sectors at bytes 10-11");
_Static_assert(offsetof(struct SCSIFormatPage, bytesPerSector) == 12, "page 3 block size at bytes 12-13");
_Static_assert(offsetof(struct SCSIInquiry, vendor) == 8, "INQUIRY vendor at byte 8");
_Static_assert(offsetof(struct SCSIInquiry, product) == 16, "INQUIRY product at byte 16");
_Static_assert(offsetof(struct SCSIInquiry, revision) == 32, "INQUIRY revision at byte 32");
_Static_assert(offsetof(struct SCSIBlockLimits, maxUnmapDescriptors) == 24 - sizeof(struct SCSIVpdHeader),
               "B0 maximum unmap descriptor count at page byte 24");
_Static_assert(offsetof(struct SCSICapacity16, lowestAligned) == 14, "LBPME in byte 14");

/* One command's world: the target, the client's request and its buffers. */
struct Fixture
{
	struct ScsiIdentity identity;   /* the target's INQUIRY strings */
	struct ScsiTarget target;       /* the unit */
	enum ScsiSense unitSense;       /* its REQUEST SENSE data */
	struct IOStdReq io;             /* the client's request */
	struct SCSICmd scsi;            /* its io_Data */
	UBYTE cdb[16];                  /* scsi_Command */
	UBYTE data[DATA_SIZE];          /* scsi_Data */
	UBYTE sense[SENSE_SIZE];        /* scsi_SenseData */
	struct ScsiTransfer transfer;   /* what TARGET_TRANSFER hands back */
};

static struct Fixture fixture;

/**
 * fixture_init() - Set up a target and a clean request.
 * @blocks: the medium's size
 * @flags:  TARGET_* for the target
 *
 * A 512-byte block target with UNMAP, a serial number and an optimal transfer;
 * the sense buffer and data buffer filled with a pattern a missing write shows.
 */
static void fixture_init(uint64_t blocks, UBYTE flags)
{
	struct Fixture *f = &fixture;
	memset(f, 0, sizeof(*f));
	ScsiIdentitySet(&f->identity, "NVMe", "WD PC SN740 SDDPNQD-256G", "7311", "22465C807146");
	f->target.blocks = blocks;
	f->target.identity = &f->identity;
	f->target.optimalTransfer = OPTIMAL_TRANSFER;
	f->target.unmapDescriptors = UNMAP_DESCRIPTORS;
	f->target.blockShift = BLOCK_SHIFT;
	f->target.flags = flags;
	f->unitSense = SENSE_NONE;
	memset(f->data, 0xA5, sizeof(f->data));
	memset(f->sense, 0xA5, sizeof(f->sense));
}

/**
 * run_io_length() - Send the CDB in fixture.cdb to the target, with an io_Length.
 * @cdbLength:  scsi_CmdLength
 * @dataLength: scsi_Length; 0 sends a NULL scsi_Data
 * @flags:      scsi_Flags
 * @ioLength:   io_Length: the SCSICmd's size, or what hdwrench.library sends
 *
 * Return: ScsiTargetCommand()'s outcome
 */
static enum ScsiOutcome run_io_length(UWORD cdbLength, ULONG dataLength, UBYTE flags, ULONG ioLength)
{
	struct Fixture *f = &fixture;
	f->scsi = (struct SCSICmd){
		.scsi_Data = dataLength ? (UWORD *)f->data : NULL,
		.scsi_Length = dataLength,
		.scsi_Actual = 0x12345678,
		.scsi_Command = f->cdb,
		.scsi_CmdLength = cdbLength,
		.scsi_Flags = flags,
		.scsi_Status = 0xEE,
		.scsi_SenseData = f->sense,
		.scsi_SenseLength = sizeof(f->sense),
		.scsi_SenseActual = 0x55,
	};
	f->io.io_Command = HD_SCSICMD;
	f->io.io_Data = &f->scsi;
	f->io.io_Length = ioLength;
	f->io.io_Error = 0x7F;
	return ScsiTargetCommand(&f->target, &f->unitSense, &f->io, &f->transfer);
}

/**
 * run() - Send the CDB in fixture.cdb to the target, io_Length the SCSICmd's size.
 * @cdbLength:  scsi_CmdLength
 * @dataLength: scsi_Length; 0 sends a NULL scsi_Data
 * @flags:      scsi_Flags
 *
 * Return: ScsiTargetCommand()'s outcome
 */
static enum ScsiOutcome run(UWORD cdbLength, ULONG dataLength, UBYTE flags)
{
	return run_io_length(cdbLength, dataLength, flags, sizeof(struct SCSICmd));
}

/**
 * cdb_set() - Put a CDB into fixture.cdb.
 * @cdb:    the CDB
 * @length: its size
 */
static void cdb_set(const void *cdb, ULONG length)
{
	memset(fixture.cdb, 0, sizeof(fixture.cdb));
	memcpy(fixture.cdb, cdb, length);
}

/**
 * expect_good() - Check that a command ended with GOOD status.
 * @what:   the case, for the message
 * @actual: the scsi_Actual expected
 */
static void expect_good(const char *what, ULONG actual)
{
	const struct Fixture *f = &fixture;
	CHECK(f->scsi.scsi_Status == SCSI_STATUS_GOOD && f->io.io_Error == 0 && f->scsi.scsi_SenseActual == 0 &&
	      f->scsi.scsi_Actual == actual && f->scsi.scsi_CmdActual == f->scsi.scsi_CmdLength,
	      "%s: status %u, io_Error %d, sense actual %u, actual %lu (expected %lu), cmd actual %u", what,
	      f->scsi.scsi_Status, f->io.io_Error, f->scsi.scsi_SenseActual, (unsigned long)f->scsi.scsi_Actual,
	      (unsigned long)actual, f->scsi.scsi_CmdActual);
}

/**
 * expect_check() - Check that a command ended with CHECK CONDITION.
 * @what:  the case
 * @sense: the sense data expected, in the autosense buffer and the unit
 */
static void expect_check(const char *what, enum ScsiSense sense)
{
	const struct Fixture *f = &fixture;
	const struct SCSISense *data = (const struct SCSISense *)f->sense;
	CHECK(f->scsi.scsi_Status == SCSI_STATUS_CHECK_CONDITION && f->io.io_Error == HFERR_BadStatus &&
	      f->scsi.scsi_Actual == 0 && f->unitSense == sense,
	      "%s: status %u, io_Error %d, actual %lu, unit sense %06lx (expected %06lx)", what, f->scsi.scsi_Status,
	      f->io.io_Error, (unsigned long)f->scsi.scsi_Actual, (unsigned long)f->unitSense, (unsigned long)sense);
	CHECK(f->scsi.scsi_SenseActual == sizeof(struct SCSISense) && data->responseCode == SCSI_SENSE_CURRENT &&
	      data->key == SCSI_SENSE_KEY(sense) && data->asc == SCSI_SENSE_ASC(sense) &&
	      data->ascq == SCSI_SENSE_ASCQ(sense) && data->additionalLength == 10,
	      "%s: sense actual %u, response %02x, %02x/%02x/%02x, additional %u", what, f->scsi.scsi_SenseActual,
	      data->responseCode, data->key, data->asc, data->ascq, data->additionalLength);
}

/**
 * rw10() - Put a 10-byte READ, WRITE, VERIFY or SYNCHRONIZE CACHE CDB in place.
 * @opcode: its operation code
 * @flags:  its flags byte
 * @lba:    the first block
 * @blocks: the count
 */
static void rw10(UBYTE opcode, UBYTE flags, ULONG lba, UWORD blocks)
{
	struct SCSICdb10 cdb;
	memset(&cdb, 0, sizeof(cdb));
	cdb.opcode = opcode;
	cdb.flags = flags;
	cdb.lba = lba;
	cdb.length = blocks;
	cdb_set(&cdb, sizeof(cdb));
}

/**
 * test_presence() - Check TEST UNIT READY, and the commands without a medium.
 */
static void test_presence(void)
{
	const UBYTE tur[6] = { SCSI_TEST_UNIT_READY };
	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	cdb_set(tur, sizeof(tur));
	CHECK(run(sizeof(tur), 0, SCSIF_AUTOSENSE) == TARGET_DONE, "TUR outcome");
	expect_good("TUR online", 0);

	fixture_init(MEDIUM_BLOCKS, 0);
	cdb_set(tur, sizeof(tur));
	run(sizeof(tur), 0, SCSIF_AUTOSENSE);
	expect_check("TUR offline", SENSE_NOT_PRESENT);

	fixture_init(0, TARGET_ONLINE);
	cdb_set(tur, sizeof(tur));
	run(sizeof(tur), 0, SCSIF_AUTOSENSE);
	expect_check("TUR with no blocks", SENSE_NOT_PRESENT);

	fixture_init(MEDIUM_BLOCKS, 0);
	rw10(SCSI_READ_10, 0, 0, 1);
	run(sizeof(struct SCSICdb10), BLOCK_SIZE, SCSIF_READ | SCSIF_AUTOSENSE);
	expect_check("READ offline", SENSE_NOT_PRESENT);
}

/**
 * test_request_sense() - Check that REQUEST SENSE returns the last failure and clears it.
 */
static void test_request_sense(void)
{
	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	const UBYTE bad[6] = { 0xFF };
	cdb_set(bad, sizeof(bad));
	run(sizeof(bad), 0, 0);
	CHECK(fixture.scsi.scsi_SenseActual == 0, "no autosense without SCSIF_AUTOSENSE: %u",
	      fixture.scsi.scsi_SenseActual);
	struct SCSICdbRequestSense request;
	memset(&request, 0, sizeof(request));
	request.opcode = SCSI_REQUEST_SENSE;
	request.allocationLength = sizeof(struct SCSISense);
	cdb_set(&request, sizeof(request));
	run(sizeof(request), DATA_SIZE, SCSIF_READ);
	expect_good("REQUEST SENSE", sizeof(struct SCSISense));
	const struct SCSISense *data = (const struct SCSISense *)fixture.data;
	CHECK(data->key == SCSI_KEY_ILLEGAL_REQUEST && data->asc == SCSI_SENSE_ASC(SENSE_BAD_OPCODE),
	      "REQUEST SENSE data: %02x/%02x", data->key, data->asc);
	CHECK(fixture.unitSense == SENSE_NONE, "REQUEST SENSE clears: %06lx", (unsigned long)fixture.unitSense);
	run(sizeof(request), DATA_SIZE, SCSIF_READ);
	CHECK(data->key == SCSI_KEY_NO_SENSE && data->asc == 0, "second REQUEST SENSE: %02x/%02x", data->key, data->asc);

	request.flags = SCSI_REQUEST_SENSE_DESC;
	cdb_set(&request, sizeof(request));
	run(sizeof(request), DATA_SIZE, SCSIF_READ | SCSIF_AUTOSENSE);
	expect_check("REQUEST SENSE descriptor format", SENSE_BAD_FIELD);

	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	cdb_set(bad, sizeof(bad));
	run(sizeof(bad), 0, 0);
	fixture.scsi.scsi_Flags = SCSIF_AUTOSENSE;
	fixture.scsi.scsi_SenseLength = 8;
	ScsiTargetDone(&fixture.unitSense, &fixture.io, SENSE_BAD_OPCODE);
	CHECK(fixture.scsi.scsi_SenseActual == 8 && fixture.sense[8] == 0xA5, "short sense buffer: %u, byte 8 %02x",
	      fixture.scsi.scsi_SenseActual, fixture.sense[8]);
}

/**
 * inquiry_cdb() - Put an INQUIRY CDB in place.
 * @evpd:       TRUE for a VPD page
 * @page:       its code
 * @allocation: the allocation length
 */
static void inquiry_cdb(BOOL evpd, UBYTE page, UWORD allocation)
{
	struct SCSICdbInquiry cdb;
	memset(&cdb, 0, sizeof(cdb));
	cdb.opcode = SCSI_INQUIRY;
	cdb.flags = evpd ? SCSI_INQUIRY_EVPD : 0;
	cdb.pageCode = page;
	cdb.allocationLength = allocation;
	cdb_set(&cdb, sizeof(cdb));
}

/**
 * test_inquiry() - Check standard INQUIRY data, its allocation length and RMB.
 */
static void test_inquiry(void)
{
	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE | TARGET_REMOVABLE);
	inquiry_cdb(FALSE, 0, 255);
	run(sizeof(struct SCSICdbInquiry), DATA_SIZE, SCSIF_READ);
	expect_good("INQUIRY", sizeof(struct SCSIInquiry));
	const struct SCSIInquiry *data = (const struct SCSIInquiry *)fixture.data;
	CHECK(data->deviceType == SCSI_TYPE_DIRECT_ACCESS && data->removable == SCSI_INQUIRY_RMB &&
	      data->version == SCSI_VERSION_SPC3 && data->responseFormat == SCSI_INQUIRY_FORMAT &&
	      data->additionalLength == 31, "INQUIRY header: type %u rmb %02x version %u format %u additional %u",
	      data->deviceType, data->removable, data->version, data->responseFormat, data->additionalLength);
	CHECK(memcmp(data->vendor, "NVMe    ", 8) == 0 && memcmp(data->product, "WD PC SN740 SDDP", 16) == 0 &&
	      memcmp(data->revision, "7311", 4) == 0, "INQUIRY strings");

	inquiry_cdb(FALSE, 0, 5);
	memset(fixture.data, 0xA5, sizeof(fixture.data));
	run(sizeof(struct SCSICdbInquiry), DATA_SIZE, SCSIF_READ);
	expect_good("INQUIRY, 5 bytes asked", 5);
	CHECK(fixture.data[5] == 0xA5, "INQUIRY stops at the allocation length: %02x", fixture.data[5]);

	inquiry_cdb(FALSE, 0, 255);
	run(sizeof(struct SCSICdbInquiry), 20, SCSIF_READ);
	expect_good("INQUIRY into a 20-byte buffer", 20);

	inquiry_cdb(FALSE, SCSI_VPD_SERIAL, 255);
	run(sizeof(struct SCSICdbInquiry), DATA_SIZE, SCSIF_READ | SCSIF_AUTOSENSE);
	expect_check("INQUIRY page code without EVPD", SENSE_BAD_FIELD);

	fixture_init(MEDIUM_BLOCKS, 0);
	inquiry_cdb(FALSE, 0, 255);
	run(sizeof(struct SCSICdbInquiry), DATA_SIZE, SCSIF_READ);
	expect_good("INQUIRY offline", sizeof(struct SCSIInquiry));
	CHECK(((const struct SCSIInquiry *)fixture.data)->removable == 0, "fixed medium: no RMB");
}

/**
 * vpd() - Ask for a VPD page.
 * @page: its code
 *
 * Return: the page's header in fixture.data
 */
static const struct SCSIVpdHeader *vpd(UBYTE page)
{
	inquiry_cdb(TRUE, page, 255);
	run(sizeof(struct SCSICdbInquiry), DATA_SIZE, SCSIF_READ | SCSIF_AUTOSENSE);
	return (const struct SCSIVpdHeader *)fixture.data;
}

/**
 * test_vpd() - Check the VPD pages, with and without a serial number and UNMAP, resource and
 *   thin provisioned.
 */
static void test_vpd(void)
{
	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	const struct SCSIVpdHeader *header = vpd(SCSI_VPD_SUPPORTED);
	const UBYTE all[] = { SCSI_VPD_SUPPORTED, SCSI_VPD_SERIAL, SCSI_VPD_IDENTIFICATION, SCSI_VPD_BLOCK_LIMITS,
	                      SCSI_VPD_PROVISIONING };
	expect_good("VPD 00", sizeof(*header) + sizeof(all));
	CHECK(header->pageCode == SCSI_VPD_SUPPORTED && header->pageLength == sizeof(all) &&
	      memcmp(header + 1, all, sizeof(all)) == 0, "VPD 00 lists every page: length %u", header->pageLength);

	header = vpd(SCSI_VPD_SERIAL);
	expect_good("VPD 80", sizeof(*header) + 20);
	CHECK(memcmp(header + 1, "22465C807146        ", 20) == 0, "VPD 80 serial");

	header = vpd(SCSI_VPD_IDENTIFICATION);
	const struct SCSIDesignator *designator = (const struct SCSIDesignator *)(header + 1);
	CHECK(header->pageLength == sizeof(*designator) + 8 + 16 + 20 && designator->codeSet == SCSI_CODE_SET_ASCII &&
	      designator->type == SCSI_DESIGNATOR_T10 && designator->length == 8 + 16 + 20 &&
	      memcmp(designator + 1, "NVMe    WD PC SN740 SDDP22465C807146", 36) == 0,
	      "VPD 83: length %u, designator %u", header->pageLength, designator->length);

	header = vpd(SCSI_VPD_BLOCK_LIMITS);
	const struct SCSIBlockLimits *limits = (const struct SCSIBlockLimits *)(header + 1);
	expect_good("VPD B0", sizeof(*header) + sizeof(*limits));
	CHECK(header->pageLength == 0x3C && limits->maxTransfer == 0 && limits->optimalTransfer == OPTIMAL_TRANSFER &&
	      limits->maxUnmapBlocks == SCSI_BLOCKS_NO_LIMIT && limits->maxUnmapDescriptors == UNMAP_DESCRIPTORS,
	      "VPD B0: length %u, max %lu, optimal %lu, unmap %lu x %lu", header->pageLength,
	      (unsigned long)limits->maxTransfer, (unsigned long)limits->optimalTransfer,
	      (unsigned long)limits->maxUnmapBlocks, (unsigned long)limits->maxUnmapDescriptors);

	header = vpd(SCSI_VPD_PROVISIONING);
	const struct SCSIProvisioning *provisioning = (const struct SCSIProvisioning *)(header + 1);
	CHECK(header->pageLength == 4 && provisioning->flags == SCSI_PROVISIONING_LBPU &&
	      provisioning->type == SCSI_PROVISIONING_RESOURCE, "VPD B2: resource provisioned, type %u",
	      provisioning->type);
	fixture.target.flags |= TARGET_THIN_PROVISIONED;
	provisioning = (const struct SCSIProvisioning *)(vpd(SCSI_VPD_PROVISIONING) + 1);
	CHECK(provisioning->flags == SCSI_PROVISIONING_LBPU && provisioning->type == SCSI_PROVISIONING_THIN,
	      "VPD B2: thin provisioned, type %u", provisioning->type);
	fixture.target.flags &= (UBYTE)~TARGET_THIN_PROVISIONED;

	vpd(0xB1);
	expect_check("VPD B1, not offered", SENSE_BAD_FIELD);

	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	fixture.target.unmapDescriptors = 0;
	ScsiIdentitySet(&fixture.identity, "VIRTUAL", "Virtual drive", "1.0", NULL);
	header = vpd(SCSI_VPD_SUPPORTED);
	const UBYTE some[] = { SCSI_VPD_SUPPORTED, SCSI_VPD_IDENTIFICATION, SCSI_VPD_BLOCK_LIMITS };
	CHECK(header->pageLength == sizeof(some) && memcmp(header + 1, some, sizeof(some)) == 0,
	      "VPD 00 without a serial or UNMAP: length %u", header->pageLength);
	vpd(SCSI_VPD_SERIAL);
	expect_check("VPD 80 without a serial", SENSE_BAD_FIELD);
	vpd(SCSI_VPD_PROVISIONING);
	expect_check("VPD B2 without UNMAP", SENSE_BAD_FIELD);
	header = vpd(SCSI_VPD_IDENTIFICATION);
	CHECK(((const struct SCSIDesignator *)(header + 1))->length == 8 + 16, "VPD 83 without a serial");
	limits = (const struct SCSIBlockLimits *)(vpd(SCSI_VPD_BLOCK_LIMITS) + 1);
	CHECK(limits->maxUnmapBlocks == 0 && limits->maxUnmapDescriptors == 0, "VPD B0 without UNMAP");
}

/**
 * mode_sense() - Send a MODE SENSE.
 * @ten:        TRUE for MODE SENSE(10)
 * @flags:      the CDB's flags (SCSI_MODE_DBD)
 * @page:       its page byte
 * @subpage:    its subpage
 * @allocation: its allocation length
 *
 * Return: the bytes before the first block descriptor or page
 */
static ULONG mode_sense(BOOL ten, UBYTE flags, UBYTE page, UBYTE subpage, UWORD allocation)
{
	if (ten)
	{
		struct SCSICdbModeSense10 cdb;
		memset(&cdb, 0, sizeof(cdb));
		cdb.opcode = SCSI_MODE_SENSE_10;
		cdb.flags = flags;
		cdb.page = page;
		cdb.subpage = subpage;
		cdb.allocationLength = allocation;
		cdb_set(&cdb, sizeof(cdb));
		run(sizeof(cdb), DATA_SIZE, SCSIF_READ | SCSIF_AUTOSENSE);
		return sizeof(struct SCSIModeHeader10);
	}
	struct SCSICdbModeSense6 cdb;
	memset(&cdb, 0, sizeof(cdb));
	cdb.opcode = SCSI_MODE_SENSE_6;
	cdb.flags = flags;
	cdb.page = page;
	cdb.subpage = subpage;
	cdb.allocationLength = (UBYTE)allocation;
	cdb_set(&cdb, sizeof(cdb));
	run(sizeof(cdb), DATA_SIZE, SCSIF_READ | SCSIF_AUTOSENSE);
	return sizeof(struct SCSIModeHeader6);
}

/**
 * check_geometry_pages() - Check pages 3 and 4 against the geometry rule.
 * @pages:  the first page
 * @values: FALSE for changeable values: every parameter zero
 * @what:   the case
 */
static void check_geometry_pages(const UBYTE *pages, BOOL values, const char *what)
{
	struct ChsGeometry chs;
	ChsFromBlocks(fixture.target.blocks, BLOCK_SIZE, &chs);
	const struct SCSIFormatPage *format = (const struct SCSIFormatPage *)pages;
	const struct SCSIGeometryPage *rigid = (const struct SCSIGeometryPage *)(format + 1);
	const ULONG cylinders = ((ULONG)rigid->cylindersHigh << 16) | rigid->cylinders;
	CHECK(format->header.code == SCSI_PAGE_FORMAT && format->header.length == 22 &&
	      rigid->header.code == SCSI_PAGE_GEOMETRY && rigid->header.length == 22, "%s: page headers", what);
	CHECK(format->sectorsPerTrack == (values ? chs.sectors : 0) &&
	      format->bytesPerSector == (values ? BLOCK_SIZE : 0) && rigid->heads == (values ? chs.heads : 0) &&
	      cylinders == (values ? chs.cylinders : 0), "%s: %lu x %u x %u", what, (unsigned long)cylinders,
	      rigid->heads, format->sectorsPerTrack);
}

/**
 * test_mode_sense() - Check MODE SENSE (6) and (10): pages, block descriptor, controls.
 */
static void test_mode_sense(void)
{
	for (BOOL ten = FALSE; ten <= TRUE; ten++)
	{
		const char *name = ten ? "MODE SENSE(10)" : "MODE SENSE(6)";
		fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE | TARGET_WRITE_PROTECTED);
		ULONG header = mode_sense(ten, 0, SCSI_PAGE_ALL, 0, 255);
		const ULONG all = header + sizeof(struct SCSIBlockDescriptor) + 2 * sizeof(struct SCSIFormatPage);
		expect_good(name, all);
		const UBYTE deviceSpecific = ten ? ((const struct SCSIModeHeader10 *)fixture.data)->deviceSpecific
		                                 : ((const struct SCSIModeHeader6 *)fixture.data)->deviceSpecific;
		const ULONG dataLength = ten ? ((const struct SCSIModeHeader10 *)fixture.data)->dataLength
		                             : ((const struct SCSIModeHeader6 *)fixture.data)->dataLength;
		CHECK(deviceSpecific == SCSI_MODE_WP && dataLength == all - (ten ? 2 : 1),
		      "%s header: WP %02x, data length %lu", name, deviceSpecific, (unsigned long)dataLength);
		const struct SCSIBlockDescriptor *descriptor = (const struct SCSIBlockDescriptor *)(fixture.data + header);
		CHECK(descriptor->blocks == MEDIUM_BLOCKS && descriptor->blockLengthHigh == 0 &&
		      descriptor->blockLength == BLOCK_SIZE, "%s block descriptor", name);
		check_geometry_pages(fixture.data + header + sizeof(*descriptor), TRUE, name);

		mode_sense(ten, SCSI_MODE_DBD, SCSI_PAGE_ALL | SCSI_MODE_CHANGEABLE, SCSI_MODE_SUBPAGES_ALL, 255);
		expect_good("changeable values, every subpage, no descriptor", header + 2 * sizeof(struct SCSIFormatPage));
		check_geometry_pages(fixture.data + header, FALSE, "changeable values");

		mode_sense(ten, SCSI_MODE_DBD, SCSI_PAGE_GEOMETRY, 0, 255);
		expect_good("page 4 alone", header + sizeof(struct SCSIGeometryPage));
		mode_sense(ten, SCSI_MODE_DBD, SCSI_PAGE_ALL, 0, 6);
		expect_good("allocation length 6", 6);
		mode_sense(ten, 0, SCSI_PAGE_ALL | SCSI_MODE_SAVED, 0, 255);
		expect_check("saved values", SENSE_SAVING_UNSUPPORTED);
		mode_sense(ten, 0, 0x08, 0, 255);
		expect_check("caching page", SENSE_BAD_FIELD);
		mode_sense(ten, 0, SCSI_PAGE_FORMAT, 1, 255);
		expect_check("subpage 1", SENSE_BAD_FIELD);
	}
	fixture_init(LARGE_BLOCKS, TARGET_ONLINE);
	ULONG header = mode_sense(FALSE, 0, SCSI_PAGE_ALL, 0, 255);
	const struct SCSIBlockDescriptor *descriptor = (const struct SCSIBlockDescriptor *)(fixture.data + header);
	CHECK(descriptor->blocks == 0xFFFFFFFF && ((const struct SCSIModeHeader6 *)fixture.data)->deviceSpecific == 0,
	      "past 32 bits: descriptor blocks %lu", (unsigned long)descriptor->blocks);
	check_geometry_pages(fixture.data + header + sizeof(*descriptor), TRUE, "past 32 bits");
}

/**
 * read_capacity_10() - Send READ CAPACITY(10).
 * @pmi: its PMI bit
 * @lba: its LBA
 *
 * Return: the data in fixture.data
 */
static const struct SCSICapacity10 *read_capacity_10(BOOL pmi, ULONG lba)
{
	struct SCSICdbReadCapacity10 cdb;
	memset(&cdb, 0, sizeof(cdb));
	cdb.opcode = SCSI_READ_CAPACITY_10;
	cdb.lba = lba;
	cdb.pmi = pmi ? SCSI_READ_CAPACITY_PMI : 0;
	cdb_set(&cdb, sizeof(cdb));
	run(sizeof(cdb), DATA_SIZE, SCSIF_READ | SCSIF_AUTOSENSE);
	return (const struct SCSICapacity10 *)fixture.data;
}

/**
 * read_capacity_16() - Send READ CAPACITY(16).
 * @pmi:    its PMI bit
 * @lba:    its LBA
 * @action: its service action
 *
 * Return: the data in fixture.data
 */
static const struct SCSICapacity16 *read_capacity_16(BOOL pmi, uint64_t lba, UBYTE action)
{
	struct SCSICdbServiceAction16 cdb;
	memset(&cdb, 0, sizeof(cdb));
	cdb.opcode = SCSI_SERVICE_ACTION_IN_16;
	cdb.serviceAction = action;
	cdb.lba = lba;
	cdb.allocationLength = sizeof(struct SCSICapacity16);
	cdb.flags = pmi ? SCSI_READ_CAPACITY_PMI : 0;
	cdb_set(&cdb, sizeof(cdb));
	run(sizeof(cdb), DATA_SIZE, SCSIF_READ | SCSIF_AUTOSENSE);
	return (const struct SCSICapacity16 *)fixture.data;
}

/**
 * test_read_capacity() - Check READ CAPACITY (10) and (16), PMI included.
 */
static void test_read_capacity(void)
{
	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	struct ChsGeometry chs;
	ChsFromBlocks(MEDIUM_BLOCKS, BLOCK_SIZE, &chs);
	const struct SCSICapacity10 *data = read_capacity_10(FALSE, 0);
	expect_good("READ CAPACITY(10)", sizeof(*data));
	CHECK(data->lastBlock == MEDIUM_BLOCKS - 1 && data->blockLength == BLOCK_SIZE, "last %lu, length %lu",
	      (unsigned long)data->lastBlock, (unsigned long)data->blockLength);
	data = read_capacity_10(TRUE, 0);
	CHECK(data->lastBlock == chs.sectors - 1u, "PMI at 0: track end %lu, %u sectors", (unsigned long)data->lastBlock,
	      chs.sectors);
	data = read_capacity_10(TRUE, chs.sectors + 5u);
	CHECK(data->lastBlock == 2u * chs.sectors - 1u, "PMI in track 1: %lu", (unsigned long)data->lastBlock);
	data = read_capacity_10(TRUE, MEDIUM_BLOCKS - 1);
	CHECK(data->lastBlock == MEDIUM_BLOCKS - 1, "PMI at the last block: %lu", (unsigned long)data->lastBlock);
	read_capacity_10(TRUE, MEDIUM_BLOCKS);
	expect_check("PMI past the medium", SENSE_BAD_LBA);
	read_capacity_10(FALSE, 1);
	expect_check("LBA without PMI", SENSE_BAD_FIELD);

	const struct SCSICapacity16 *data16 = read_capacity_16(FALSE, 0, SCSI_READ_CAPACITY_16);
	expect_good("READ CAPACITY(16)", sizeof(*data16));
	CHECK(data16->lastBlock == MEDIUM_BLOCKS - 1 && data16->blockLength == BLOCK_SIZE &&
	      data16->lowestAligned == SCSI_CAPACITY_LBPME, "READ CAPACITY(16): LBPME %04x", data16->lowestAligned);
	read_capacity_16(FALSE, 0, 0x11);
	expect_check("another service action", SENSE_BAD_FIELD);

	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	const struct ChsGeometry own = { .cylinders = 31130, .heads = 255, .sectors = 63 };
	fixture.target.geometry = &own;
	data = read_capacity_10(TRUE, 100);
	CHECK(data->lastBlock == 125, "PMI with the host's geometry: track of 63 ends at %lu", (unsigned long)data->lastBlock);
	ULONG header = mode_sense(FALSE, SCSI_MODE_DBD, SCSI_PAGE_ALL, 0, 255);
	const struct SCSIGeometryPage *rigid = (const struct SCSIGeometryPage *)(fixture.data + header +
	                                                                       sizeof(struct SCSIFormatPage));
	CHECK(rigid->heads == 255 && rigid->cylinders == (UWORD)31130 && rigid->cylindersHigh == 0,
	      "mode page 4 with the host's geometry: %u heads", rigid->heads);

	fixture_init(LARGE_BLOCKS, TARGET_ONLINE);
	fixture.target.unmapDescriptors = 0;
	data = read_capacity_10(FALSE, 0);
	CHECK(data->lastBlock == 0xFFFFFFFF, "past 32 bits: (10) says ask (16): %lu", (unsigned long)data->lastBlock);
	data16 = read_capacity_16(FALSE, 0, SCSI_READ_CAPACITY_16);
	CHECK(data16->lastBlock == LARGE_BLOCKS - 1 && data16->lowestAligned == 0, "past 32 bits: (16) %s, LBPME %04x",
	      check_u64(data16->lastBlock), data16->lowestAligned);
}

/**
 * expect_transfer() - Check a drafted block operation.
 * @what:      the case
 * @operation: the operation expected
 * @lba:       its first block
 * @blocks:    its count
 */
static void expect_transfer(const char *what, enum ScsiOperation operation, uint64_t lba, ULONG blocks)
{
	const struct ScsiTransfer *transfer = &fixture.transfer;
	CHECK(transfer->operation == operation && transfer->lba == lba && transfer->blocks == blocks &&
	      transfer->data == fixture.data && fixture.scsi.scsi_Actual == blocks * BLOCK_SIZE &&
	      fixture.io.io_Error == 0 && fixture.scsi.scsi_Status == SCSI_STATUS_GOOD,
	      "%s: operation %u, lba %s, blocks %lu, actual %lu", what, transfer->operation, check_u64(transfer->lba),
	      (unsigned long)transfer->blocks, (unsigned long)fixture.scsi.scsi_Actual);
}

/**
 * test_block_commands() - Check READ, WRITE, WRITE AND VERIFY and VERIFY in every length.
 */
static void test_block_commands(void)
{
	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	const struct SCSICdb6 read6 = { .opcode = SCSI_READ_6, .lbaHigh = 0x01, .lbaLow = 0x0203, .length = 0 };
	cdb_set(&read6, sizeof(read6));
	CHECK(run(sizeof(read6), DATA_SIZE * 16, SCSIF_READ) == TARGET_TRANSFER, "READ(6) outcome");
	expect_transfer("READ(6), length 0", TRANSFER_READ, 0x10203, SCSI_CDB6_BLOCKS_0);

	rw10(SCSI_WRITE_10, 0, 1000, 4);
	CHECK(run(sizeof(struct SCSICdb10), DATA_SIZE, 0) == TARGET_TRANSFER, "WRITE(10) outcome");
	expect_transfer("WRITE(10)", TRANSFER_WRITE, 1000, 4);

	struct SCSICdb12 cdb12;
	memset(&cdb12, 0, sizeof(cdb12));
	cdb12.opcode = SCSI_WRITE_VERIFY_12;
	cdb12.lba = 7;
	cdb12.length = 2;
	cdb_set(&cdb12, sizeof(cdb12));
	run(sizeof(cdb12), DATA_SIZE, 0);
	expect_transfer("WRITE AND VERIFY(12)", TRANSFER_WRITE, 7, 2);

	struct SCSICdb16 cdb16;
	memset(&cdb16, 0, sizeof(cdb16));
	cdb16.opcode = SCSI_READ_16;
	cdb16.lba = MEDIUM_BLOCKS - 16;
	cdb16.length = 16;
	cdb_set(&cdb16, sizeof(cdb16));
	run(sizeof(cdb16), DATA_SIZE, SCSIF_READ);
	expect_transfer("READ(16) to the last block", TRANSFER_READ, MEDIUM_BLOCKS - 16, 16);

	cdb16.length = 17;
	cdb_set(&cdb16, sizeof(cdb16));
	run(sizeof(cdb16), DATA_SIZE * 2, SCSIF_READ | SCSIF_AUTOSENSE);
	expect_check("READ(16) past the last block", SENSE_BAD_LBA);

	rw10(SCSI_READ_10, 0, 0, 0);
	CHECK(run(sizeof(struct SCSICdb10), DATA_SIZE, SCSIF_READ) == TARGET_DONE, "zero-length READ(10) outcome");
	expect_good("zero-length READ(10)", 0);

	rw10(SCSI_READ_10, 0, 0, 17);
	run(sizeof(struct SCSICdb10), DATA_SIZE, SCSIF_READ | SCSIF_AUTOSENSE);
	expect_check("buffer too short", SENSE_BAD_FIELD);
	rw10(SCSI_READ_10, 0, 0, 1);
	run(sizeof(struct SCSICdb10), 0, SCSIF_READ | SCSIF_AUTOSENSE);
	expect_check("no buffer", SENSE_BAD_FIELD);
	run(9, DATA_SIZE, SCSIF_READ | SCSIF_AUTOSENSE);
	expect_check("cut-off CDB", SENSE_BAD_FIELD);

	rw10(SCSI_VERIFY_10, 0, 0, 100);
	CHECK(run(sizeof(struct SCSICdb10), 0, 0) == TARGET_DONE, "VERIFY outcome");
	expect_good("VERIFY", 0);
	rw10(SCSI_VERIFY_10, SCSI_VERIFY_BYTCHK, 0, 1);
	run(sizeof(struct SCSICdb10), BLOCK_SIZE, SCSIF_AUTOSENSE);
	expect_check("VERIFY with BYTCHK", SENSE_BAD_FIELD);

	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE | TARGET_WRITE_PROTECTED);
	rw10(SCSI_WRITE_10, 0, 0, 1);
	run(sizeof(struct SCSICdb10), BLOCK_SIZE, SCSIF_AUTOSENSE);
	expect_check("WRITE, write-protected", SENSE_WRITE_PROTECTED);
	rw10(SCSI_READ_10, 0, 0, 1);
	CHECK(run(sizeof(struct SCSICdb10), BLOCK_SIZE, SCSIF_READ) == TARGET_TRANSFER, "READ, write-protected");
}

/**
 * test_completion() - Check ScsiTargetDone() after a transfer, and the #25 case.
 *
 * hdwrench (HDToolBox 3.9) takes a block read only with scsi_Actual of 512 or
 * more and status 0, and nvme.device never set scsi_Actual: no RDB was ever
 * read back (driver stack issue #25). It sends the read with io_Length set to
 * the CDB's length, which the target must not look at.
 */
static void test_completion(void)
{
	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	const struct SCSICdb6 read6 = { .opcode = SCSI_READ_6, .length = 1 };
	cdb_set(&read6, sizeof(read6));
	CHECK(run_io_length(sizeof(read6), BLOCK_SIZE, HDWRENCH_FLAGS, sizeof(read6)) == TARGET_TRANSFER,
	      "hdwrench's io_Length of the CDB's length is not looked at");
	ScsiTargetDone(&fixture.unitSense, &fixture.io, SENSE_NONE);
	expect_good("hdwrench block read", BLOCK_SIZE);

	run(sizeof(read6), BLOCK_SIZE, HDWRENCH_FLAGS);
	fixture.scsi.scsi_Actual = 100;
	ScsiTargetDone(&fixture.unitSense, &fixture.io, SENSE_NONE);
	expect_good("a host that moved less", 100);

	run(sizeof(read6), BLOCK_SIZE, HDWRENCH_FLAGS);
	ScsiTargetDone(&fixture.unitSense, &fixture.io, ScsiSenseOf(TRANSFER_READ, TDERR_NotSpecified));
	expect_check("failed read", SENSE_READ_ERROR);

	const struct
	{
		enum ScsiOperation operation;   /* the block operation */
		BYTE error;                     /* the host's io_Error */
		enum ScsiSense sense;           /* the sense data expected */
	} errors[] = {
		{ TRANSFER_READ, 0, SENSE_NONE },
		{ TRANSFER_WRITE, TDERR_WriteProt, SENSE_WRITE_PROTECTED },
		{ TRANSFER_READ, TDERR_DiskChanged, SENSE_NOT_PRESENT },
		{ TRANSFER_READ, IOERR_BADADDRESS, SENSE_BAD_LBA },
		{ TRANSFER_FLUSH, IOERR_UNITBUSY, SENSE_NOT_READY },
		{ TRANSFER_WRITE, TDERR_NoMem, SENSE_NO_RESOURCES },
		{ TRANSFER_WRITE, TDERR_NotSpecified, SENSE_WRITE_ERROR },
		{ TRANSFER_UNMAP, IOERR_SELFTEST, SENSE_WRITE_ERROR },
	};
	for (ULONG i = 0; i < sizeof(errors) / sizeof(errors[0]); i++)
		CHECK(ScsiSenseOf(errors[i].operation, errors[i].error) == errors[i].sense, "ScsiSenseOf(%u, %d): %06lx",
		      errors[i].operation, errors[i].error, (unsigned long)ScsiSenseOf(errors[i].operation, errors[i].error));
}

/**
 * unmap_cdb() - Put an UNMAP CDB and its parameter list in place.
 * @flags:       the CDB's flags
 * @length:      its parameter list length
 * @descriptors: the descriptors' bytes the header claims
 * @lba:         every descriptor's first block, the descriptors' index added
 */
static void unmap_cdb(UBYTE flags, UWORD length, UWORD descriptors, uint64_t lba)
{
	struct SCSICdbUnmap cdb;
	memset(&cdb, 0, sizeof(cdb));
	cdb.opcode = SCSI_UNMAP;
	cdb.flags = flags;
	cdb.parameterLength = length;
	cdb_set(&cdb, sizeof(cdb));
	struct SCSIUnmapHeader *header = (struct SCSIUnmapHeader *)fixture.data;
	header->dataLength = (UWORD)(length - sizeof(header->dataLength));
	header->descriptorsLength = descriptors;
	struct SCSIUnmapDescriptor *descriptor = (struct SCSIUnmapDescriptor *)(header + 1);
	for (ULONG i = 0; i < UNMAP_DESCRIPTORS + 1; i++)
	{
		descriptor[i].lba = lba + i;
		descriptor[i].blocks = 1;
	}
}

/**
 * test_unmap() - Check UNMAP's checks, and the descriptors handed to the host.
 */
static void test_unmap(void)
{
	const UWORD one = sizeof(struct SCSIUnmapDescriptor);
	const UWORD list = sizeof(struct SCSIUnmapHeader);
	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	unmap_cdb(0, list + 2 * one, 2 * one, 100);
	CHECK(run(sizeof(struct SCSICdbUnmap), list + 2 * one, 0) == TARGET_TRANSFER, "UNMAP outcome");
	CHECK(fixture.transfer.operation == TRANSFER_UNMAP && fixture.transfer.descriptorCount == 2 &&
	      (const UBYTE *)fixture.transfer.descriptors == fixture.data + list &&
	      fixture.transfer.descriptors[1].lba == 101 && fixture.scsi.scsi_Actual == list + 2u * one,
	      "UNMAP transfer: %u descriptors, actual %lu", fixture.transfer.descriptorCount,
	      (unsigned long)fixture.scsi.scsi_Actual);

	unmap_cdb(0, 0, 0, 0);
	run(sizeof(struct SCSICdbUnmap), 0, 0);
	expect_good("parameter list length 0", 0);
	unmap_cdb(0, list, 0, 0);
	CHECK(run(sizeof(struct SCSICdbUnmap), list, 0) == TARGET_DONE, "no descriptors outcome");
	expect_good("no descriptors", list);

	unmap_cdb(SCSI_UNMAP_ANCHOR, list + one, one, 0);
	run(sizeof(struct SCSICdbUnmap), list + one, SCSIF_AUTOSENSE);
	expect_check("ANCHOR", SENSE_BAD_FIELD);
	unmap_cdb(0, 4, 0, 0);
	run(sizeof(struct SCSICdbUnmap), 4, SCSIF_AUTOSENSE);
	expect_check("list shorter than its header", SENSE_PARAMETER_LENGTH);
	unmap_cdb(0, list + one, one, 0);
	run(sizeof(struct SCSICdbUnmap), list, SCSIF_AUTOSENSE);
	expect_check("buffer shorter than the CDB says", SENSE_BAD_FIELD);
	unmap_cdb(0, list + one, one + 1, 0);
	run(sizeof(struct SCSICdbUnmap), list + 2 * one, SCSIF_AUTOSENSE);
	expect_check("partial descriptor", SENSE_BAD_PARAMETER);
	unmap_cdb(0, list + one, 2 * one, 0);
	run(sizeof(struct SCSICdbUnmap), list + 2 * one, SCSIF_AUTOSENSE);
	expect_check("descriptors past the list", SENSE_PARAMETER_LENGTH);
	unmap_cdb(0, list + (UNMAP_DESCRIPTORS + 1) * one, (UNMAP_DESCRIPTORS + 1) * one, 0);
	run(sizeof(struct SCSICdbUnmap), list + (UNMAP_DESCRIPTORS + 1) * one, SCSIF_AUTOSENSE);
	expect_check("more descriptors than the target takes", SENSE_BAD_PARAMETER);
	unmap_cdb(0, list + one, one, MEDIUM_BLOCKS);
	run(sizeof(struct SCSICdbUnmap), list + one, SCSIF_AUTOSENSE);
	expect_check("descriptor past the medium", SENSE_BAD_LBA);

	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE | TARGET_WRITE_PROTECTED);
	unmap_cdb(0, list + one, one, 0);
	run(sizeof(struct SCSICdbUnmap), list + one, SCSIF_AUTOSENSE);
	expect_check("UNMAP, write-protected", SENSE_WRITE_PROTECTED);
	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	fixture.target.unmapDescriptors = 0;
	unmap_cdb(0, list + one, one, 0);
	run(sizeof(struct SCSICdbUnmap), list + one, SCSIF_AUTOSENSE);
	expect_check("UNMAP not offered", SENSE_BAD_OPCODE);
}

/**
 * test_other_commands() - Check SYNCHRONIZE CACHE, the no-op commands and the refused ones.
 */
static void test_other_commands(void)
{
	fixture_init(MEDIUM_BLOCKS, TARGET_ONLINE);
	rw10(SCSI_SYNCHRONIZE_CACHE_10, 0, 0, 0);
	CHECK(run(sizeof(struct SCSICdb10), 0, 0) == TARGET_TRANSFER && fixture.transfer.operation == TRANSFER_FLUSH &&
	      fixture.scsi.scsi_Actual == 0, "SYNCHRONIZE CACHE(10): a flush");
	const UBYTE noops[] = { SCSI_START_STOP_UNIT, SCSI_PREVENT_ALLOW_REMOVAL };
	for (ULONG i = 0; i < sizeof(noops); i++)
	{
		const UBYTE cdb[6] = { noops[i] };
		cdb_set(cdb, sizeof(cdb));
		CHECK(run(sizeof(cdb), 0, 0) == TARGET_DONE, "no-op %02x outcome", noops[i]);
		expect_good("no-op", 0);
	}
	const UBYTE refused[] = { SCSI_WRITE_SAME_10, SCSI_REPORT_LUNS, SCSI_LOG_SENSE, 0xFF };
	for (ULONG i = 0; i < sizeof(refused); i++)
	{
		const UBYTE cdb[16] = { refused[i] };
		cdb_set(cdb, sizeof(cdb));
		run(sizeof(cdb), DATA_SIZE, SCSIF_AUTOSENSE);
		expect_check("refused command", SENSE_BAD_OPCODE);
	}
	run(0, 0, SCSIF_AUTOSENSE);
	expect_check("empty CDB", SENSE_BAD_OPCODE);
}

/**
 * test_cdb_range() - Check ScsiCdbRange(), the parent fence's decoder.
 */
static void test_cdb_range(void)
{
	struct ScsiCdbRange range;
	const struct SCSICdb6 write6 = { .opcode = SCSI_WRITE_6, .lbaHigh = 0xFF, .lbaLow = 0xFFFF, .length = 3 };
	CHECK(ScsiCdbRange((const UBYTE *)&write6, sizeof(write6), &range) && range.kind == CDB_WRITE &&
	      range.lba == 0x1FFFFF && range.blocks == 3, "WRITE(6): %s x %lu", check_u64(range.lba),
	      (unsigned long)range.blocks);
	struct SCSICdb16 same;
	memset(&same, 0, sizeof(same));
	same.opcode = SCSI_WRITE_SAME_16;
	same.lba = LARGE_BLOCKS;
	CHECK(ScsiCdbRange((const UBYTE *)&same, sizeof(same), &range) && range.kind == CDB_WRITE_SAME &&
	      range.lba == LARGE_BLOCKS && range.blocks == 0, "WRITE SAME(16)");
	CHECK(!ScsiCdbRange((const UBYTE *)&same, sizeof(same) - 1, &range), "cut-off CDB");
	const UBYTE inquiry[6] = { SCSI_INQUIRY };
	CHECK(!ScsiCdbRange(inquiry, sizeof(inquiry), &range), "INQUIRY names no range");
	CHECK(!ScsiCdbRange(inquiry, 0, &range), "length 0");
}

/**
 * test_identity() - Check ScsiIdentitySet()'s cutting and padding.
 */
static void test_identity(void)
{
	struct ScsiIdentity identity;
	ScsiIdentitySet(&identity, "A very long vendor", "P", NULL, "");
	CHECK(memcmp(identity.vendor, "A very l", 8) == 0 && memcmp(identity.product, "P               ", 16) == 0 &&
	      memcmp(identity.revision, "    ", 4) == 0 && memcmp(identity.serial, "                    ", 20) == 0,
	      "cut and padded");
}

/**
 * main() - Run the suite.
 *
 * Return: check_report()'s exit code
 */
int main(void)
{
	test_presence();
	test_request_sense();
	test_inquiry();
	test_vpd();
	test_mode_sense();
	test_read_capacity();
	test_block_commands();
	test_completion();
	test_unmap();
	test_other_commands();
	test_cdb_range();
	test_identity();
	return check_report("scsi_target");
}
