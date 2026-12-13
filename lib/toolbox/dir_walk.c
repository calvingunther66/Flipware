#include "dir_walk.h"
#include <m-list.h>

#if DIR_WALK_MAX_OPEN_DIRS < 1
#error "DIR_WALK_MAX_OPEN_DIRS must be at least 1"
#endif

#define MAX_NAME_LEN 254

LIST_DEF(DirIndexList, uint32_t);

struct DirWalk {
    Storage* storage;
    File* files[DIR_WALK_MAX_OPEN_DIRS];
    size_t open_depth;
    FuriString* path;
    DirIndexList_t index_list;
    uint32_t current_index;
    FS_Error last_error;
    bool recursive;
    DirWalkFilterCb filter_cb;
    void* filter_context;
    const char** recurse_filter;
    size_t recurse_filter_count;
};

static void dir_walk_path_pop(FuriString* path) {
    size_t last_char = furi_string_search_rchar(path, '/');
    if(last_char != FURI_STRING_FAILURE) {
        furi_string_left(path, last_char);
    }
}

static void dir_walk_close_handles(DirWalk* dir_walk, bool free_handles) {
    for(size_t i = DIR_WALK_MAX_OPEN_DIRS; i > 0; i--) {
        File* file = dir_walk->files[i - 1];
        if(file != NULL) {
            if(storage_file_is_open(file)) {
                storage_dir_close(file);
            }
            if(free_handles) {
                storage_file_free(file);
                dir_walk->files[i - 1] = NULL;
            }
        }
    }
    dir_walk->open_depth = 0;
}

DirWalk* dir_walk_alloc(Storage* storage) {
    furi_check(storage);

    DirWalk* dir_walk = malloc(sizeof(DirWalk));
    memset(dir_walk, 0, sizeof(DirWalk));
    dir_walk->storage = storage;
    dir_walk->path = furi_string_alloc();
    dir_walk->files[0] = storage_file_alloc(storage);
    dir_walk->open_depth = 0;
    DirIndexList_init(dir_walk->index_list);
    dir_walk->current_index = 0;
    dir_walk->last_error = FSE_OK;
    dir_walk->recursive = true;
    dir_walk->filter_cb = NULL;
    dir_walk->filter_context = NULL;
    dir_walk->recurse_filter = NULL;
    dir_walk->recurse_filter_count = 0;
    return dir_walk;
}

void dir_walk_free(DirWalk* dir_walk) {
    furi_check(dir_walk);

    dir_walk_close(dir_walk);
    furi_string_free(dir_walk->path);
    DirIndexList_clear(dir_walk->index_list);
    free(dir_walk);
}

void dir_walk_set_recursive(DirWalk* dir_walk, bool recursive) {
    furi_check(dir_walk);
    dir_walk->recursive = recursive;
}

void dir_walk_set_filter_cb(DirWalk* dir_walk, DirWalkFilterCb cb, void* context) {
    furi_check(dir_walk);
    dir_walk->filter_cb = cb;
    dir_walk->filter_context = context;
}

void dir_walk_set_recurse_filter(DirWalk* dir_walk, const char** array, size_t count) {
    furi_check(dir_walk);
    dir_walk->recurse_filter = array;
    dir_walk->recurse_filter_count = count;
}

bool dir_walk_open(DirWalk* dir_walk, const char* path) {
    furi_check(dir_walk);

    if(dir_walk->open_depth > 0 || DirIndexList_size(dir_walk->index_list) > 0) {
        dir_walk_close(dir_walk);
    }

    if(dir_walk->files[0] == NULL) {
        dir_walk->files[0] = storage_file_alloc(dir_walk->storage);
    }

    furi_string_set(dir_walk->path, path);
    dir_walk->current_index = 0;

    if(storage_dir_open(dir_walk->files[0], path)) {
        dir_walk->open_depth = 1;
        dir_walk->last_error = FSE_OK;
        return true;
    } else {
        dir_walk->last_error = storage_file_get_error(dir_walk->files[0]);
        storage_dir_close(dir_walk->files[0]);
        dir_walk->open_depth = 0;
        return false;
    }
}

static bool dir_walk_filter(DirWalk* dir_walk, const char* name, FileInfo* fileinfo) {
    if(dir_walk->filter_cb) {
        return dir_walk->filter_cb(name, fileinfo, dir_walk->filter_context);
    } else {
        return true;
    }
}

