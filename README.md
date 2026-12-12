# Mounter

A generic autoboot and automount mounter for AmigaOS device drivers. Given a
device and its units, it reads each medium's layout (RDB, MBR or GPT, a
filesystem with no partition table, or a CD), finds or loads the filesystems,
and adds a DOS device for every volume it can mount. It works the same from a
Kickstart-resident driver before DOS exists, where the devices it adds are
what the system boots from, and from a hotplug driver on a running system.

This is the `neptune-fixes` fork of the a4091-software mounter by Toni Wilen,
Stefan Reinauer and Matt Harlum. It serves the Neptune USB stack's
`massstorage.class` (`usbscsi.device`) and the Emu68 driver stack's
`nvme.device`, and no longer tracks upstream. Beside the mounter itself it
carries what those block devices share: the virtual drives' device, the SCSI
target their units emulate, and the geometry they report. [CHANGELOG.md](CHANGELOG.md) has
its history, [ARCHITECTURE.md](ARCHITECTURE.md) how it works inside.

## 1. What it mounts

| Medium | What happens |
|---|---|
| **RDB** in the first 16 blocks | Every partition, with the RDB's own geometry, name and boot flags. A filesystem stored on the disk (FSHD and LSEG blocks) is loaded when `FileSystem.resource` has no entry for its dostype at that version or newer. `PBFF_NOMOUNT` partitions are skipped; `RDBFF_LAST` ends the unit list (see `MSF_IGNORE_LAST`). |
| **MBR**, with extended partitions (types `0x05`, `0x0F`, `0x85`) | Every partition whose own boot sector is FAT, NTFS or exFAT, through the caller's recipe for that family. The type byte is only a hint: sticks are often mislabelled, and `0x07` is NTFS or exFAT. |
| **GPT** | Microsoft Basic Data partitions, sniffed the same way. The GPT is believed only behind a protective (or hybrid) MBR entry and with a valid header, so a stale header left by earlier partitioning cannot override the current MBR. |
| **Superfloppy** | A FAT, NTFS or exFAT filesystem at block 0, with no partition table, mounts as one volume covering the medium. |
| **CD, DVD, BD** | One volume for the whole disc. By default only ISO 9660 data discs; a recipe whose handler reads other formats or audio discs says so with `MOUNTFS_CD_ANYFMT` and `MOUNTFS_CD_AUDIO`. A data disc without an ISO 9660 descriptor is tried as an RDB CD first. |
| **Virtual drive**: MBR type `0x76` or Emu68's GPT type `3F82EEBC-87C9-4097-8165-89D6540557C0` | A whole RDB disk inside one partition, as on Emu68's SD card. Never mounted on the unit that holds it; the host's virtual device (section 5) makes it a unit of its own, where its RDB mounts and boots. |

Rules that hold for every medium:

- **Booting.** Only RDB partitions marked bootable, and Amiga-bootable CDs (an
  ISO 9660 system ID of `AMIGA BOOT` or `CDTV`, at priority 5), can boot. MBR,
  GPT and superfloppy volumes never can: a FAT, NTFS or exFAT boot sector sits
  where an Amiga boot block would. Boot nodes are made only before DOS exists;
  `MSF_NO_BOOT` turns them off.
- **DOS names.** An RDB partition keeps its own name. A recipe name gets a unit
  digit (`UMSD` becomes `UMSD0`), since every volume of that recipe asks for
  it. A name already in use, before or after DOS starts, is bumped (`UMSD1`, …,
  `UMSD10`).
- **No volume twice.** A volume whose device, unit, block size and blocks match
  a DOS device that already exists is left alone, whatever geometry that
  device's environment shows by then. Calling `MountDrive()` again
  after DOS has started therefore mounts only what could not be mounted the
  first time.
- **Untrusted media.** Every on-disk field is checked before it is used:
  ARCHITECTURE.md section 8 lists how.

## 2. Requirements

- AmigaOS 3.1 (V40) or later; any 680x0, the 68000 included.
- `exec.library` and `expansion.library` V40. `dos.library` V40 is optional:
  the mounter opens it if it can, and its absence is how it knows it runs
  before DOS exists.
- A task or process to call it from: it does its own synchronous I/O on the
  units. From a task rather than a process, a recipe's handler file cannot be
  checked for existence and is taken on trust.

## 3. Building it into a driver

Include `mounter.cmake` from the host's `CMakeLists.txt`:

```cmake
include(${CMAKE_CURRENT_SOURCE_DIR}/mounter/mounter.cmake)
add_executable(mydriver.device ... ${MOUNTER_SOURCES})
```

Four components, each in a directory of its own with its public header:

