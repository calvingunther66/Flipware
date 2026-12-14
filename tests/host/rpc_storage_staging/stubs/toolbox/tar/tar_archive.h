#pragma once
#include <storage/storage.h>

typedef struct TarArchive TarArchive;
typedef int TarOpenMode;

TarArchive* tar_archive_alloc(Storage* storage);
void tar_archive_free(TarArchive* archive);
TarOpenMode tar_archive_get_mode_for_path(const char* path);
bool tar_archive_open(TarArchive* archive, const char* path, TarOpenMode mode);
bool tar_archive_unpack_to(TarArchive* archive, const char* destination, void* cb);
