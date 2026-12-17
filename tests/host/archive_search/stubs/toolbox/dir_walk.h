#pragma once
#include <furi.h>
#include <storage/storage.h>

typedef struct DirWalk DirWalk;

typedef enum {
    DirWalkOK,
    DirWalkLast,
    DirWalkError,
} DirWalkResult;

DirWalk* dir_walk_alloc(Storage* storage);
void dir_walk_free(DirWalk* dir_walk);
void dir_walk_set_recurse_filter(DirWalk* dir_walk, const char** filter, size_t filter_count);
bool dir_walk_open(DirWalk* dir_walk, const char* path);
DirWalkResult dir_walk_read(DirWalk* dir_walk, FuriString* return_path, FileInfo* fileinfo);
