/* Host stand-in for duneos/vfs.h: the real one pulls in board_config.h and the SD driver. */
#ifndef HOST_STUB_DUNEOS_VFS_H
#define HOST_STUB_DUNEOS_VFS_H

int duneos_vfs_mount_tmp(void);

#endif