| Directory | Header | What | Sources | Needs |
|---|---|---|---|---|
| `mount/` | `mounter.h` | `MountDrive()`, sections 1 to 4 | `MOUNTER_SOURCES` | — |
| `geometry/` | `chs_geometry.h` | the geometry a block device reports, section 6 | `GEOMETRY_SOURCES` | — |
| `scsi/` | `scsi_target.h` | the `HD_SCSICMD` target, section 6 | `SCSI_SOURCES` | geometry |
| `vdrive/` | `vdrive.h` | the virtual drives' device, section 5 | `VDRIVE_SOURCES` | mount, geometry, scsi |

A host lists the components it uses and what they need. `MOUNTER_SOURCES`
includes `bootpoint.S`; `MOUNTER_C_SOURCES` is its C files alone, for per-file
compile options; the other lists are C files only. Add the mounter's directory
to the include path and include each header by its path from there
(`mount/mounter.h`), or by its whole path from the host's own directory.

The mounter keeps no writable globals, so it links into a ROM module as it is.
It builds warning-free with `-Wall -Wextra -Wconversion -Wsign-conversion
-Wshadow -Wmissing-prototypes -Wstrict-prototypes`.

**Diagnostics.** Define `MOUNTER_LOG` and provide

```c
void mounter_log(const char *fmt, ...);
```

to receive the mounter's messages: errors, warnings and each unit's partition
table. The format strings use `%l`-sized conversions only, so a sink built on
exec's `RawDoFmt()` formats them correctly. Add `MOUNTER_TRACE=1` for a trace
of every step. Without `MOUNTER_LOG`, all of it compiles away.

## 4. Calling `MountDrive()`

```c
LONG MountDrive(const struct MountStruct *ms, struct MountResult *res);
```

Zero-fill a `struct MountStruct`, set what you need and pass it with an
optional `struct MountResult`. The mounter never writes to the `MountStruct`,
except through `unitResults`. `mounter.h` documents every field; in short:

| `MountStruct` field | Meaning |
|---|---|
| `deviceName` | the exec device to open, e.g. `"usbscsi.device"` |
| `units`, `unitCount` | the unit numbers to probe, in order; both required |
| `unitResults` | optional, `unitCount` entries: per unit -1 nothing recognized (or the unit would not open), 0 recognized but nothing mounted, *n* volumes mounted, -2 skipped after an earlier unit's `RDBFF_LAST` |
| `creatorName` | `ln_Name` of the `FileSystem.resource` entries loaded off a disk; NULL: the device name |
| `configDev` | an autoconfig board's `ConfigDev`, for booting from it; NULL: one is made when the first bootable volume is mounted before DOS exists |
| `SysBase` | exec |
| `flags` | `MSF_*`, below |
| `dmaAlign` | the device's preferred buffer alignment; nonzero puts the recipe-mounted filesystems' buffers in Fast RAM. The alignment itself is not imposed on them (no filesystem honours `de_Mask` well), so the device must bounce misaligned buffers |
| `fs[]` | recipes, indexed by `MOUNTFS_FAT`, `MOUNTFS_NTFS`, `MOUNTFS_EXFAT`, `MOUNTFS_CD` |

| Flag | Effect |
|---|---|
| `MSF_NO_RDB` | skip the RDB scan |
| `MSF_NO_LEGACY` | skip MBR, GPT and superfloppy volumes |
| `MSF_NO_CD` | skip CD units, RDB CDs included |
| `MSF_LEGACY_FIRST_ONLY` | mount only the first MBR, GPT or superfloppy volume per unit |
| `MSF_NO_BOOT` | never make a boot node |
| `MSF_SLOW_SPINUP` | 15 read attempts instead of 3, for drives slow to spin up |
| `MSF_IGNORE_LAST` | keep probing units after an RDB with `RDBFF_LAST` |

**Recipes.** A `struct MountFS` tells the mounter how to mount one filesystem
family found outside an RDB: its dostype, an optional handler file
(`"L:fat95"`), the preferred DOS name, `de_Control`, buffers, MaxTransfer, the
handler's stack and `MOUNTFS_*` flags. A NULL recipe means that family is not
mounted, except FAT and CD, which fall back to the classic dostypes (FAT95;
CD01 or CDVD) from `FileSystem.resource`.

A recipe's filesystem is the `FileSystem.resource` entry for its dostype if
there is one, else its handler file, which DOS loads on first access. Flags
describe what the handler can do:

