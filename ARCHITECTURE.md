# Mounter architecture

How the mounter works and why, for whoever changes it. What it does for a
driver, and how to call it, is in [README.md](README.md); each source file
opens with what it holds, and each function's contract is its kernel-doc.

## 1. Units

Four components, each in a directory, with calls that go one way: `vdrive/`
uses the other three, `scsi/` uses `geometry/`, and `mount/` and `geometry/`
use none. `tests/` holds the unit tests of the two that run without exec.

```mermaid
flowchart TD
    vdrive["vdrive/<br/>virtual-drive device"]
    mount["mount/<br/>the mounter"]
    scsi["scsi/<br/>SCSI target"]
    geometry["geometry/<br/>the geometry rule"]
    vdrive --> mount & scsi & geometry
    scsi --> geometry
```

The mounter itself, `mount/`, is nine source files, each with one job, and
calls that go one way: down. The virtual-drive device has six, in section 9,
and the SCSI target and the geometry three, in section 10.

| Unit | Job |
|---|---|
| `mounter.c` | The two ways in. A mount: the call's setup (recipe defaults, whether DOS exists), then each unit in turn: open, geometry, hand the medium to the scanner for its kind. And the virtual-drive device's listing of one unit's virtual drives, with the same open, geometry and partition table |
| `mounter_rdb.c` | Scanner: the RDSK search, the PART chain, the FSHD chain |
| `mounter_legacy.c` | Scanner: the FAT, NTFS and exFAT volumes of the partition table |
| `mounter_cd.c` | Scanner: CD readiness, table of contents, ISO 9660 descriptor |
| `mounter_table.c` | The partition table: MBR with its EBR chains, GPT, superfloppy |
| `mounter_hunk.c` | Filesystems stored on the disk: the LSEG chain as a stream, and the hunk loader |
| `mounter_volume.c` | The one path from a volume to a DOS device |
| `mounter_fs.c` | `FileSystem.resource`, recipe resolution, attaching a filesystem to a DOS device |
| `mounter_io.c` | Block reads, raw or as checked RDB blocks, and the scratch sectors |

```mermaid
flowchart TD
    entry["mounter.c<br/>entry, per-unit probe"]
    table["mounter_table.c<br/>partition table"]
    rdb["mounter_rdb.c"]
    legacy["mounter_legacy.c"]
    cd["mounter_cd.c"]
    hunk["mounter_hunk.c<br/>hunk loader"]
    volume["mounter_volume.c<br/>volume to DOS device"]
    fs["mounter_fs.c<br/>filesystems"]
    io["mounter_io.c<br/>block reads, scratch sectors"]
    vdrive["vdrive/<br/>virtual-drive device"]
    entry --> table & rdb & legacy & cd & fs
    cd --> rdb
    rdb --> table & hunk & volume & fs
    legacy --> table & volume
    cd --> volume
    volume --> fs
    vdrive --> entry
    entry & table & rdb & legacy & cd & hunk --> io
```

`mounter_internal.h` carries what the units share: the state of one call, the
volume and partition-table types, and one section of prototypes per unit, in
the same order. A function used by one unit only stays `static` in it.

**State.** Everything one call needs lives in one block allocated by the way
in and freed before it returns, in four groups: the call's own
settings (library bases, device, flags, recipes), the unit being scanned (its
request, geometry and partition table), the scratch sectors, and the totals
that become the `MountResult`. There are no writable globals, so the mounter
runs from ROM.

**Scratch sectors.** Every scan step that reads a block borrows a 4 KiB buffer
from a pool of three, allocated on first use and freed when the call returns.
Steps nest, and strictly last-in first-out, at most three deep: an RDSK or
PART block, then an FSHD block, then its LSEG chain; or block 0, then a GPT
header, then its entry array. A plain FAT stick never allocates the deeper
buffers, and an RDB with ten partitions reads them all through the same three.

## 2. One call

`MountDrive()` takes the caller's recipes and fills in the classic FAT and CD
ones the caller left out, so no scanner has to handle a missing recipe. Whether
`dos.library` opens decides, once, whether this is a pre-DOS call: that
choice runs through filesystem resolution (section 5) and booting (section 7).
Then it probes the units in the caller's order, each the same way:

