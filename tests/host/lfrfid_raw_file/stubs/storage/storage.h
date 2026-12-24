#pragma once

typedef struct Storage Storage;

typedef enum {
    FSAM_READ = 1 << 0,
    FSAM_WRITE = 1 << 1,
    FSAM_READ_WRITE = FSAM_READ | FSAM_WRITE,
} FS_AccessMode;

typedef enum {
    FSOM_OPEN_EXISTING = 1,
    FSOM_CREATE_ALWAYS = 2,
} FS_OpenMode;
