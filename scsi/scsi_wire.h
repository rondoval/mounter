/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * scsi_wire.h — the SCSI wire formats the target emulation builds and the
 * virtual drives' parent fence reads: operation codes, status and sense codes,
 * the CDBs and parameter lists they take and the data they return, as SPC-3,
 * SBC-3 and SAT lay them out.
 *
 * Every structure is packed and in the CPU's own byte order, which on a 68k is
 * the wire's: a field reads and writes as it is. Packed also has the compiler
 * reach a field byte by byte where the CPU traps on an odd address (a 68000 or
 * 68010), since a CDB and the buffers a client hands over may sit anywhere.
 *
 * Part of the generic autoboot/automount mounter; see LICENSE for the
 * copyright and licence covering this file.
 */
#ifndef SCSI_WIRE_H
#define SCSI_WIRE_H

#include <exec/types.h>
#include <stdint.h>

/* ---- operation codes: a CDB's first byte -------------------------------- */

#define SCSI_TEST_UNIT_READY            0x00
#define SCSI_REQUEST_SENSE              0x03
#define SCSI_READ_6                     0x08
#define SCSI_WRITE_6                    0x0a
#define SCSI_INQUIRY                    0x12
#define SCSI_MODE_SENSE_6               0x1a
#define SCSI_START_STOP_UNIT            0x1b
#define SCSI_RECEIVE_DIAGNOSTIC         0x1c
#define SCSI_PREVENT_ALLOW_REMOVAL      0x1e
#define SCSI_READ_FORMAT_CAPACITIES     0x23
#define SCSI_READ_CAPACITY_10           0x25
#define SCSI_READ_10                    0x28
#define SCSI_WRITE_10                   0x2a
#define SCSI_WRITE_VERIFY_10            0x2e
#define SCSI_VERIFY_10                  0x2f
#define SCSI_PREFETCH_10                0x34
#define SCSI_SYNCHRONIZE_CACHE_10       0x35
#define SCSI_READ_DEFECT_DATA_10        0x37
#define SCSI_READ_BUFFER                0x3c
#define SCSI_WRITE_SAME_10              0x41
#define SCSI_UNMAP                      0x42
#define SCSI_READ_TOC                   0x43    /* READ TOC/PMA/ATIP */
#define SCSI_GET_CONFIGURATION          0x46
#define SCSI_GET_EVENT_STATUS           0x4a    /* GET EVENT STATUS NOTIFICATION */
#define SCSI_LOG_SENSE                  0x4d
#define SCSI_READ_DISC_INFORMATION      0x51
#define SCSI_MODE_SENSE_10              0x5a
#define SCSI_ATA_PASS_THROUGH_16        0x85
#define SCSI_READ_16                    0x88
#define SCSI_WRITE_16                   0x8a
#define SCSI_WRITE_VERIFY_16            0x8e
#define SCSI_VERIFY_16                  0x8f
#define SCSI_SYNCHRONIZE_CACHE_16       0x91
#define SCSI_WRITE_SAME_16              0x93
#define SCSI_SERVICE_ACTION_IN_16       0x9e
#define SCSI_REPORT_LUNS                0xa0
#define SCSI_ATA_PASS_THROUGH_12        0xa1
#define SCSI_MAINTENANCE_IN             0xa3
#define SCSI_READ_12                    0xa8
#define SCSI_WRITE_12                   0xaa
#define SCSI_WRITE_VERIFY_12            0xae
#define SCSI_VERIFY_12                  0xaf
#define SCSI_READ_DEFECT_DATA_12        0xb7
#define SCSI_MECHANISM_STATUS           0xbd

/* A CDB's group code, opcode bits 7-5: it gives the CDB's length. */
#define SCSI_GROUP(opcode)              ((opcode) >> 5)
#define SCSI_GROUPS                     8

/* ---- status and sense ------------------------------------------------------ */

#define SCSI_STATUS_GOOD                0x00
#define SCSI_STATUS_CHECK_CONDITION     0x02

#define SCSI_KEY_NO_SENSE               0x00
#define SCSI_KEY_NOT_READY              0x02
#define SCSI_KEY_MEDIUM_ERROR           0x03
#define SCSI_KEY_ILLEGAL_REQUEST        0x05
#define SCSI_KEY_DATA_PROTECT           0x07
#define SCSI_KEY_ABORTED_COMMAND        0x0b

