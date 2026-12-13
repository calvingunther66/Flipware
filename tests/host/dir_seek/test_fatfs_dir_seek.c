#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ff.h"
#include "diskio.h"

#define SECTOR_SIZE 512u

static uint8_t* ram_disk = NULL;
static uint32_t ram_disk_sectors = 0;

DSTATUS disk_status(BYTE pdrv) {
    (void)pdrv;
    return ram_disk ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv) {
    (void)pdrv;
    return ram_disk ? 0 : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE* buff, DWORD sector, UINT count) {
    (void)pdrv;
    if(!ram_disk || sector + count > ram_disk_sectors) {
        return RES_PARERR;
    }
    memcpy(buff, ram_disk + (size_t)sector * SECTOR_SIZE, (size_t)count * SECTOR_SIZE);
    return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE* buff, DWORD sector, UINT count) {
    (void)pdrv;
    if(!ram_disk || sector + count > ram_disk_sectors) {
        return RES_PARERR;
    }
    memcpy(ram_disk + (size_t)sector * SECTOR_SIZE, buff, (size_t)count * SECTOR_SIZE);
    return RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void* buff) {
    (void)pdrv;
    switch(cmd) {
    case CTRL_SYNC:
        return RES_OK;
    case GET_SECTOR_COUNT:
        *(DWORD*)buff = ram_disk_sectors;
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD*)buff = SECTOR_SIZE;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD*)buff = 1;
        return RES_OK;
    default:
        return RES_PARERR;
    }
}

DWORD get_fattime(void) {
    return ((DWORD)(2026 - 1980) << 25) | ((DWORD)1 << 21) | ((DWORD)1 << 16);
}

typedef struct {
    char name[256];
    BYTE fattrib;
    DWORD offset;
} DirEntryRec;

