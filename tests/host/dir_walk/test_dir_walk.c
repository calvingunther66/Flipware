#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#include <furi.h>
#include <toolbox/dir_walk.h>

/* --------------------------------------------------------------------------
 * Minimal in-memory mock Storage implementing Flipware's storage_dir_* API
 * -------------------------------------------------------------------------- */

#define MOCK_MAX_NODES 512
#define MOCK_MAX_NAME  128
#define MOCK_MAX_PATH  512
#define MOCK_MAX_OPEN  64

typedef struct {
    char path[MOCK_MAX_PATH];
    char name[MOCK_MAX_NAME];
    int parent;
    bool is_dir;
    uint64_t size;
} MockNode;

struct File {
    Storage* storage;
    bool is_open;
    int dir_node;
    int next_child_idx;
    FS_Error error_id;
    char open_path[MOCK_MAX_PATH];
    bool registered_in_storage;
};

struct Storage {
    MockNode nodes[MOCK_MAX_NODES];
    int node_count;

    File* open_files[MOCK_MAX_OPEN];
    size_t open_files_count;
    size_t peak_open_files;

    size_t allocated_files_count;
    size_t peak_allocated_files;

    size_t dir_open_calls;
    size_t dir_close_calls;
    size_t dir_read_calls;

    /* Error injection */
    const char* fail_open_path;
    FS_Error fail_open_error;
    size_t fail_open_on_call; /* 1-based; 0 = disabled */
    size_t fail_read_on_call; /* 1-based; 0 = disabled */
    FS_Error fail_read_error;
};

bool file_info_is_dir(const FileInfo* file_info) {
    return (file_info->flags & FSF_DIRECTORY) != 0;
}

static void mock_storage_reset(Storage* s) {
    memset(s, 0, sizeof(*s));
}

static void mock_storage_reset_stats(Storage* s) {
    s->peak_open_files = s->open_files_count;
    s->peak_allocated_files = s->allocated_files_count;
    s->dir_open_calls = 0;
    s->dir_close_calls = 0;
    s->dir_read_calls = 0;
    s->fail_open_path = NULL;
    s->fail_open_error = FSE_OK;
    s->fail_open_on_call = 0;
    s->fail_read_on_call = 0;
    s->fail_read_error = FSE_OK;
}

static int mock_find_node(Storage* s, const char* path) {
    for(int i = 0; i < s->node_count; i++) {
        if(strcmp(s->nodes[i].path, path) == 0) {
            return i;
        }
    }
    return -1;
}

static int mock_add_node(Storage* s, const char* path, bool is_dir, uint64_t size) {
    int existing = mock_find_node(s, path);
    if(existing >= 0) return existing;

    furi_check(s->node_count < MOCK_MAX_NODES);
    int idx = s->node_count++;
    MockNode* n = &s->nodes[idx];
    snprintf(n->path, sizeof(n->path), "%s", path);
    n->is_dir = is_dir;
    n->size = size;

    const char* slash = strrchr(path, '/');
    if(slash == NULL || slash == path) {
        n->parent = -1;
        snprintf(n->name, sizeof(n->name), "%s", slash ? slash + 1 : path);
    } else {
        char parent_path[MOCK_MAX_PATH];
        size_t plen = (size_t)(slash - path);
        furi_check(plen < sizeof(parent_path));
        memcpy(parent_path, path, plen);
        parent_path[plen] = '\0';
        n->parent = mock_find_node(s, parent_path);
        snprintf(n->name, sizeof(n->name), "%s", slash + 1);
    }
    return idx;
}

static void mock_mkdir_p(Storage* s, const char* path) {
    char buf[MOCK_MAX_PATH];
    snprintf(buf, sizeof(buf), "%s", path);
    for(char* p = buf + 1; *p; p++) {
        if(*p == '/') {
            *p = '\0';
            mock_add_node(s, buf, true, 0);
            *p = '/';
        }
    }
    mock_add_node(s, buf, true, 0);
}