/* Additional sense codes and qualifiers, as ASC << 8 | ASCQ. */
#define SCSI_ASC_NONE                   0x0000
#define SCSI_ASC_NOT_READY              0x0400  /* logical unit not ready, cause not reportable */
#define SCSI_ASC_WRITE_ERROR            0x0c00
#define SCSI_ASC_UNRECOVERED_READ       0x1100  /* unrecovered read error */
#define SCSI_ASC_PARAMETER_LENGTH       0x1a00  /* parameter list length error */
#define SCSI_ASC_INVALID_OPCODE         0x2000  /* invalid command operation code */
#define SCSI_ASC_LBA_OUT_OF_RANGE       0x2100
#define SCSI_ASC_INVALID_FIELD_IN_CDB   0x2400
#define SCSI_ASC_INVALID_PARAMETER      0x2600  /* invalid field in parameter list */
#define SCSI_ASC_WRITE_PROTECTED        0x2700
#define SCSI_ASC_SAVING_UNSUPPORTED     0x3900  /* saving parameters not supported */
#define SCSI_ASC_MEDIUM_NOT_PRESENT     0x3a00
#define SCSI_ASC_NO_RESOURCES           0x5503  /* insufficient resources */

#define SCSI_SENSE_CURRENT              0x70    /* response code: fixed format, current error */

/* Fixed-format sense data. */
struct SCSISense
{
	UBYTE responseCode;         /* SCSI_SENSE_CURRENT; bit 7 VALID: information is set */
	UBYTE obsolete;             /* segment number, obsolete */
	UBYTE key;                  /* sense key, bits 3-0 */
	ULONG information;          /* valid with VALID only */
	UBYTE additionalLength;     /* the bytes after this one */
	ULONG commandInformation;   /* command-specific information */
	UBYTE asc;                  /* additional sense code */
	UBYTE ascq;                 /* its qualifier */
	UBYTE fieldReplaceableUnit; /* field replaceable unit code; 0: none */
	UBYTE keySpecific[3];       /* sense-key specific; bit 7 of the first SKSV: valid */
} __attribute__((packed));

/* ---- CDBs ------------------------------------------------------------------ */

/* READ(6) and WRITE(6). */
struct SCSICdb6
{
	UBYTE opcode;               /* operation code */
	UBYTE lbaHigh;              /* bits 4-0: LBA bits 20-16 */
	UWORD lbaLow;               /* LBA bits 15-0 */
	UBYTE length;               /* in blocks; 0 is SCSI_CDB6_BLOCKS_0 */
	UBYTE control;              /* control byte */
} __attribute__((packed));

#define SCSI_CDB6_LBA_HIGH              0x1f
#define SCSI_CDB6_BLOCKS_0              256

/* READ, WRITE, WRITE AND VERIFY, VERIFY, WRITE SAME and SYNCHRONIZE CACHE (10). */
struct SCSICdb10
{
	UBYTE opcode;               /* operation code */
	UBYTE flags;                /* DPO, FUA, BYTCHK and the like */
	ULONG lba;                  /* first block */
	UBYTE group;                /* group number, bits 4-0 */
	UWORD length;               /* in blocks */
	UBYTE control;              /* control byte */
} __attribute__((packed));

/* READ, WRITE, WRITE AND VERIFY and VERIFY (12). */
struct SCSICdb12
{
	UBYTE opcode;               /* operation code */
	UBYTE flags;                /* DPO, FUA, BYTCHK and the like */
	ULONG lba;                  /* first block */
	ULONG length;               /* in blocks */
	UBYTE group;                /* group number, bits 4-0 */
	UBYTE control;              /* control byte */
} __attribute__((packed));

/* READ, WRITE, WRITE AND VERIFY, VERIFY, WRITE SAME and SYNCHRONIZE CACHE (16). */
struct SCSICdb16
{
	UBYTE opcode;               /* operation code */
	UBYTE flags;                /* DPO, FUA, BYTCHK and the like */
	uint64_t lba;               /* first block */
	ULONG length;               /* in blocks */
	UBYTE group;                /* group number, bits 4-0 */
	UBYTE control;              /* control byte */
} __attribute__((packed));

#define SCSI_VERIFY_BYTCHK              0x06    /* in flags: VERIFY compares data */

