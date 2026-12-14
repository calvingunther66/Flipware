#pragma once
#include <furi.h>
#define EXT_PATH(x)             "/ext/" x
#define STORAGE_EXT_PATH_PREFIX "/ext"
#define STORAGE_INT_PATH_PREFIX "/int"
#define STORAGE_MNT_PATH_PREFIX "/mnt"
typedef int FS_Error;
typedef struct File File;
typedef struct Storage Storage;