static void mock_add_file(Storage* s, const char* path, uint64_t size) {
    const char* slash = strrchr(path, '/');
    if(slash != NULL && slash != path) {
        char parent[MOCK_MAX_PATH];
        size_t plen = (size_t)(slash - path);
        furi_check(plen < sizeof(parent));
        memcpy(parent, path, plen);
        parent[plen] = '\0';
        mock_mkdir_p(s, parent);
    }
    mock_add_node(s, path, false, size);
}

static bool mock_path_already_open(Storage* s, const char* path) {
    for(size_t i = 0; i < s->open_files_count; i++) {
        if(strcmp(s->open_files[i]->open_path, path) == 0) {
            return true;
        }
    }
    return false;
}

File* storage_file_alloc(Storage* storage) {
    furi_check(storage);
    File* file = calloc(1, sizeof(File));
    furi_check(file);
    file->storage = storage;
    file->is_open = false;
    file->dir_node = -1;
    file->error_id = FSE_OK;
    storage->allocated_files_count++;
    if(storage->allocated_files_count > storage->peak_allocated_files) {
        storage->peak_allocated_files = storage->allocated_files_count;
    }
    return file;
}

void storage_file_free(File* file) {
    furi_check(file);
    Storage* s = file->storage;
    if(file->is_open) {
        storage_dir_close(file);
    }
    furi_check(s->allocated_files_count > 0);
    s->allocated_files_count--;
    free(file);
}

bool storage_file_is_open(File* file) {
    furi_check(file);
    return file->is_open;
}

FS_Error storage_file_get_error(File* file) {
    furi_check(file);
    return file->error_id;
}

bool storage_dir_open(File* file, const char* path) {
    furi_check(file);
    furi_check(path);
    Storage* s = file->storage;
    s->dir_open_calls++;

    /* Like storage_dir_open_internal, mark open even on failure so callers MUST close */
    file->is_open = true;
    file->dir_node = -1;
    file->next_child_idx = 0;
    snprintf(file->open_path, sizeof(file->open_path), "%s", path);

    if(mock_path_already_open(s, path)) {
        file->error_id = FSE_ALREADY_OPEN;
        return false;
    }

    /* Register in open_files list like storage_process_dir_open */
    furi_check(s->open_files_count < MOCK_MAX_OPEN);
    s->open_files[s->open_files_count++] = file;
    file->registered_in_storage = true;
    if(s->open_files_count > s->peak_open_files) {
        s->peak_open_files = s->open_files_count;
    }

    if(s->fail_open_on_call > 0 && s->dir_open_calls == s->fail_open_on_call) {
        file->error_id = s->fail_open_error;
        return false;
    }

    if(s->fail_open_path != NULL && strcmp(s->fail_open_path, path) == 0) {
        file->error_id = s->fail_open_error;
        return false;
    }

    int idx = mock_find_node(s, path);
    if(idx < 0 || !s->nodes[idx].is_dir) {
        file->error_id = FSE_NOT_EXIST;
        return false;
    }

    file->dir_node = idx;
    file->next_child_idx = 0;
    file->error_id = FSE_OK;
    return true;
}

bool storage_dir_close(File* file) {
    furi_check(file);
    Storage* s = file->storage;
    s->dir_close_calls++;

    if(file->registered_in_storage) {
        bool found = false;
        for(size_t i = 0; i < s->open_files_count; i++) {
            if(s->open_files[i] == file) {
                s->open_files[i] = s->open_files[s->open_files_count - 1];
                s->open_files_count--;
                found = true;
                break;
            }
        }
        furi_check(found);
        file->registered_in_storage = false;
        file->error_id = FSE_OK;
    } else {
        file->error_id = FSE_INVALID_PARAMETER;
    }

    file->is_open = false;
    file->dir_node = -1;
    file->open_path[0] = '\0';
    return true;
}

bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length) {
    furi_check(file);
    Storage* s = file->storage;
    s->dir_read_calls++;

    if(s->fail_read_on_call > 0 && s->dir_read_calls == s->fail_read_on_call) {
        file->error_id = s->fail_read_error;
        return false;
    }

    if(!file->is_open || file->dir_node < 0) {
        file->error_id = FSE_INVALID_PARAMETER;
        return false;
    }

    for(int i = file->next_child_idx; i < s->node_count; i++) {
        if(s->nodes[i].parent == file->dir_node) {
            file->next_child_idx = i + 1;
            if(fileinfo != NULL) {
                fileinfo->flags = s->nodes[i].is_dir ? FSF_DIRECTORY : 0;
                fileinfo->size = s->nodes[i].size;
            }
            if(name != NULL && name_length > 0) {
                snprintf(name, name_length, "%s", s->nodes[i].name);
            }
            file->error_id = FSE_OK;
            return true;
        }
    }

    file->error_id = FSE_NOT_EXIST;
    return false;
}

/* --------------------------------------------------------------------------
 * Test helpers
 * -------------------------------------------------------------------------- */

#define ASSERT_TRUE(cond)                                                   \
    do {                                                                    \
        if(!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                        \
        }                                                                   \
    } while(0)

#define ASSERT_EQ(a, b)                                                                            \
    do {                                                                                           \
        size_t _a = (size_t)(a);                                                                   \
        size_t _b = (size_t)(b);                                                                   \
        if(_a != _b) {                                                                             \
            fprintf(                                                                               \
                stderr, "FAIL %s:%d: %s (%zu) != %s (%zu)\n", __FILE__, __LINE__, #a, _a, #b, _b); \
            exit(1);                                                                               \
        }                                                                                          \
    } while(0)

#define ASSERT_STREQ(a, b)                                                                   \
    do {                                                                                     \
        if(strcmp((a), (b)) != 0) {                                                          \
            fprintf(stderr, "FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, (a), (b)); \
            exit(1);                                                                         \
        }                                                                                    \
    } while(0)

/* --------------------------------------------------------------------------
 * 1. Existing dirwalk_test.c scenarios (exact preorder, non-recursive, filter,
 *    recurse_filter)
 * -------------------------------------------------------------------------- */

static void build_standard_fixture(Storage* s) {
    mock_storage_reset(s);
    const char* dirs[] = {
        "/ext/dirwalk/1",
        "/ext/dirwalk/11",
        "/ext/dirwalk/111",
        "/ext/dirwalk/1/2",
        "/ext/dirwalk/1/22",
        "/ext/dirwalk/1/222",
        "/ext/dirwalk/11/2",
        "/ext/dirwalk/111/2",
        "/ext/dirwalk/111/22",
        "/ext/dirwalk/111/22/33",
    };
    const char* files[] = {
        "/ext/dirwalk/file1.test",
        "/ext/dirwalk/file2.test",
        "/ext/dirwalk/file3.ext_test",
        "/ext/dirwalk/1/file1.test",
        "/ext/dirwalk/111/22/33/file1.test",
        "/ext/dirwalk/111/22/33/file2.test",
        "/ext/dirwalk/111/22/33/file3.ext_test",
        "/ext/dirwalk/111/22/33/file4.ext_test",
    };
    for(size_t i = 0; i < COUNT_OF(dirs); i++) {
        mock_mkdir_p(s, dirs[i]);
    }
    for(size_t i = 0; i < COUNT_OF(files); i++) {
        mock_add_file(s, files[i], 4);
    }
    mock_storage_reset_stats(s);
}

static bool filter_dot_test_files(const char* name, FileInfo* fileinfo, void* ctx) {
    UNUSED(ctx);
    return !file_info_is_dir(fileinfo) && strstr(name, ".test") != NULL;
}

static void test_standard_scenarios(void) {
    Storage s;
    build_standard_fixture(&s);

    /* Exact depth-first preorder expected sequence */
    const char* expected_full[] = {
        "/ext/dirwalk/1",
        "/ext/dirwalk/1/2",
        "/ext/dirwalk/1/22",
        "/ext/dirwalk/1/222",
        "/ext/dirwalk/1/file1.test",
        "/ext/dirwalk/11",
        "/ext/dirwalk/11/2",
        "/ext/dirwalk/111",
        "/ext/dirwalk/111/2",
        "/ext/dirwalk/111/22",
        "/ext/dirwalk/111/22/33",
        "/ext/dirwalk/111/22/33/file1.test",
        "/ext/dirwalk/111/22/33/file2.test",
        "/ext/dirwalk/111/22/33/file3.ext_test",
        "/ext/dirwalk/111/22/33/file4.ext_test",
        "/ext/dirwalk/file1.test",
        "/ext/dirwalk/file2.test",
        "/ext/dirwalk/file3.ext_test",
    };

    FuriString* path = furi_string_alloc();
    FileInfo info;

    /* 1a. Full recursive walk */
    DirWalk* dw = dir_walk_alloc(&s);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/dirwalk"));
    size_t idx = 0;
    DirWalkResult res;
    while((res = dir_walk_read(dw, path, &info)) == DirWalkOK) {
        ASSERT_TRUE(idx < COUNT_OF(expected_full));
        ASSERT_STREQ(furi_string_get_cstr(path), expected_full[idx]);
        idx++;
    }
    ASSERT_EQ(res, DirWalkLast);
    ASSERT_EQ(idx, COUNT_OF(expected_full));
    ASSERT_EQ(dir_walk_get_error(dw), FSE_NOT_EXIST);
    ASSERT_EQ(s.open_files_count, 0);
    /* Lazy allocation: max depth of fixture is 4 (root -> 111 -> 22 -> 33) */
    size_t expected_peak = DIR_WALK_MAX_OPEN_DIRS < 4 ? DIR_WALK_MAX_OPEN_DIRS : 4;
    ASSERT_EQ(s.peak_open_files, expected_peak);
    ASSERT_EQ(s.peak_allocated_files, expected_peak);
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    /* 1b. Non-recursive walk */
    mock_storage_reset_stats(&s);
    const char* expected_nonrec[] = {
        "/ext/dirwalk/1",
        "/ext/dirwalk/11",
        "/ext/dirwalk/111",
        "/ext/dirwalk/file1.test",
        "/ext/dirwalk/file2.test",
        "/ext/dirwalk/file3.ext_test",
    };
    dw = dir_walk_alloc(&s);
    dir_walk_set_recursive(dw, false);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/dirwalk"));
    idx = 0;
    while((res = dir_walk_read(dw, path, &info)) == DirWalkOK) {
        ASSERT_TRUE(idx < COUNT_OF(expected_nonrec));
        ASSERT_STREQ(furi_string_get_cstr(path), expected_nonrec[idx]);
        idx++;
    }
    ASSERT_EQ(res, DirWalkLast);
    ASSERT_EQ(idx, COUNT_OF(expected_nonrec));
    ASSERT_EQ(s.peak_allocated_files, 1);
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    /* 1c. Filter callback */
    mock_storage_reset_stats(&s);
    const char* expected_filter[] = {
        "/ext/dirwalk/1/file1.test",
        "/ext/dirwalk/111/22/33/file1.test",
        "/ext/dirwalk/111/22/33/file2.test",
        "/ext/dirwalk/file1.test",
        "/ext/dirwalk/file2.test",
    };
    dw = dir_walk_alloc(&s);
    dir_walk_set_filter_cb(dw, filter_dot_test_files, NULL);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/dirwalk"));
    idx = 0;
    while((res = dir_walk_read(dw, path, &info)) == DirWalkOK) {
        ASSERT_TRUE(idx < COUNT_OF(expected_filter));
        ASSERT_STREQ(furi_string_get_cstr(path), expected_filter[idx]);
        idx++;
    }
    ASSERT_EQ(res, DirWalkLast);
    ASSERT_EQ(idx, COUNT_OF(expected_filter));
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    /* 1d. Recurse filter (skip /ext/dirwalk/111) */
    mock_storage_reset_stats(&s);
    const char* ignore[] = {"/ext/dirwalk/111"};
    const char* expected_rfilter[] = {
        "/ext/dirwalk/1",
        "/ext/dirwalk/1/2",
        "/ext/dirwalk/1/22",
        "/ext/dirwalk/1/222",
        "/ext/dirwalk/1/file1.test",
        "/ext/dirwalk/11",
        "/ext/dirwalk/11/2",
        "/ext/dirwalk/111",
        "/ext/dirwalk/file1.test",
        "/ext/dirwalk/file2.test",
        "/ext/dirwalk/file3.ext_test",
    };
    dw = dir_walk_alloc(&s);
    dir_walk_set_recurse_filter(dw, ignore, COUNT_OF(ignore));
    ASSERT_TRUE(dir_walk_open(dw, "/ext/dirwalk"));
    idx = 0;
    while((res = dir_walk_read(dw, path, &info)) == DirWalkOK) {
        ASSERT_TRUE(idx < COUNT_OF(expected_rfilter));
        ASSERT_STREQ(furi_string_get_cstr(path), expected_rfilter[idx]);
        idx++;
    }
    ASSERT_EQ(res, DirWalkLast);
    ASSERT_EQ(idx, COUNT_OF(expected_rfilter));
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    furi_string_free(path);
}

/* --------------------------------------------------------------------------
 * 2. Depth boundary tests: < cap, == cap, > cap (rewind fallback)
 * -------------------------------------------------------------------------- */

static void build_nested_tree(Storage* s, size_t depth) {
    mock_storage_reset(s);
    mock_mkdir_p(s, "/ext/nest");

    FuriString* cur = furi_string_alloc_set("/ext/nest");
    FuriString* tmp = furi_string_alloc();

    for(size_t level = 1; level <= depth; level++) {
        /* Add a pre-file, a subdirectory to descend into, and a post-file at each level */
        furi_string_printf(tmp, "%s/pre_%zu", furi_string_get_cstr(cur), level);
        mock_add_file(s, furi_string_get_cstr(tmp), level);

        furi_string_printf(tmp, "%s/d%zu", furi_string_get_cstr(cur), level);
        mock_mkdir_p(s, furi_string_get_cstr(tmp));

        furi_string_printf(tmp, "%s/post_%zu", furi_string_get_cstr(cur), level);
        mock_add_file(s, furi_string_get_cstr(tmp), level);

        furi_string_cat_printf(cur, "/d%zu", level);
    }

    /* Leaf file at deepest level */
    furi_string_printf(tmp, "%s/leaf", furi_string_get_cstr(cur));
    mock_add_file(s, furi_string_get_cstr(tmp), 42);

    furi_string_free(tmp);
    furi_string_free(cur);
    mock_storage_reset_stats(s);
}

static void verify_nested_tree_walk(size_t depth) {
    Storage s;
    build_nested_tree(&s, depth);

    FuriString* path = furi_string_alloc();
    FuriString* prefix = furi_string_alloc_set("/ext/nest");
    FuriString* expected = furi_string_alloc();
    FileInfo info;

    /* Expected preorder:
     * For level 1..depth: pre_L, dL
     * leaf
     * For level depth..1: post_L
     * Total entries = 3 * depth + 1
     * Total directories = depth + 1 (root + depth subdirs)
     */
    size_t expected_entries = 3 * depth + 1;
    size_t total_dirs = depth + 1;

    DirWalk* dw = dir_walk_alloc(&s);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/nest"));

    size_t count = 0;

    for(size_t level = 1; level <= depth; level++) {
        ASSERT_EQ(dir_walk_read(dw, path, &info), DirWalkOK);
        furi_string_printf(expected, "%s/pre_%zu", furi_string_get_cstr(prefix), level);
        ASSERT_STREQ(furi_string_get_cstr(path), furi_string_get_cstr(expected));
        ASSERT_TRUE(!file_info_is_dir(&info));
        count++;

        ASSERT_EQ(dir_walk_read(dw, path, &info), DirWalkOK);
        furi_string_printf(expected, "%s/d%zu", furi_string_get_cstr(prefix), level);
        ASSERT_STREQ(furi_string_get_cstr(path), furi_string_get_cstr(expected));
        ASSERT_TRUE(file_info_is_dir(&info));
        count++;

        furi_string_set(prefix, expected);
    }

    ASSERT_EQ(dir_walk_read(dw, path, &info), DirWalkOK);
    furi_string_printf(expected, "%s/leaf", furi_string_get_cstr(prefix));
    ASSERT_STREQ(furi_string_get_cstr(path), furi_string_get_cstr(expected));
    count++;

    for(size_t level = depth; level >= 1; level--) {
        size_t slash = furi_string_search_rchar(prefix, '/');
        ASSERT_TRUE(slash != FURI_STRING_FAILURE);
        furi_string_left(prefix, slash);

        ASSERT_EQ(dir_walk_read(dw, path, &info), DirWalkOK);
        furi_string_printf(expected, "%s/post_%zu", furi_string_get_cstr(prefix), level);
        ASSERT_STREQ(furi_string_get_cstr(path), furi_string_get_cstr(expected));
        ASSERT_TRUE(!file_info_is_dir(&info));
        count++;
    }

    furi_string_free(expected);
    furi_string_free(prefix);

    ASSERT_EQ(dir_walk_read(dw, path, &info), DirWalkLast);
    ASSERT_EQ(count, expected_entries);
    ASSERT_EQ(s.open_files_count, 0);

    size_t expected_peak = total_dirs < DIR_WALK_MAX_OPEN_DIRS ? total_dirs :
                                                                 DIR_WALK_MAX_OPEN_DIRS;
    ASSERT_EQ(s.peak_open_files, expected_peak);
    ASSERT_EQ(s.peak_allocated_files, expected_peak);

    if(total_dirs <= DIR_WALK_MAX_OPEN_DIRS) {
        /* Zero reopens and zero rewinds within the cap */
        ASSERT_EQ(s.dir_open_calls, total_dirs);
        ASSERT_EQ(s.dir_read_calls, expected_entries + total_dirs);
    } else {
        /* Beyond the cap, peak open handles stays strictly capped at DIR_WALK_MAX_OPEN_DIRS */
        ASSERT_TRUE(s.dir_open_calls > total_dirs);
    }

    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    /* Early exit via dir_walk_free WITHOUT dir_walk_close at maximum depth */
    mock_storage_reset_stats(&s);
    dw = dir_walk_alloc(&s);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/nest"));
    for(size_t i = 0; i < 2 * depth; i++) {
        ASSERT_EQ(dir_walk_read(dw, path, &info), DirWalkOK);
    }
    ASSERT_TRUE(s.open_files_count > 0);
    ASSERT_TRUE(s.open_files_count <= DIR_WALK_MAX_OPEN_DIRS);
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    /* Early exit via dir_walk_close, then reuse same DirWalk instance */
    mock_storage_reset_stats(&s);
    dw = dir_walk_alloc(&s);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/nest"));
    for(size_t i = 0; i < 2 * depth; i++) {
        ASSERT_EQ(dir_walk_read(dw, path, &info), DirWalkOK);
    }
    dir_walk_close(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    ASSERT_TRUE(dir_walk_open(dw, "/ext/nest"));
    size_t reopen_count = 0;
    while(dir_walk_read(dw, path, &info) == DirWalkOK) {
        reopen_count++;
    }
    ASSERT_EQ(reopen_count, expected_entries);
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    furi_string_free(path);
}

static void test_depth_boundaries(void) {
    /* Shallower than cap */
    if(DIR_WALK_MAX_OPEN_DIRS > 2) {
        verify_nested_tree_walk(DIR_WALK_MAX_OPEN_DIRS - 2);
    }
    /* Equal to cap (total_dirs = depth + 1 == DIR_WALK_MAX_OPEN_DIRS) */
    verify_nested_tree_walk(DIR_WALK_MAX_OPEN_DIRS - 1);
    /* One deeper than cap */
    verify_nested_tree_walk(DIR_WALK_MAX_OPEN_DIRS);
    /* Significantly deeper than cap */
    verify_nested_tree_walk(DIR_WALK_MAX_OPEN_DIRS + 4);
}

/* --------------------------------------------------------------------------
 * 3. Benchmark & O(total entries) regression check on K subdirs, N entries
 * -------------------------------------------------------------------------- */

static void test_wide_parent_complexity(void) {
    Storage s;
    mock_storage_reset(&s);
    mock_mkdir_p(&s, "/ext/wide");

    const size_t K = 20; /* subdirectories in parent */
    const size_t F_parent = 20; /* files in parent -> N = K + F_parent = 40 */
    const size_t F_per_sub = 2; /* files inside each subdir */

    char buf[MOCK_MAX_PATH];
    for(size_t i = 0; i < F_parent; i++) {
        snprintf(buf, sizeof(buf), "/ext/wide/file_%02zu.txt", i);
        mock_add_file(&s, buf, 10);
    }
    for(size_t i = 0; i < K; i++) {
        snprintf(buf, sizeof(buf), "/ext/wide/sub_%02zu", i);
        mock_mkdir_p(&s, buf);
        for(size_t j = 0; j < F_per_sub; j++) {
            snprintf(buf, sizeof(buf), "/ext/wide/sub_%02zu/item_%zu.txt", i, j);
            mock_add_file(&s, buf, 10);
        }
    }
    mock_storage_reset_stats(&s);

    const size_t total_entries = F_parent + K + K * F_per_sub; /* 80 */
    const size_t total_dirs = 1 + K; /* 21 */

    FuriString* path = furi_string_alloc();
    FileInfo info;
    DirWalk* dw = dir_walk_alloc(&s);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/wide"));

    size_t visited = 0;
    while(dir_walk_read(dw, path, &info) == DirWalkOK) {
        visited++;
    }
    ASSERT_EQ(visited, total_entries);
    ASSERT_EQ(s.open_files_count, 0);

    if(DIR_WALK_MAX_OPEN_DIRS >= 2) {
        /* Regression check: ZERO parent reopens and ZERO rewind reads! */
        ASSERT_EQ(s.dir_open_calls, total_dirs);
        ASSERT_EQ(s.dir_read_calls, total_entries + total_dirs);
        ASSERT_EQ(s.peak_open_files, 2);
        ASSERT_EQ(s.peak_allocated_files, 2);
    }

    dir_walk_free(dw);
    furi_string_free(path);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);
}

/* --------------------------------------------------------------------------
 * 4. Error handling & handle leak checks
 * -------------------------------------------------------------------------- */

static void test_error_handling_and_cleanup(void) {
    Storage s;
    build_nested_tree(&s, DIR_WALK_MAX_OPEN_DIRS + 2);
    FuriString* path = furi_string_alloc();
    FileInfo info;

    /* 4a. Non-existent root */
    DirWalk* dw = dir_walk_alloc(&s);
    ASSERT_TRUE(!dir_walk_open(dw, "/ext/does_not_exist"));
    ASSERT_EQ(dir_walk_get_error(dw), FSE_NOT_EXIST);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(dir_walk_read(dw, path, &info), DirWalkLast);
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    /* 4b. Child open failure within handle cap */
    if(DIR_WALK_MAX_OPEN_DIRS >= 2) {
        mock_storage_reset_stats(&s);
        s.fail_open_path = "/ext/nest/d1";
        s.fail_open_error = FSE_DENIED;
        dw = dir_walk_alloc(&s);
        ASSERT_TRUE(dir_walk_open(dw, "/ext/nest"));
        ASSERT_EQ(dir_walk_read(dw, path, &info), DirWalkOK); /* pre_1 */
        ASSERT_EQ(dir_walk_read(dw, path, &info), DirWalkError); /* d1 open fails */
        ASSERT_EQ(dir_walk_get_error(dw), FSE_DENIED);
        ASSERT_EQ(s.open_files_count, 0);
        dir_walk_free(dw);
        ASSERT_EQ(s.open_files_count, 0);
        ASSERT_EQ(s.allocated_files_count, 0);
    }

    /* 4c. Child open failure at handle cap (rewind path) */
    mock_storage_reset_stats(&s);
    s.fail_open_on_call = DIR_WALK_MAX_OPEN_DIRS + 1;
    s.fail_open_error = FSE_NOT_READY;
    dw = dir_walk_alloc(&s);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/nest"));
    DirWalkResult res = DirWalkOK;
    while((res = dir_walk_read(dw, path, &info)) == DirWalkOK) {
    }
    ASSERT_EQ(res, DirWalkError);
    ASSERT_EQ(dir_walk_get_error(dw), FSE_NOT_READY);
    ASSERT_EQ(s.open_files_count, 0);
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    /* 4d. Read failure mid-walk */
    mock_storage_reset_stats(&s);
    s.fail_read_on_call = 5;
    s.fail_read_error = FSE_INTERNAL;
    dw = dir_walk_alloc(&s);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/nest"));
    while((res = dir_walk_read(dw, path, &info)) == DirWalkOK) {
    }
    ASSERT_EQ(res, DirWalkError);
    ASSERT_EQ(dir_walk_get_error(dw), FSE_INTERNAL);
    ASSERT_EQ(s.open_files_count, 0);
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    /* 4e. Rewind open failure when stepping out beyond handle cap */
    mock_storage_reset_stats(&s);
    /* Total opens to reach deepest leaf = (DIR_WALK_MAX_OPEN_DIRS + 2) + 1 = cap + 3;
     * first rewind reopen is call cap + 4. */
    s.fail_open_on_call = DIR_WALK_MAX_OPEN_DIRS + 4;
    s.fail_open_error = FSE_NOT_READY;
    dw = dir_walk_alloc(&s);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/nest"));
    while((res = dir_walk_read(dw, path, &info)) == DirWalkOK) {
    }
    ASSERT_EQ(res, DirWalkError);
    ASSERT_EQ(dir_walk_get_error(dw), FSE_NOT_READY);
    ASSERT_EQ(s.open_files_count, 0);
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    /* 4f. Empty directory and NULL return_path / fileinfo */
    mock_storage_reset(&s);
    mock_mkdir_p(&s, "/ext/empty");
    dw = dir_walk_alloc(&s);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/empty"));
    ASSERT_EQ(dir_walk_read(dw, NULL, NULL), DirWalkLast);
    ASSERT_EQ(dir_walk_get_error(dw), FSE_NOT_EXIST);
    ASSERT_EQ(s.open_files_count, 0);
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    /* 4g. Multiple sibling subdirectories beyond the handle cap */
    mock_storage_reset(&s);
    FuriString* cur = furi_string_alloc_set("/ext/deep_sib");
    mock_mkdir_p(&s, furi_string_get_cstr(cur));
    for(size_t i = 0; i < DIR_WALK_MAX_OPEN_DIRS; i++) {
        furi_string_cat_printf(cur, "/l%zu", i);
        mock_mkdir_p(&s, furi_string_get_cstr(cur));
    }
    /* At depth == DIR_WALK_MAX_OPEN_DIRS + 1 (at/beyond cap), add 3 sibling subdirs */
    FuriString* tmp = furi_string_alloc();
    for(size_t i = 0; i < 3; i++) {
        furi_string_printf(tmp, "%s/sib_%zu", furi_string_get_cstr(cur), i);
        mock_mkdir_p(&s, furi_string_get_cstr(tmp));
        furi_string_printf(tmp, "%s/sib_%zu/f.txt", furi_string_get_cstr(cur), i);
        mock_add_file(&s, furi_string_get_cstr(tmp), 1);
    }
    furi_string_printf(tmp, "%s/after.txt", furi_string_get_cstr(cur));
    mock_add_file(&s, furi_string_get_cstr(tmp), 1);
    mock_storage_reset_stats(&s);

    dw = dir_walk_alloc(&s);
    ASSERT_TRUE(dir_walk_open(dw, "/ext/deep_sib"));
    size_t sib_count = 0;
    while((res = dir_walk_read(dw, NULL, &info)) == DirWalkOK) {
        sib_count++;
    }
    ASSERT_EQ(res, DirWalkLast);
    ASSERT_EQ(sib_count, DIR_WALK_MAX_OPEN_DIRS + 3 * 2 + 1);
    ASSERT_EQ(s.peak_open_files, DIR_WALK_MAX_OPEN_DIRS);
    ASSERT_EQ(s.open_files_count, 0);
    dir_walk_free(dw);
    ASSERT_EQ(s.open_files_count, 0);
    ASSERT_EQ(s.allocated_files_count, 0);

    furi_string_free(tmp);
    furi_string_free(cur);
    furi_string_free(path);
}

int main(void) {
    test_standard_scenarios();
    test_depth_boundaries();
    test_wide_parent_complexity();
    test_error_handling_and_cleanup();
    printf("dir_walk host tests passed (DIR_WALK_MAX_OPEN_DIRS=%d)\n", DIR_WALK_MAX_OPEN_DIRS);
    return 0;
}