| `MOUNTFS_*` flag | Effect |
|---|---|
| `MOUNTFS_FORCELOAD` | prefer the handler file over a resource entry on the same dostype, as `ForceLoad=1` does in a mountlist: for dostypes a controller ROM has likely taken (`CD01`). The resource entry stays the fallback when the handler file is missing |
| `MOUNTFS_CD_ANYFMT` | the CD handler identifies disc formats itself (High Sierra, UDF, HFS); it is handed any data disc, and a disc whose table of contents cannot be read |
| `MOUNTFS_CD_AUDIO` | the CD handler can present audio discs; they mount instead of being refused |

A recipe that resolves to nothing mounts nothing. Before DOS exists a handler
file cannot be loaded, so such a volume is *deferred*: counted, and left for a
call made once DOS is up.

**Result.** `MountDrive()` returns the number of volumes on the units (> 0),
0 if a medium was recognized but nothing mounted, or -1 if nothing was
recognized or the call could not start. `MountResult` breaks that down:

| Field | Meaning |
|---|---|
| `mounted` | volumes on the units after the call: mounted now or found already mounted |
| `deferred` | volumes waiting for DOS to load their handler file; nonzero is the reason to call again once DOS is up |
| `alreadyMounted` | volumes found already mounted and left alone |
| `renamed` | volumes whose DOS name had to be bumped. Normal for two drives that want the same name; on one drive, the sign of a volume mounted twice |
| `recognized` | some unit carried a medium the mounter knows |
| `failed` | volumes on a recognized medium that got no DOS node: no filesystem serves them, no DOS name was free, or the node could not be made or added |
| `missingFsKind` | the `MOUNTFS_*` family of the last volume no filesystem served, -1 if none: the host's recipe for it names what is missing |

**Pre-DOS and post-DOS.** A boot ROM calls `MountDrive()` before DOS exists:
what it mounts then can boot. If `res->deferred` is nonzero, call again once
DOS is up; volumes already mounted are left alone, the deferred ones mount. A
hotplug driver simply calls it whenever a medium arrives.

## 5. Virtual drives (`vdrive/vdrive.h`)

A virtual drive is a partition holding a whole RDB disk: the RDB sits in its
first blocks, and every block number inside counts from the partition start.
The host serves each one as a unit of a separate exec device, addressed from
its first block, so the same volumes read alike here and on Emu68.
`vdrive/vdrive.h` documents the calls.

**One device per host.** The host names it (`nvmevd.device`,
`usbscsivd.device`) and keeps a `struct VDrive *`, NULL until
`VDriveRefresh()` finds the first virtual drive and creates the device. A
system without virtual drives never gets one, and every other call accepts
NULL.

**A handle per parent unit.** With each of its own units the host also keeps a
`struct VDriveParent *`, which `VDriveRefresh()` sets once that unit has had a
virtual drive, and passes it to the calls about the unit. NULL means the unit
has none, and those calls then return at once. A handle stays valid until
`VDriveDestroy()`.

**Units.** `VDRIVE_UNIT(parent, slot)` = `parent * 10 + slot`, the slot being
the virtual drive's order on its parent unit. HDToolBox reads a unit number as
address + 10 × LUN, so it shows the slot as the address and the parent unit as
the LUN. Ten slots per parent are served, and a unit is at most 2^32 blocks; a
virtual drive past them gets no unit and stays an ordinary partition of the
parent.

**Write protection on the parent.** On the parent unit, the blocks of every
virtual drive that has a unit are read-only to everyone but the virtual
device, so that no two paths write the same blocks. A virtual drive without a
unit is reachable through the parent alone, and writable there. The host asks
on its write paths:

- `VDriveWriteAllowed(parent, io, offset, length)` for every write, format,
  write-zeroes or trim, by byte range;
- `VDriveScsiAllowed(parent, io, scsi)` for `HD_SCSICMD`: reads and queries
  pass, WRITE, WRITE AND VERIFY and WRITE SAME are checked by range, UNMAP by
  descriptor, ATA PASS-THROUGH passes only for data-in, and anything else is
  refused with DATA PROTECT (07/27h) in the sense data.

A refused write completes with `TDERR_WriteProt`, a refused SCSI command with
`HFERR_BadStatus`.

**Host duties.**

- `VDriveRefresh(&device, config, parentUnit, &parent)` when a unit's medium is
  new, from a task that is not the parent's I/O task (it reads the partition
  table). It sets the unit's handle and returns how many slots are online;
  mount those units with `MSF_NO_LEGACY | MSF_NO_CD | MSF_IGNORE_LAST`.
- `VDriveParentGone(parent)` when the medium or the unit goes: no I/O, safe
  from any task.