```mermaid
flowchart TD
    open["open the unit, read its geometry<br/>(block size 256 to 4096 bytes)"] --> kind{device type}
    kind -- direct access --> table["read the partition table"]
    table --> rdb{"RDSK in blocks 0-15,<br/>outside a virtual drive?"}
    rdb -- yes --> rdbm["mount the RDB's partitions"]
    rdb -- no --> legacy["mount the table's data entries"]
    kind -- "CD, WORM, optical" --> cd["classify the disc,<br/>mount it whole"]
    kind -- other --> none["not recognized"]
    rdbm & legacy & cd --> vol["each volume:<br/>the one path to a DOS device (section 4)"]
```

A scanner answers one question, whether it recognized the medium, and the
volumes it mounted are counted on the way through the one path. The unit's
result for the caller (-1 nothing recognized, 0 recognized but nothing mounted,
*n* volumes) is put together in one place from those two. An RDB that sets
`RDBFF_LAST` ends the unit list unless the caller asked otherwise.

**CDs.** Readiness first (spin-up, change state), then the table of contents:
track 1 data or audio. A data disc's ISO 9660 descriptor decides only the boot
priority; which formats a disc may carry is the recipe's call, because only
the handler knows what it can read. A data disc with no descriptor is tried as
an RDB CD. Some enclosures answer the table-of-contents request poorly for DVD
and BD media, exactly where UDF lives, so a recipe that identifies formats
itself gets an unreadable table of contents treated as a data disc.

## 3. The partition table

A direct-access unit's partition table is read once, before anything mounts,
into a table held in the call's state: the scheme (none, MBR, GPT,
superfloppy) and each entry's first block, length and kind. The kind is decided
while reading: data (it may hold FAT, NTFS or exFAT; its boot sector decides
later), virtual drive, or not ours (a GPT type we do not mount, a protective
entry).

```mermaid
flowchart TD
    b0["read block 0"] --> prot{"0x55AA and a<br/>protective or hybrid entry?"}
    prot -- yes --> hdr{"valid GPT header<br/>at block 1?"}
    hdr -- yes --> gpt["GPT: walk the entry array"]
    hdr -- no --> vbr
    prot -- no --> vbr{"a FAT, NTFS or exFAT<br/>boot sector?"}
    vbr -- yes --> sf["superfloppy:<br/>one data entry, the whole medium"]
    vbr -- no --> mbr{"0x55AA and a sane MBR?"}
    mbr -- yes --> walk["MBR: four slots,<br/>each extended slot's EBR chain"]
    mbr -- no --> nt["no table"]
```

- **GPT** is believed only behind a protective or hybrid MBR entry, and only
  with a header that claims block 1, has a sane size and passes its CRC: a
  repartitioned disk often keeps the old header. A valid header commits the
  unit to GPT even when its entry array is refused.
- **A filesystem boot sector ends in 0x55AA too**, so it is recognized before
  the MBR is believed; its fields must also be plausible for its family.
- **An MBR** must look like one: every status byte 0x00 or 0x80, every used
  slot starting inside the medium, at least one used.