struct SCSICdbRequestSense
{
	UBYTE opcode;               /* SCSI_REQUEST_SENSE */
	UBYTE flags;                /* SCSI_REQUEST_SENSE_DESC */
	UBYTE reserved[2];
	UBYTE allocationLength;     /* the most bytes to return */
	UBYTE control;              /* control byte */
} __attribute__((packed));

#define SCSI_REQUEST_SENSE_DESC         0x01    /* in flags: descriptor-format sense wanted */

struct SCSICdbInquiry
{
	UBYTE opcode;               /* SCSI_INQUIRY */
	UBYTE flags;                /* SCSI_INQUIRY_EVPD */
	UBYTE pageCode;             /* the VPD page, with EVPD; else 0 */
	UWORD allocationLength;     /* the most bytes to return */
	UBYTE control;              /* control byte */
} __attribute__((packed));

#define SCSI_INQUIRY_EVPD               0x01    /* in flags: vital product data */

struct SCSICdbModeSense6
{
	UBYTE opcode;               /* SCSI_MODE_SENSE_6 */
	UBYTE flags;                /* SCSI_MODE_DBD */
	UBYTE page;                 /* page control (SCSI_MODE_CONTROL) and page code */
	UBYTE subpage;              /* subpage code */
	UBYTE allocationLength;     /* the most bytes to return */
	UBYTE control;              /* control byte */
} __attribute__((packed));

struct SCSICdbModeSense10
{
	UBYTE opcode;               /* SCSI_MODE_SENSE_10 */
	UBYTE flags;                /* SCSI_MODE_DBD; LLBAA, bit 4, not offered */
	UBYTE page;                 /* page control (SCSI_MODE_CONTROL) and page code */
	UBYTE subpage;              /* subpage code */
	UBYTE reserved[3];
	UWORD allocationLength;     /* the most bytes to return */
	UBYTE control;              /* control byte */
} __attribute__((packed));

#define SCSI_MODE_DBD                   0x08    /* in flags: no block descriptors */
#define SCSI_MODE_PAGE_CODE             0x3f    /* in the page byte */
#define SCSI_MODE_CONTROL               0xc0    /* in the page byte: which values */
#define SCSI_MODE_CURRENT               0x00
#define SCSI_MODE_CHANGEABLE            0x40
#define SCSI_MODE_DEFAULT               0x80
#define SCSI_MODE_SAVED                 0xc0
#define SCSI_MODE_SUBPAGES_ALL          0xff    /* with SCSI_PAGE_ALL: every subpage */

struct SCSICdbReadCapacity10
{
	UBYTE opcode;               /* SCSI_READ_CAPACITY_10 */
	UBYTE flags;                /* reserved */
	ULONG lba;                  /* with PMI only (SBC-2) */
	UBYTE reserved[2];
	UBYTE pmi;                  /* SCSI_READ_CAPACITY_PMI */
	UBYTE control;              /* control byte */
} __attribute__((packed));

/* The partial medium indicator: READ CAPACITY(10)'s pmi, READ CAPACITY(16)'s
 * flags. Clear, the LBA must be zero and the answer is the last block; set, it
 * is the last block after the LBA before a substantial delay (SBC-2). */
#define SCSI_READ_CAPACITY_PMI          0x01

/* SERVICE ACTION IN(16), READ CAPACITY(16) among its actions. */
struct SCSICdbServiceAction16
{
	UBYTE opcode;               /* SCSI_SERVICE_ACTION_IN_16 */
	UBYTE serviceAction;        /* bits 4-0 */
	uint64_t lba;               /* with PMI only */
	ULONG allocationLength;     /* the most bytes to return */
	UBYTE flags;                /* SCSI_READ_CAPACITY_PMI */
	UBYTE control;              /* control byte */
} __attribute__((packed));

#define SCSI_SERVICE_ACTION             0x1f
#define SCSI_READ_CAPACITY_16           0x10    /* the service action */

struct SCSICdbUnmap
{
	UBYTE opcode;               /* SCSI_UNMAP */
	UBYTE flags;                /* SCSI_UNMAP_ANCHOR */
	UBYTE reserved[4];
	UBYTE group;                /* group number, bits 4-0 */
	UWORD parameterLength;      /* the parameter list's bytes in scsi_Data */
	UBYTE control;              /* control byte */
} __attribute__((packed));

#define SCSI_UNMAP_ANCHOR               0x01    /* in flags: anchor the blocks, not offered */

