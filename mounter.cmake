# SPDX-License-Identifier: BSD-2-Clause
# The mounter's sources, for a host to add to its target: include() this file,
# then list the components it uses, each with the ones it needs:
#   ${MOUNTER_SOURCES}   mount/: MountDrive(), bootpoint.S included;
#                        ${MOUNTER_C_SOURCES} is its C files alone, for
#                        per-file compile options
#   ${GEOMETRY_SOURCES}  geometry/: the geometry a block device reports
#   ${SCSI_SOURCES}      scsi/: the HD_SCSICMD target; needs GEOMETRY
#   ${VDRIVE_SOURCES}    vdrive/: the virtual drives' device; needs MOUNTER,
#                        GEOMETRY and SCSI
# All but bootpoint.S are C files. Hosts add this directory to their include
# path, or include the headers by their path from it (mount/mounter.h, ...).
set(MOUNTER_C_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/mount/mounter.c
    ${CMAKE_CURRENT_LIST_DIR}/mount/mounter_io.c
    ${CMAKE_CURRENT_LIST_DIR}/mount/mounter_fs.c
    ${CMAKE_CURRENT_LIST_DIR}/mount/mounter_volume.c
    ${CMAKE_CURRENT_LIST_DIR}/mount/mounter_table.c
    ${CMAKE_CURRENT_LIST_DIR}/mount/mounter_hunk.c
    ${CMAKE_CURRENT_LIST_DIR}/mount/mounter_rdb.c
    ${CMAKE_CURRENT_LIST_DIR}/mount/mounter_legacy.c
    ${CMAKE_CURRENT_LIST_DIR}/mount/mounter_cd.c)
set(MOUNTER_SOURCES ${MOUNTER_C_SOURCES} ${CMAKE_CURRENT_LIST_DIR}/mount/bootpoint.S)
set(GEOMETRY_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/geometry/chs_geometry.c)
set(SCSI_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/scsi/scsi_target.c
    ${CMAKE_CURRENT_LIST_DIR}/scsi/scsi_cdb.c
    ${CMAKE_CURRENT_LIST_DIR}/scsi/scsi_inquiry.c
    ${CMAKE_CURRENT_LIST_DIR}/scsi/scsi_mode.c
    ${CMAKE_CURRENT_LIST_DIR}/scsi/scsi_block.c)
set(VDRIVE_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/vdrive/vdrive.c
    ${CMAKE_CURRENT_LIST_DIR}/vdrive/vdrive_fence.c
    ${CMAKE_CURRENT_LIST_DIR}/vdrive/vdrive_device.c
    ${CMAKE_CURRENT_LIST_DIR}/vdrive/vdrive_forward.c
    ${CMAKE_CURRENT_LIST_DIR}/vdrive/vdrive_scsi.c
    ${CMAKE_CURRENT_LIST_DIR}/vdrive/vdrive_unit.c)