Three readers work from the one copy: the RDB scan passes over an RDSK inside
a virtual drive (a virtual drive that starts below block 16 has its RDB where
the parent's could be); the legacy scan mounts the data entries, a superfloppy
being the table's one entry; and the virtual-drive device lists the virtual
drives. Reading the table first, rather than walking it with a callback per
reader, keeps parsing apart from mounting, reads each table once per unit,
and leaves no entry that is valid only while the walk holds its buffers.

## 4. From volume to DOS device

Every scanner ends by describing a volume: an RDB partition brings the
environment vector off the disk and its filesystem already found (section 5);
a CD or MBR/GPT volume names a recipe and its blocks, which map one block to
one "cylinder". One path then turns either into a DOS device, so the duplicate
guard, the filesystem choice, the naming rules and the boot decision each
exist once.

```mermaid
flowchart TD
    v["a volume"] --> ext{"same device, unit,<br/>block size and blocks<br/>already mounted?"}
    ext -- yes --> already["left alone: already mounted"]
    ext -- no --> fsq{"a filesystem for it?"}
    fsq -- "not before DOS" --> def["deferred"]
    fsq -- no --> fail["failed"]
    fsq -- yes --> name["DOS name: seeded, bumped past collisions"]
    name --> node["DeviceNode, filesystem attached"]
    node --> boot["added: bootable only before DOS,<br/>for a bootable volume"]
```

A failed volume is counted, and one that failed for want of a filesystem leaves
its recipe's family in the result, so a host built without the mounter's logging can
still say why a medium mounted nothing.

The order is the point. A volume already mounted on an earlier pass, or one
that cannot be mounted, never reaches the naming step, so the `renamed` count
means one thing only: a volume that got a node under a bumped name. When the
naming step ran first, a second pass over a mounted stick renamed `CD0` to
`CD1` and mounted a second handler on the same medium, which surfaced mid-boot
as "Please replace volume".

**The duplicate guard** compares device, unit, block size and the first and
last block, each worked out in its own environment's geometry, against every
node already on the expansion mount list and, once DOS exists, in the DOS
device list. Blocks, not geometry fields, because a handler may rewrite its
node's geometry once it runs: fat95 turns a partition at block 63 made with
one block per track into the same blocks at 63 per track. The fields are
compared only when a geometry cannot be turned into blocks (empty, or past 32
bits). The device name, not the DOS name, is
the identity, so two drives that both want `CD0` are still told apart. A DOS
device's startup field is a `FileSysStartupMsg` only for a filesystem (SER:,
PAR: and PRT: keep a number there), so it is believed only when it, its
device name and its environment vector lie in RAM.

**Names.** A recipe name is shared by every volume of that recipe, so it gets
a unit digit before the collision check; an RDB partition's name is its own
and is taken as it is. A name that cannot grow any further fails the mount
rather than be used unchecked.

## 5. Filesystems

**RDB partitions** look up their dostype in the RDB's FSHD chain. A
filesystem found there is loaded (section 6) and added to
`FileSystem.resource`, unless the resource already has an entry for that
dostype at the same version or newer; failing that, whatever the resource has
for the dostype is used. The check is made again, under `Forbid()`, when the
entry is added: the load in between can take a while, and two drivers loading
the same filesystem from two disks at once must add it once. The copy that
gives way is freed, code and all. Entries are never removed once added, since
DOS devices run the code they point at; the mount path relies on that. A partition whose dostype nothing claims gets no
filesystem attached, which leaves DOS its default, the ROM filesystem.

**Recipe volumes** resolve when they are mounted, in one place:

| Before DOS | After DOS |
|---|---|
| the resource entry, else **deferred** if the recipe has a handler file, else failed | the resource entry, else the handler file if it can be found, else failed. With `MOUNTFS_FORCELOAD` the handler file comes first and the resource entry is the fallback |

A handler file is a promise only DOS can keep. A pre-DOS node carrying one
would hold the DOS name with nothing behind it, and the call after DOS starts
would mount the volume a second time under a bumped name; so before DOS such a
volume is deferred and counted, for the caller to come back. The file check
needs a process (it is a packet), so a task takes the file on trust, with
requesters suppressed so a missing assign cannot stop a hotplug mount.

`FileSystem.resource` is a Kickstart resident from V40 on and is never
fabricated: a second one on the resource list would shadow the real one for
everything mounted later.

A resource entry's `PatchFlags` select which of nine fields go into the DOS
device; the FSHD block, the resource entry and the DOS device hold those nine
in the same order, which is what the flags count, and one copy serves both
directions. The layout is asserted at compile time.

## 6. Filesystems stored on the disk

An FSHD block points at a chain of LSEG blocks holding a hunk-format load
file. The loader reads the chain as a stream of longs and words: each block
holds `lsb_SummedLongs - 5` longs, whatever the block size. A block with no
data ends the load, and so do 65536 blocks read: a chain that links back on
itself would otherwise never end.

It takes a load file without resident library names or overlays: the header,
then every hunk allocated up front with the two longs `LoadSeg()` puts in
front of a segment (its size in bytes, and the link to the next hunk), then
the code, data and BSS contents in order, each followed by its relocations:
`HUNK_RELOC32` in longs, `HUNK_RELOC32SHORT` in words padded to a long, and
`HUNK_DREL32`, which V37 `LoadSeg()` reads like `HUNK_RELOC32SHORT` in a load
file. A relocation at an odd address is applied byte by byte, as a 68000
needs. Name, symbol and debug hunks are skipped, as `LoadSeg()` skips them, and
so is a hunk of an unknown type marked advisory, which V39 treats like a debug
hunk. Memory bits on a hunk's own type are ignored: its memory was decided by
the header. The instruction cache is cleared before the filesystem runs.