/* The start of ATA PASS-THROUGH (12) and (16), the same in both. */
struct SCSICdbAtaPassThrough
{
	UBYTE opcode;               /* SCSI_ATA_PASS_THROUGH_12 or _16 */
	UBYTE protocol;             /* bits 4-1: SCSI_ATA_PROTOCOL() */
	UBYTE flags;                /* SCSI_ATA_T_DIR and the transfer length's form */
} __attribute__((packed));

#define SCSI_ATA_PROTOCOL(byte)         (((byte) >> 1) & 0x0f)
#define SCSI_ATA_PIO_IN                 4
#define SCSI_ATA_DMA                    6
#define SCSI_ATA_UDMA_IN                10
#define SCSI_ATA_T_DIR                  0x08    /* in flags: data from the device */

/* ---- UNMAP's parameter list ------------------------------------------------ */

struct SCSIUnmapHeader
{
	UWORD dataLength;           /* the bytes after this field */
	UWORD descriptorsLength;    /* the bytes of descriptors that follow */
	UBYTE reserved[4];
} __attribute__((packed));

struct SCSIUnmapDescriptor
{
	uint64_t lba;               /* first block to unmap */
	ULONG blocks;               /* how many; 0: none */
	UBYTE reserved[4];
} __attribute__((packed));

/* ---- data returned --------------------------------------------------------- */

#define SCSI_TYPE_DIRECT_ACCESS         0x00
#define SCSI_VERSION_SPC3               0x05
#define SCSI_INQUIRY_FORMAT             0x02    /* response data format */
#define SCSI_INQUIRY_RMB                0x80    /* in removable: the medium is removable */

/* Standard INQUIRY data. */
struct SCSIInquiry
{
	UBYTE deviceType;           /* peripheral qualifier and device type */
	UBYTE removable;            /* SCSI_INQUIRY_RMB */
	UBYTE version;              /* the standard the target claims */
	UBYTE responseFormat;       /* SCSI_INQUIRY_FORMAT, with NORMACA and HISUP */
	UBYTE additionalLength;     /* the bytes after this one */
	UBYTE flags[3];             /* SCCS ... CMDQUE; none set */
	char vendor[8] __attribute__((nonstring));      /* T10 vendor identification, space-padded */
	char product[16] __attribute__((nonstring));    /* product identification, space-padded */
	char revision[4] __attribute__((nonstring));    /* product revision level, space-padded */
} __attribute__((packed));

/* The header of every VPD page. */
struct SCSIVpdHeader
{
	UBYTE deviceType;           /* as standard INQUIRY data's */
	UBYTE pageCode;             /* SCSI_VPD_* */
	UWORD pageLength;           /* the bytes after this header */
} __attribute__((packed));

#define SCSI_VPD_SUPPORTED              0x00    /* supported VPD pages */
#define SCSI_VPD_SERIAL                 0x80    /* unit serial number */
#define SCSI_VPD_IDENTIFICATION         0x83    /* device identification */
#define SCSI_VPD_BLOCK_LIMITS           0xb0
#define SCSI_VPD_PROVISIONING           0xb2    /* logical block provisioning */

/* A designation descriptor of the device identification page, its header. */
struct SCSIDesignator
{
	UBYTE codeSet;              /* protocol identifier (7-4), SCSI_CODE_SET_ASCII (3-0) */
	UBYTE type;                 /* PIV, association and SCSI_DESIGNATOR_T10 (3-0) */
	UBYTE reserved;
	UBYTE length;               /* the designator's bytes after this header */
} __attribute__((packed));

#define SCSI_CODE_SET_ASCII             0x02
#define SCSI_DESIGNATOR_T10             0x01    /* T10 vendor ID based, of the logical unit */

/* The block limits page after its header (SBC-3). */
struct SCSIBlockLimits
{
	UBYTE flags;                /* WSNZ, bit 0 */
	UBYTE maxCompareWrite;      /* blocks; 0: COMPARE AND WRITE not offered */
	UWORD optimalGranularity;   /* optimal transfer length granularity, blocks; 0: none */
	ULONG maxTransfer;          /* maximum transfer length, blocks; 0: no limit */
	ULONG optimalTransfer;      /* optimal transfer length, blocks; 0: none */
	ULONG maxPrefetch;          /* blocks; 0: no limit */
	ULONG maxUnmapBlocks;       /* maximum unmap LBA count; 0: UNMAP not offered */
	ULONG maxUnmapDescriptors;  /* maximum unmap block descriptor count; 0: not offered */
	ULONG unmapGranularity;     /* optimal unmap granularity, blocks; 0: none */
	ULONG unmapAlignment;       /* bit 31 UGAVALID, bits 30-0 the alignment */
	uint64_t maxWriteSame;      /* blocks; 0: no limit given */
	UBYTE reserved[20];
} __attribute__((packed));

