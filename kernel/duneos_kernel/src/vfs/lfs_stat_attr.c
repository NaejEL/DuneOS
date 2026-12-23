/*
 * The LittleFS core with one added function. lfs.c is included, not patched: the
 * submodule stays at its commit, and the helpers the walk needs are static in it.
 */

#include "../../../../third_party/littlefs/lfs.c"

#include "lfs_stat_attr.h"

int duneos_lfs_stat_mtime(lfs_t *lfs, const char *path, struct lfs_info *info,
                          uint8_t type, time_t *mtime)
{
    int err = LFS_LOCK(lfs->cfg);
    if (err) {
        return err;
    }

    lfs_mdir_t cwd;
    lfs_stag_t tag = lfs_dir_find(lfs, &cwd, &path, NULL);
    if (tag < 0) {
        LFS_UNLOCK(lfs->cfg);
        return (int)tag;
    }

    if (strchr(path, '/') != NULL && lfs_tag_type3(tag) != LFS_TYPE_DIR) {
        LFS_UNLOCK(lfs->cfg);
        return LFS_ERR_NOTDIR;
    }

    err = lfs_dir_getinfo(lfs, &cwd, lfs_tag_id(tag), info);
    if (err) {
        LFS_UNLOCK(lfs->cfg);
        return err;
    }

    uint16_t id = lfs_tag_id(tag);
    *mtime = 0;
    if (id == 0x3ff) {
        id = 0;
        err = lfs_dir_fetch(lfs, &cwd, lfs->root);
    }
    if (!err) {
        tag = lfs_dir_get(lfs, &cwd, LFS_MKTAG(0x7ff, 0x3ff, 0),
                LFS_MKTAG(LFS_TYPE_USERATTR + type,
                    id, lfs_min(sizeof(*mtime), lfs->attr_max)),
                mtime);
        err = tag < 0 ? (int)tag : 0;
    }
    if (err) {
        *mtime = (time_t)-1;
    }

    LFS_UNLOCK(lfs->cfg);
    return 0;
}
