#pragma once
#include <storage/storage.h>

bool int_backup_create(Storage* storage, const char* archive_path);
bool int_backup_unpack(Storage* storage, const char* archive_path);