#define SCSI_BLOCKS_NO_LIMIT            ((ULONG)0xFFFFFFFF)     /* in maxUnmapBlocks: any count */

/* The logical block provisioning page after its header (SBC-3). */
struct SCSIProvisioning
{
	UBYTE thresholdExponent;    /* 0: thresholds not offered */
	UBYTE flags;                /* SCSI_PROVISIONING_LBPU and its siblings */
	UBYTE type;                 /* provisioning type, bits 2-0: SCSI_PROVISIONING_RESOURCE or _THIN */
	UBYTE reserved;
} __attribute__((packed));

#define SCSI_PROVISIONING_LBPU          0x80    /* UNMAP is offered */
#define SCSI_PROVISIONING_RESOURCE      0x01    /* resource provisioned: every block has backing storage */
#define SCSI_PROVISIONING_THIN          0x02    /* thin provisioned: a block may have none */

/* READ CAPACITY(10) data. */
struct SCSICapacity10
{
	ULONG lastBlock;            /* 0xFFFFFFFF: past 32 bits, ask READ CAPACITY(16) */
	ULONG blockLength;          /* bytes per block */
} __attribute__((packed));

/* READ CAPACITY(16) data. */
struct SCSICapacity16
{
	uint64_t lastBlock;         /* the last block's LBA */
	ULONG blockLength;          /* bytes per block */
	UBYTE protection;           /* protection type and P_TYPE; 0: none */
	UBYTE exponents;            /* P_I and logical blocks per physical block exponents */
	UWORD lowestAligned;        /* SCSI_CAPACITY_LBPME and the lowest aligned LBA */
	UBYTE reserved[16];
} __attribute__((packed));

#define SCSI_CAPACITY_LBPME             0x8000  /* in lowestAligned: provisioning is managed */

/* The mode parameter header of MODE SENSE(6), and of MODE SENSE(10). */
struct SCSIModeHeader6
{
	UBYTE dataLength;           /* the bytes after this field */
	UBYTE mediumType;           /* 0: the default */
	UBYTE deviceSpecific;       /* SCSI_MODE_WP */
	UBYTE descriptorsLength;    /* the block descriptors' bytes after the header */
} __attribute__((packed));

struct SCSIModeHeader10
{
	UWORD dataLength;           /* the bytes after this field */
	UBYTE mediumType;           /* 0: the default */
	UBYTE deviceSpecific;       /* SCSI_MODE_WP */
	UBYTE reserved[2];          /* LONGLBA, bit 0 of the first, not offered */
	UWORD descriptorsLength;    /* the block descriptors' bytes after the header */
} __attribute__((packed));

#define SCSI_MODE_WP                    0x80    /* in deviceSpecific: write protected */

/* The short LBA mode parameter block descriptor of a direct-access device. */
struct SCSIBlockDescriptor
{
	ULONG blocks;               /* the medium's blocks; 0xFFFFFFFF: more */
	UBYTE reserved;
	UBYTE blockLengthHigh;      /* bytes per block, bits 23-16 */
	UWORD blockLength;          /* bits 15-0 */
} __attribute__((packed));

/* What every mode page starts with. */
struct SCSIPageHeader
{
	UBYTE code;                 /* page code, bits 5-0; PS and SPF above */
	UBYTE length;               /* the bytes after this header */
} __attribute__((packed));

#define SCSI_PAGE_FORMAT                0x03    /* format device */
#define SCSI_PAGE_GEOMETRY              0x04    /* rigid disk geometry */
#define SCSI_PAGE_FLEXIBLE              0x05    /* flexible disk */
#define SCSI_PAGE_ALL                   0x3f