## 7. Booting before DOS

Every DOS device goes in through `AddBootNode()`. With a `ConfigDev` the node
is a boot node, a candidate for `strap`; with none, it is what the pre-V36
`AddDosNode()` was, a plain mount. So a `ConfigDev` is passed only before DOS
exists, for a bootable volume, unless the caller said `MSF_NO_BOOT`.

A driver that is not an autoconfig board has no `ConfigDev`, so the first
bootable volume of a pre-DOS call gets a made-up one, shared by the rest of
the call and never freed (the boot node names it for the life of the
machine). It is not added to expansion's board list, where romboot would scan
it for resident modules. Its diagnostic area points at `bootpoint.S`, the boot
entry `strap` calls for a medium without an Amiga boot block: it finds
`dos.library` and jumps to its init.

Only RDB partitions marked bootable, and Amiga-bootable CDs, boot. MBR, GPT
and superfloppy volumes never do: FAT, NTFS and exFAT keep their own boot
sector where an Amiga boot block would be, and offering them only put choices
in the early boot menu that `strap` then skipped.

## 8. Untrusted media

Media arrive corrupt or hostile, and a pre-DOS mount runs with nothing to
catch a crash, so every on-disk field is checked before it is used:

- every RDB block (RDSK, PART, FSHD, LSEG) must carry its ID and a valid
  checksum, with a summed-longs count that covers the header and fits the
  block;
- the environment vector's size and the partition name's length are clamped
  to what their fields hold;
- the PART and FSHD chains are capped (128 and 64 blocks), so a looping link
  cannot hang the caller;
- the hunk loader caps the hunk count (4096), each hunk's size (16 MiB) and
  the LSEG blocks one load reads (65536), and checks every loaded size and
  relocation offset against the allocation;
- MBR and GPT must pass the checks of section 3; a GPT entry must be
  128 × 2^n bytes as UEFI requires, at most 128 entries are read, and an EBR
  chain ends after 16 links or at a link back to its start;
- a partition reaching past 2^32 blocks is skipped rather than truncated.

## 9. The virtual-drive device

A virtual drive holds a whole RDB disk, every block number inside counting
from its own start. Mounting its partitions on the parent unit at shifted
positions does not work: SmartFilesystem records its own position on disk and
refuses a moved volume, and HDToolBox could not edit the inner RDB. So
the host serves each virtual drive as a unit of a separate exec device, built
into its own binary; README.md section 5 is its interface.

**Units.** Six files, with calls again going one way; the only call into the
mounter is the listing of a unit's virtual drives:

| Unit | Job |
|---|---|
| `vdrive.c` | The host's lifecycle calls: a rescan fences a parent's virtual drives and brings their units online, a parent that is gone takes them offline, the device goes when the host expunges |
| `vdrive_fence.c` | The host's write checks on a parent unit |
| `vdrive_device.c` | The exec device: making it, its vectors, the trackdisk commands |
| `vdrive_forward.c` | The requests sent to the parent, and their completion when the host hands them back |
| `vdrive_scsi.c` | A unit's `HD_SCSICMD`: the shared SCSI target (section 10) over the unit's view, its block operations drafted for the parent |
| `vdrive_unit.c` | Parent records and units: made, looked up, read, freed |

```mermaid
flowchart TD
    life["vdrive.c<br/>host lifecycle"]
    fence["vdrive_fence.c<br/>write checks"]
    dev["vdrive_device.c<br/>exec device"]
    fwd["vdrive_forward.c<br/>to the parent and back"]
    scsi["vdrive_scsi.c<br/>a unit's SCSI target"]
    unit["vdrive_unit.c<br/>parents and units"]
    entry["mounter.c<br/>virtual-drive listing"]
    target["scsi/, geometry/<br/>shared SCSI target and geometry"]
    life --> entry & dev & unit
    fence --> target & unit
    dev --> fwd & scsi & unit
    fwd --> scsi & target
    scsi --> target
    unit --> target
```