static void test_dir_tell_seek_on_fs(
    const char* label,
    BYTE fs_opt,
    uint32_t sectors,
    DWORD au,
    BYTE expected_fs_type) {
    ram_disk_sectors = sectors;
    ram_disk = calloc(sectors, SECTOR_SIZE);
    assert(ram_disk != NULL);

    BYTE work[4096];
    FRESULT res = f_mkfs("0:", fs_opt | FM_SFD, au, work, sizeof(work));
    if(res != FR_OK) {
        fprintf(stderr, "%s: f_mkfs failed: %d\n", label, res);
    }
    assert(res == FR_OK);

    FATFS fs;
    res = f_mount(&fs, "0:", 1);
    assert(res == FR_OK);
    assert(fs.fs_type == expected_fs_type);

    const char* dir_path = "0:/bigdir";
    res = f_mkdir(dir_path);
    assert(res == FR_OK);

    // Populate 120 entries (short names, long LFN names, subdirs) to span multiple clusters
    const int total_created = 120;
    for(int i = 0; i < total_created; i++) {
        char path[256];
        if(i >= 112) {
            snprintf(path, sizeof(path), "%s/sub_%03d_directory_name", dir_path, i);
            res = f_mkdir(path);
            if(res != FR_OK) fprintf(stderr, "%s: f_mkdir(%d) failed: %d\n", label, i, res);
            assert(res == FR_OK);
        } else if(i % 2 == 0) {
            snprintf(path, sizeof(path), "%s/f%03d.sub", dir_path, i);
            FIL f;
            res = f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE);
            if(res != FR_OK) fprintf(stderr, "%s: f_open(%d) failed: %d\n", label, i, res);
            assert(res == FR_OK);
            res = f_close(&f);
            if(res != FR_OK) fprintf(stderr, "%s: f_close(%d) failed: %d\n", label, i, res);
            assert(res == FR_OK);
        } else {
            snprintf(
                path,
                sizeof(path),
                "%s/long_signal_capture_name_%03d_with_lfn_slots.sub",
                dir_path,
                i);
            FIL f;
            res = f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE);
            if(res != FR_OK) fprintf(stderr, "%s: f_open(%d) failed: %d\n", label, i, res);
            assert(res == FR_OK);
            res = f_close(&f);
            if(res != FR_OK) fprintf(stderr, "%s: f_close(%d) failed: %d\n", label, i, res);
            assert(res == FR_OK);
        }
    }

    // Delete a few entries to exercise deleted directory slots
    const int to_delete[] = {5, 25, 49, 73, 100};
    for(size_t i = 0; i < sizeof(to_delete) / sizeof(to_delete[0]); i++) {
        int idx = to_delete[i];
        char path[256];
        if(idx % 2 == 0) {
            snprintf(path, sizeof(path), "%s/f%03d.sub", dir_path, idx);
        } else {
            snprintf(
                path,
                sizeof(path),
                "%s/long_signal_capture_name_%03d_with_lfn_slots.sub",
                dir_path,
                idx);
        }
        res = f_unlink(path);
        assert(res == FR_OK);
    }

    const int expected_count = total_created - (int)(sizeof(to_delete) / sizeof(to_delete[0]));
    DirEntryRec* ref = calloc((size_t)expected_count, sizeof(DirEntryRec));
    assert(ref != NULL);

    // Reference scan recording dptr BEFORE each entry
    DIR dp;
    res = f_opendir(&dp, dir_path);
    assert(res == FR_OK);
    assert(f_telldir(&dp) == 0);

    int count = 0;
    for(;;) {
        DWORD pos = f_telldir(&dp);
        FILINFO fno;
        res = f_readdir(&dp, &fno);
        assert(res == FR_OK);
        if(fno.fname[0] == '\0') {
            break;
        }
        assert(count < expected_count);
        strncpy(ref[count].name, fno.fname, sizeof(ref[count].name) - 1);
        ref[count].fattrib = fno.fattrib;
        ref[count].offset = pos;
        count++;
    }
    assert(count == expected_count);
    res = f_closedir(&dp);
    assert(res == FR_OK);

    // Verify closed DIR returns 0 on f_telldir and FR_INVALID_OBJECT on f_seekdir
    assert(f_telldir(&dp) == 0);
    assert(f_seekdir(&dp, 0) == FR_INVALID_OBJECT);

    // Reopen fresh and verify seeking to checkpoints in arbitrary order (forward, backward, end, start)
    res = f_opendir(&dp, dir_path);
    assert(res == FR_OK);

    const int seek_targets[] = {100, 25, 75, 114, 50, 0, 1, 63};
    for(size_t s = 0; s < sizeof(seek_targets) / sizeof(seek_targets[0]); s++) {
        int start = seek_targets[s];
        res = f_seekdir(&dp, ref[start].offset);
        assert(res == FR_OK);
        assert(f_telldir(&dp) == ref[start].offset);

        for(int i = start; i < count; i++) {
            FILINFO fno;
            res = f_readdir(&dp, &fno);
            assert(res == FR_OK);
            assert(fno.fname[0] != '\0');
            assert(strcmp(fno.fname, ref[i].name) == 0);
            assert(fno.fattrib == ref[i].fattrib);
        }
        FILINFO eof_fno;
        res = f_readdir(&dp, &eof_fno);
        assert(res == FR_OK);
        assert(eof_fno.fname[0] == '\0');
    }

    // Invalid unaligned offset must fail, and rewind must recover
    assert(f_seekdir(&dp, 1) == FR_INT_ERR);
    assert(f_seekdir(&dp, 0x7FFFFFF0u) == FR_INT_ERR);
    res = f_readdir(&dp, NULL);
    assert(res == FR_OK);
    assert(f_telldir(&dp) == 0);
    {
        FILINFO fno;
        res = f_readdir(&dp, &fno);
        assert(res == FR_OK);
        assert(strcmp(fno.fname, ref[0].name) == 0);
    }

    res = f_closedir(&dp);
    assert(res == FR_OK);

    f_mount(NULL, "0:", 0);
    free(ref);
    free(ram_disk);
    ram_disk = NULL;
    ram_disk_sectors = 0;

    printf("  [PASS] %s: %d entries verified with f_telldir/f_seekdir\n", label, count);
}

int main(void) {
    printf("Testing FatFS f_telldir / f_seekdir...\n");
    test_dir_tell_seek_on_fs("FAT32", FM_FAT32, 66560u, 512u, FS_FAT32);
    test_dir_tell_seek_on_fs("exFAT", FM_EXFAT, 32768u, 32768u, FS_EXFAT);
    printf("FatFS f_telldir / f_seekdir tests passed!\n");
    return 0;
}