/* Mode page 3, format device. */
struct SCSIFormatPage
{
	struct SCSIPageHeader header;   /* SCSI_PAGE_FORMAT */
	UWORD tracksPerZone;        /* 0: not reported */
	UWORD altSectorsPerZone;    /* alternate sectors per zone */
	UWORD altTracksPerZone;     /* alternate tracks per zone */
	UWORD altTracksPerUnit;     /* alternate tracks per logical unit */
	UWORD sectorsPerTrack;      /* the geometry's sectors */
	UWORD bytesPerSector;       /* bytes per block */
	UWORD interleave;           /* 0: not reported */
	UWORD trackSkew;            /* track skew factor */
	UWORD cylinderSkew;         /* cylinder skew factor */
	UBYTE flags;                /* SSEC, HSEC, RMB, SURF */
	UBYTE reserved[3];
} __attribute__((packed));

/* Mode page 4, rigid disk geometry. */
struct SCSIGeometryPage
{
	struct SCSIPageHeader header;   /* SCSI_PAGE_GEOMETRY */
	UBYTE cylindersHigh;        /* cylinders, bits 23-16 */
	UWORD cylinders;            /* bits 15-0 */
	UBYTE heads;                /* the geometry's heads */
	UBYTE writePrecompensation[3];  /* starting cylinder; 0: not reported */
	UBYTE reducedWriteCurrent[3];   /* starting cylinder; 0: not reported */
	UWORD stepRate;             /* drive step rate; 0: the default */
	UBYTE landingZone[3];       /* landing zone cylinder; 0: not reported */
	UBYTE rotationalLock;       /* RPL, bits 1-0 */
	UBYTE rotationalOffset;     /* 0: not reported */
	UBYTE reserved1;
	UWORD rotationRate;         /* medium rotation rate, rpm; 0: not reported */
	UBYTE reserved2[2];
} __attribute__((packed));

/* Mode page 5, flexible disk: read from devices, not emulated. */
struct SCSIFlexiblePage
{
	struct SCSIPageHeader header;   /* SCSI_PAGE_FLEXIBLE */
	UWORD transferRate;         /* kbit/s */
	UBYTE heads;                /* the geometry's heads */
	UBYTE sectorsPerTrack;      /* the geometry's sectors */
	UWORD bytesPerSector;       /* bytes per block */
	UWORD cylinders;            /* the geometry's cylinders */
	UBYTE drive[22];            /* precompensation, step rate, delays, pins and rotation rate */
} __attribute__((packed));

/* The sizes the standards give, checked. */
_Static_assert(sizeof(struct SCSISense) == 18, "fixed-format sense data");
_Static_assert(sizeof(struct SCSICdb6) == 6, "6-byte CDB");
_Static_assert(sizeof(struct SCSICdb10) == 10, "10-byte CDB");
_Static_assert(sizeof(struct SCSICdb12) == 12, "12-byte CDB");
_Static_assert(sizeof(struct SCSICdb16) == 16, "16-byte CDB");
_Static_assert(sizeof(struct SCSICdbModeSense10) == 10, "MODE SENSE(10) CDB");
_Static_assert(sizeof(struct SCSICdbReadCapacity10) == 10, "READ CAPACITY(10) CDB");
_Static_assert(sizeof(struct SCSICdbServiceAction16) == 16, "SERVICE ACTION IN(16) CDB");
_Static_assert(sizeof(struct SCSICdbUnmap) == 10, "UNMAP CDB");
_Static_assert(sizeof(struct SCSIUnmapHeader) == 8, "UNMAP parameter list header");
_Static_assert(sizeof(struct SCSIUnmapDescriptor) == 16, "UNMAP block descriptor");
_Static_assert(sizeof(struct SCSIInquiry) == 36, "standard INQUIRY data");
_Static_assert(sizeof(struct SCSIBlockLimits) == 60, "block limits VPD page");
_Static_assert(sizeof(struct SCSIProvisioning) == 4, "logical block provisioning VPD page");
_Static_assert(sizeof(struct SCSICapacity16) == 32, "READ CAPACITY(16) data");
_Static_assert(sizeof(struct SCSIModeHeader10) == 8, "MODE SENSE(10) header");
_Static_assert(sizeof(struct SCSIBlockDescriptor) == 8, "short LBA block descriptor");
_Static_assert(sizeof(struct SCSIFormatPage) == 24, "format device page");
_Static_assert(sizeof(struct SCSIGeometryPage) == 24, "rigid disk geometry page");
_Static_assert(sizeof(struct SCSIFlexiblePage) == 32, "flexible disk page");

#endif