static DirWalkResult
    dir_walk_iter(DirWalk* dir_walk, FuriString* return_path, FileInfo* fileinfo) {
    if(dir_walk->open_depth == 0) {
        if(dir_walk->last_error == FSE_NOT_EXIST) {
            return DirWalkLast;
        }
        if(dir_walk->last_error == FSE_OK) {
            dir_walk->last_error = FSE_INVALID_PARAMETER;
        }
        return DirWalkError;
    }

    DirWalkResult result = DirWalkError;
    char* name = malloc(MAX_NAME_LEN);
    FileInfo info;
    bool end = false;

    while(!end) {
        File* top = dir_walk->files[dir_walk->open_depth - 1];
        storage_dir_read(top, &info, name, MAX_NAME_LEN);
        FS_Error error = storage_file_get_error(top);
        dir_walk->last_error = error;

        if(error == FSE_OK) {
            result = DirWalkOK;
            dir_walk->current_index++;

            if(dir_walk_filter(dir_walk, name, &info)) {
                if(return_path != NULL) {
                    furi_string_printf( //-V576
                        return_path,
                        "%s/%s",
                        furi_string_get_cstr(dir_walk->path),
                        name);
                }

                if(fileinfo != NULL) {
                    memcpy(fileinfo, &info, sizeof(FileInfo));
                }

                end = true;
            }

            if(file_info_is_dir(&info) && dir_walk->recursive) {
                furi_string_cat_printf(dir_walk->path, "/%s", name);

                bool filter = false;
                for(size_t i = 0; i < dir_walk->recurse_filter_count; i++) {
                    if(furi_string_equal_str(dir_walk->path, dir_walk->recurse_filter[i])) {
                        filter = true;
                        break;
                    }
                }

                if(filter) {
                    // reset path
                    dir_walk_path_pop(dir_walk->path);
                } else if(dir_walk->open_depth < DIR_WALK_MAX_OPEN_DIRS) {
                    // step into using next open handle slot
                    if(dir_walk->files[dir_walk->open_depth] == NULL) {
                        dir_walk->files[dir_walk->open_depth] =
                            storage_file_alloc(dir_walk->storage);
                    }
                    File* child = dir_walk->files[dir_walk->open_depth];
                    if(storage_dir_open(child, furi_string_get_cstr(dir_walk->path))) {
                        dir_walk->open_depth++;
                        dir_walk->current_index = 0;
                    } else {
                        dir_walk->last_error = storage_file_get_error(child);
                        dir_walk_path_pop(dir_walk->path);
                        dir_walk_close_handles(dir_walk, false);
                        result = DirWalkError;
                        end = true;
                    }
                } else {
                    // at handle cap: save index and reuse top handle
                    DirIndexList_push_back(dir_walk->index_list, dir_walk->current_index);
                    dir_walk->current_index = 0;
                    storage_dir_close(top);
                    if(!storage_dir_open(top, furi_string_get_cstr(dir_walk->path))) {
                        dir_walk->last_error = storage_file_get_error(top);
                        dir_walk_close_handles(dir_walk, false);
                        result = DirWalkError;
                        end = true;
                    }
                }
            }
        } else if(error == FSE_NOT_EXIST) {
            if(DirIndexList_size(dir_walk->index_list) > 0) {
                // step out beyond handle cap: reopen parent on top handle and rewind
                uint32_t index;
                DirIndexList_pop_back(&index, dir_walk->index_list);
                dir_walk->current_index = 0;

                storage_dir_close(top);
                dir_walk_path_pop(dir_walk->path);

                if(!storage_dir_open(top, furi_string_get_cstr(dir_walk->path))) {
                    dir_walk->last_error = storage_file_get_error(top);
                    dir_walk_close_handles(dir_walk, false);
                    result = DirWalkError;
                    end = true;
                } else {
                    // rewind
                    while(true) {
                        if(index == dir_walk->current_index) {
                            result = DirWalkOK;
                            break;
                        }

                        if(!storage_dir_read(top, &info, name, MAX_NAME_LEN)) {
                            dir_walk->last_error = storage_file_get_error(top);
                            dir_walk_close_handles(dir_walk, false);
                            result = DirWalkError;
                            end = true;
                            break;
                        }

                        dir_walk->current_index++;
                    }
                }
            } else if(dir_walk->open_depth > 1) {
                // step out within handle cap: close child and resume parent directly
                storage_dir_close(top);
                dir_walk->open_depth--;
                dir_walk_path_pop(dir_walk->path);
            } else {
                // last
                dir_walk_close_handles(dir_walk, false);
                result = DirWalkLast;
                end = true;
            }
        } else {
            dir_walk_close_handles(dir_walk, false);
            result = DirWalkError;
            end = true;
        }
    }

    free(name);
    return result;
}

FS_Error dir_walk_get_error(DirWalk* dir_walk) {
    furi_check(dir_walk);
    return dir_walk->last_error;
}

DirWalkResult dir_walk_read(DirWalk* dir_walk, FuriString* return_path, FileInfo* fileinfo) {
    furi_check(dir_walk);
    return dir_walk_iter(dir_walk, return_path, fileinfo);
}

void dir_walk_close(DirWalk* dir_walk) {
    furi_check(dir_walk);
    dir_walk_close_handles(dir_walk, true);
    DirIndexList_reset(dir_walk->index_list);
    furi_string_reset(dir_walk->path);
    dir_walk->current_index = 0;
}