`vdrive_internal.h` carries the records the units share and states the locking
once; `../scsi/scsi_wire.h` lays out the SCSI CDBs, parameter lists and responses
as packed structures, which on a 68k read and write as they are. One lock guards
all the device's state: `Forbid()`, which on a PiStorm costs no access across
the Amiga bus where `Disable()` costs two. It is enough because nothing in the
device runs at interrupt level: rescans, change interrupts, the write checks,
and the requests to the parent, taken in the client's task and handed back in
the host's, are all task code, and so is an abort. A request reads its unit
once, on arrival, into a copy it works from to the end.

**Creation.** The device is made by the first refresh that finds a virtual
drive on any parent, and stays until the host expunges: units and parents are
never freed, only taken online and offline. Each parent unit is opened once,
from the host's task, at its first refresh.

**Forwarding.** A request to a virtual unit is not handed to the parent;
rewriting its device, unit, offset and reply port and restoring them afterwards
would be fragile. The device sends a request of its own: the same buffer and
length, at the virtual drive's offset, always as a 64-bit trackdisk command,
with the device's own port as its reply port. Its requests come from a pool,
four made with the device and more added when that many are in flight, so
there is no allocation per I/O. The trackdisk commands and the SCSI target
both only describe what goes to the parent; one sender sends it, and fails the
request at once when no request of its own can be had. An `AbortIO()` of a
forwarded request is passed on to the parent, which decides: a request still
queued there comes back aborted, one it is executing completes as usual. The
device keeps its requests in flight on a list for this, and for knowing when it
may go.

**Completion.** The host hands every finished request to the device before it
replies it (`VDriveComplete()`), from its own task; the device takes back its
own, recognised by the reply port, and completes the caller's request on the
spot. Nothing else brings them back: the reply port only marks them, and one
the host replied as a message would wait there for good, which the device
logs when it is asked to go. So the device needs neither a task nor an
interrupt, and the whole path runs under `Forbid()`.

**Cost.** Measured on the CM4, a request through the virtual device takes
about 1 µs longer than the same request sent to the parent directly,
whatever its size: a few hundred instructions and two `Forbid()` pairs. The first design completed requests from a software
interrupt on the reply port and took 45 µs: the interrupt's round trip through
the Amiga's interrupt hardware alone is about 30 µs, and every `Disable()` pair
5.6 µs, both being accesses across the Amiga bus on a PiStorm. A task of the
device's own would have cost a task switch, about as much. A write check on a
parent unit costs 0.2–0.3 µs, and nothing at all while no unit has a virtual
drive.

**Answered locally:** geometry (section 10), the change count and change
interrupts, `NSCMD_DEVICEQUERY`, and `HD_SCSICMD` through the shared target
(section 10): its READ and WRITE variants go to the parent as forwarded
requests, SYNCHRONIZE CACHE as an update. The last close of a unit
sends the parent a `CMD_UPDATE`.

**Write protection.** The blocks of a virtual drive with a unit are reachable
two ways, through its unit and through the parent, so on the parent they are
read-only to all but the virtual device; the fence is those units' own block
ranges, at most ten per parent. A virtual drive without a unit, past the ten
slots or too large for one, is reachable through the parent alone and stays
writable there. The host's write paths ask before every write; the device's
own forwarded requests, known by their reply port, pass. The check runs under `Forbid()`,
since a refresh may change the ranges while the parent's I/O task asks. A
medium that cannot be read takes the units offline but keeps the protection:
nothing says the blocks stopped being virtual drives.

## 10. The SCSI target and the geometry

`scsi/` is the `HD_SCSICMD` emulation every Emu68 block device shares, and
`geometry/` the geometry they report:
nvme.device's units, both virtual-drive devices, and usbscsi.device for what
its devices cannot answer. One target, so a client sees the same disk behind
each, and one place where the HD_SCSICMD contract is kept.