- `VDriveComplete(device, io)` on every path that replies a finished request,
  from a task, never an interrupt, and `ReplyMsg()` only when it returns FALSE.
  The virtual device's own requests come back no other way: one that is
  `ReplyMsg()`ed is never completed, and its client waits for good.
- `VDriveAnyFenced(device)` before a command that wipes the whole device, which
  no unit's check can cover (an NVMe Format or Sanitize): refuse it while this
  is TRUE.
- `VDriveDestroy(device)` before expunging, and only when the host's open count
  is down to `VDriveHeldOpens(device)` (plus its own): the device keeps every
  parent unit that had a virtual drive open. It refuses while one of its own
  units is open.

`VDriveRefresh()` and `VDriveDestroy()` do I/O and change the device: make
them from one task at a time.

How the device works inside is in ARCHITECTURE.md section 9.

## 6. The SCSI target and the geometry (`scsi/`, `geometry/`)

`scsi/scsi_target.h` is the `HD_SCSICMD` emulation of a direct-access disk,
the one the virtual drives use; a host with no SCSI of its own (an NVMe
namespace) uses it for its units, and one that passes SCSI through (USB) for
the commands its device cannot answer. `geometry/chs_geometry.h` is the geometry
every such unit reports. Neither does I/O, allocates or keeps state, so both
are callable from any task, and ROM-clean.

**The target.** Per command the host describes the unit in a
`struct ScsiTarget`: blocks, block shift, an identity (`ScsiIdentitySet()`
fills the INQUIRY strings from C strings), the geometry it reports (NULL: the
shared rule's; a host whose device has an exact geometry of its own passes
that), flags (`TARGET_ONLINE`, `TARGET_REMOVABLE`, `TARGET_WRITE_PROTECTED`,
and `TARGET_THIN_PROVISIONED` for a unit whose blocks may lack backing storage,
which VPD B2h then reports; without it a unit with UNMAP is resource provisioned),
its preferred transfer and how many UNMAP descriptors it takes (0: none). It keeps the unit's
`enum ScsiSense`, which REQUEST SENSE returns: SENSE_NONE at first.

- `ScsiTargetCommand(target, &sense, io, &transfer)` with `io_Data` a
  `struct SCSICmd`, checked for NULL. Do not check `io_Length`: HDToolBox 3.9's
  hdwrench.library sets it to the CDB's length, and a host refusing that never
  hands it a block. `TARGET_DONE`: the command is finished, reply it.
  `TARGET_TRANSFER`: do the block operation in `transfer` (read or write
  `blocks` at `lba` with `data`, flush, or unmap the checked `descriptors`),
  then finish it.
- `ScsiTargetDone(&sense, io, outcome)` finishes every transfer: `SENSE_NONE`
  for success, else the failure's sense, `ScsiSenseOf(operation, io_Error)`
  for a trackdisk or exec error. `scsi_Actual` holds the transfer's full
  length from `ScsiTargetCommand()` on; a host that moved less sets it first.
  An aborted request is the host's to end: `io_Error` `IOERR_ABORTED`, no sense.
- `ScsiCdbRange()` decodes the block range of a READ, WRITE, VERIFY or WRITE
  SAME, as the parent fence does; `ScsiCheckCondition()` sets CHECK CONDITION
  and the autosense data alone.

**The geometry.** `ChsFromBlocks(blocks, blockSize, &chs)` gives cylinders,
heads and sectors for a medium of that size, and returns the blocks left past
the last cylinder; `ChsToDriveGeometry()` fills a `DriveGeometry` from it. A
host reports it in `TD_GETGEOMETRY`; the target gives it in MODE SENSE pages 3
and 4 and as READ CAPACITY's track size under PMI. The rule, and why, is
ARCHITECTURE.md section 10.

**Tests.** `tests/run.sh` builds and runs the unit tests for the host
(gcc, sanitizers; the NDK 3.2 headers from `$NDK_INCLUDE`, else from the
toolchain image), `run.sh --m68k` for the 68k under vamos.

## 7. License

BSD-2-Clause; the full text is in [LICENSE](LICENSE), and every source file
carries an `SPDX-License-Identifier` line.

- Copyright 2021-2022 Toni Wilen, the original mounter, extended upstream
  (A4091/mounter) by Stefan Reinauer and Matt Harlum.
- Copyright 2022-2023 Stefan Reinauer & Chris Hooper: the MBR/GPT on-disk
  structures in `legacy.h`, from a4091-software.
- Copyright 2026 rondoval: this fork's changes, and the virtual-drive device.

A driver that ships the mounter in a binary must reproduce the copyright
notices, the two conditions and the disclaimer in its documentation (clause 2):
shipping this LICENSE file does it.
