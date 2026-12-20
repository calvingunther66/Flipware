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

static bool dir_has_exact_name(const char* dir_path, const char* expected_name) {
    DIR dp;
    FILINFO fno;
    assert(f_opendir(&dp, dir_path) == FR_OK);
    bool found = false;
    while(f_readdir(&dp, &fno) == FR_OK && fno.fname[0] != '\0') {
        if(strcmp(fno.fname, expected_name) == 0) {
            found = true;
            break;
        }
    }
    assert(f_closedir(&dp) == FR_OK);
    return found;
}

static void write_file(const char* path, const char* payload) {
    FIL f;
    UINT bw = 0;
    assert(f_open(&f, path, FA_CREATE_NEW | FA_WRITE) == FR_OK);
    assert(f_write(&f, payload, (UINT)strlen(payload), &bw) == FR_OK);
    assert(bw == strlen(payload));
    assert(f_close(&f) == FR_OK);
}

static void assert_file_content(const char* path, const char* expected) {
    FIL f;
    char buf[64] = {0};
    UINT br = 0;
    assert(f_open(&f, path, FA_READ) == FR_OK);
    assert(f_read(&f, buf, sizeof(buf) - 1, &br) == FR_OK);
    assert(f_close(&f) == FR_OK);
    assert(br == strlen(expected));
    assert(strcmp(buf, expected) == 0);
}

static void test_case_rename_on_fs(
    const char* label,
    BYTE fs_opt,
    uint32_t sectors,
    DWORD au,
    BYTE expected_fs_type) {
    ram_disk_sectors = sectors;
    ram_disk = calloc(sectors, SECTOR_SIZE);
    assert(ram_disk != NULL);

    BYTE work[4096];
    assert(f_mkfs("0:", fs_opt | FM_SFD, au, work, sizeof(work)) == FR_OK);

    FATFS fs;
    assert(f_mount(&fs, "0:", 1) == FR_OK);
    assert(fs.fs_type == expected_fs_type);

    assert(f_mkdir("0:/case_dir") == FR_OK);

    // 1. Short 8.3 name: lower -> mixed -> upper -> lower
    write_file("0:/case_dir/file.txt", "payload-83");
    assert(dir_has_exact_name("0:/case_dir", "file.txt"));

    assert(f_rename("0:/case_dir/file.txt", "0:/case_dir/File.Txt") == FR_OK);
    assert(dir_has_exact_name("0:/case_dir", "File.Txt"));
    assert(!dir_has_exact_name("0:/case_dir", "file.txt"));
    assert_file_content("0:/case_dir/File.Txt", "payload-83");

    assert(f_rename("0:/case_dir/File.Txt", "0:/case_dir/FILE.TXT") == FR_OK);
    assert(dir_has_exact_name("0:/case_dir", "FILE.TXT"));
    assert(!dir_has_exact_name("0:/case_dir", "File.Txt"));
    assert_file_content("0:/case_dir/FILE.TXT", "payload-83");

    assert(f_rename("0:/case_dir/FILE.TXT", "0:/case_dir/file.txt") == FR_OK);
    assert(dir_has_exact_name("0:/case_dir", "file.txt"));
    assert(!dir_has_exact_name("0:/case_dir", "FILE.TXT"));
    assert_file_content("0:/case_dir/file.txt", "payload-83");

    // 2. Long filename (LFN): lower -> mixed -> upper
    write_file("0:/case_dir/my_long_capture_name.sub", "payload-lfn");
    assert(dir_has_exact_name("0:/case_dir", "my_long_capture_name.sub"));

    assert(
        f_rename("0:/case_dir/my_long_capture_name.sub", "0:/case_dir/My_Long_Capture_Name.sub") ==
        FR_OK);
    assert(dir_has_exact_name("0:/case_dir", "My_Long_Capture_Name.sub"));
    assert(!dir_has_exact_name("0:/case_dir", "my_long_capture_name.sub"));
    assert_file_content("0:/case_dir/My_Long_Capture_Name.sub", "payload-lfn");

    // 3. Collision with a different existing file must return FR_EXIST
    assert(f_rename("0:/case_dir/file.txt", "0:/case_dir/MY_LONG_CAPTURE_NAME.SUB") == FR_EXIST);
    assert(dir_has_exact_name("0:/case_dir", "file.txt"));
    assert(dir_has_exact_name("0:/case_dir", "My_Long_Capture_Name.sub"));

    assert(f_mount(NULL, "0:", 0) == FR_OK);
    free(ram_disk);
    ram_disk = NULL;
    ram_disk_sectors = 0;

    printf("PASS: FatFS case-only rename on %s\n", label);
}

int main(void) {
    test_case_rename_on_fs("FAT32", FM_FAT32, 66560u, 512u, FS_FAT32);
    test_case_rename_on_fs("exFAT", FM_EXFAT, 32768u, 32768u, FS_EXFAT);
    return 0;
}