| Unit | Job |
|---|---|
| `scsi/scsi_wire.h` | The SCSI wire formats, packed and in the 68k's byte order |
| `scsi/scsi_target.c` | The emulated commands, as a table of handlers, and the completion every outcome goes through |
| `scsi/scsi_cdb.c` | CDB decoding: lengths, the block-addressing opcodes, their range |
| `scsi/scsi_inquiry.c` | REQUEST SENSE, INQUIRY and the VPD pages |
| `scsi/scsi_mode.c` | MODE SENSE with the geometry pages, READ CAPACITY 10/16 |
| `scsi/scsi_block.c` | READ, WRITE, VERIFY, SYNCHRONIZE CACHE and UNMAP, handed to the host |
| `scsi/scsi_target_internal.h` | What those files share: the command under emulation, the outcomes, the handlers' prototypes; not for hosts |
| `geometry/chs_geometry.c` | The geometry rule, which `TD_GETGEOMETRY` reports on every host as well |

**No I/O, no state.** The target decides; the host does. A command is answered
from the host's description of the unit, or handed back as one block operation
for the host's own I/O, so the same code serves a host that submits NVMe
commands, one that forwards trackdisk requests and one that passes SCSI to a
USB device. The unit's sense data is the host's, passed in. Nothing is
allocated or kept, so the target is ROM-clean and runs in whichever task the
host calls it from.

**One completion.** HD_SCSICMD's clients read `scsi_Actual`, `scsi_Status` and
the sense data, not only `io_Error`: HDToolBox 3.9 (hdwrench.library) takes a
block read only with `scsi_Actual` of 512 or more and status 0. nvme.device
before 1.9 never set `scsi_Actual` on its transfers, and no RDB was ever read
back (driver stack issue #25). So every outcome ends in `ScsiTargetDone()`,
the target's own and every transfer the host finishes; `ScsiTargetCommand()`
sets `scsi_Actual` to a transfer's full length before handing it over, so a
host that cannot count bytes still reports them.

**The geometry rule.** A disk that has no geometry of its own still needs one:
HDToolBox builds a drive type from MODE SENSE and READ CAPACITY, and
partitions in whole cylinders, which the RDB then records. The rule, in order:

- every field fits every place it goes: heads and sectors in a byte (MODE
  SENSE pages 4 and 5), cylinders in 24 bits (page 4), so the geometry covers
  up to about 557 TB of 512-byte blocks;
- a cylinder is a multiple of 4 KiB, so every cylinder boundary, and so every
  partition HDToolBox lays out, is 4 KiB-aligned; HDToolBox 3.2 rounds the
  blocks per cylinder of a disk over 2^23 blocks down to a multiple of 8
  (its release notes), which then changes nothing;
- no block past the last cylinder wherever the size has such a divisor; every
  IDEMA disk size, SD card size, CF card with 16 heads and virtual drive sized
  in MiB modelled gets one;
- the most alignment up to 1 MiB, for flash erase blocks;
- the largest cylinder up to 4 MiB that leaves at least 1024 cylinders, so a
  small card still partitions finely and the RDB's reserved cylinders stay
  small;
- sectors per track nearest 64; standard floppy sizes as those floppies.

A size with no fitting divisor (2 × a large prime) cannot be exact within 2^24
cylinders, and alignment comes before exactness: a count that is not a multiple
of 8 gives up its remainder. Exact but unaligned would lose more: HDToolBox
3.2's rounding cuts thousands of blocks off such a cylinder. On arbitrary sizes
the loss stays at 7 blocks below 64 GiB, a few dozen up to 2 TiB.

**Cost.** The search tries each cylinder size in 4 KiB steps up to 255 × 255
blocks, at most about 8,100, one division each; it stops at the cap once it has
an exact size (about 1,000 sizes for an IDEMA disk). Each size that ranks
better is split into a track size by searching outward from 64, a few
divisions. Measured on an emulated 68020 (vamos, `-m68020 -O3`): a 256 GB disk
takes 0.4 M cycles exactly sized and 3.2 M at worst, 0.23 s at 14 MHz; above
2 TiB every division is 64-bit in software, 7.2 M cycles, 0.5 s. usbscsi.device
computes it once per medium; nvme.device and the virtual drives, under Emu68,
per request, in well under a millisecond.

**Tests.** The rule has a golden table, invariants over generated media
populations and an exhaustive oracle; the target a test per command and
outcome, with the wire offsets the tools read checked apart from the byte
order. Both build for the host with sanitizers and for the 68k under vamos,
where the structures are the wire.
