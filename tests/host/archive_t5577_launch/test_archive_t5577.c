/* Host tests for Archive .t5577 file type registration, tab extension filter,
 * and archive_set_file_type() classification. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <archive/helpers/archive_apps.h>
#include <archive/helpers/archive_browser.h>
#include <archive/helpers/archive_files.h>

MomentumSettings momentum_settings = {0};

/* Minimal stubs for unused functions in archive_files.c */
ArchiveAppTypeEnum archive_get_app_type(const char* path) {
    (void)path;
    return ArchiveAppTypeU2f;
}
bool archive_app_read_dir(void* browser, const char* path) {
    (void)browser;
    (void)path;
    return false;
}
ArchiveTabEnum archive_get_tab(ArchiveBrowserView* browser) {
    (void)browser;
    return ArchiveTabLFRFID;
}
bool archive_favorites_read(void* browser) {
    (void)browser;
    return false;
}
bool archive_is_favorite(const char* format, ...) {
    (void)format;
    return false;
}
bool archive_favorites_delete(const char* format, ...) {
    (void)format;
    return false;
}
bool archive_favorites_rename(const char* src, const char* dst) {
    (void)src;
    (void)dst;
    return false;
}
void archive_file_array_rm_selected(ArchiveBrowserView* browser) {
    (void)browser;
}

static void test_lfrfid_tab_extension_filter(void) {
    assert(archive_get_tab_filetype(ArchiveTabLFRFID) == ArchiveFileTypeLFRFIDOrT5577);
    assert(strcmp(archive_get_tab_ext(ArchiveTabLFRFID), ".rfid|.t5577") == 0);
    assert(archive_is_known_app(ArchiveFileTypeLFRFID));
    assert(archive_is_known_app(ArchiveFileTypeLFRFIDT5577));
    assert(!archive_is_known_app(ArchiveFileTypeUnknown));
    assert(!archive_is_known_app(ArchiveFileTypeLFRFIDOrT5577));

    /* Ensure known_ext[] has no NULL entries */
    for(size_t i = 0; i < COUNT_OF(known_ext); i++) {
        assert(known_ext[i] != NULL);
    }
    puts("PASS test_lfrfid_tab_extension_filter");
}

static void test_set_file_type_classification(void) {
    ArchiveFile_t file;
    ArchiveFile_t_init(&file);

    furi_string_set_str(file.path, "/ext/lfrfid/tag.t5577");
    archive_set_file_type(&file, furi_string_get_cstr(file.path), false, false);
    assert(file.type == ArchiveFileTypeLFRFIDT5577);
    assert(archive_is_known_app(file.type));

    /* Case-insensitive extension matching */
    furi_string_set_str(file.path, "/ext/lfrfid/TAG.T5577");
    archive_set_file_type(&file, furi_string_get_cstr(file.path), false, false);
    assert(file.type == ArchiveFileTypeLFRFIDT5577);

    /* Existing .rfid classification preserved */
    furi_string_set_str(file.path, "/ext/lfrfid/key.rfid");
    archive_set_file_type(&file, furi_string_get_cstr(file.path), false, false);
    assert(file.type == ArchiveFileTypeLFRFID);
    assert(archive_is_known_app(file.type));

    /* Unknown extension remains ArchiveFileTypeUnknown */
    furi_string_set_str(file.path, "/ext/lfrfid/notes.bin");
    archive_set_file_type(&file, furi_string_get_cstr(file.path), false, false);
    assert(file.type == ArchiveFileTypeUnknown);
    assert(!archive_is_known_app(file.type));

    ArchiveFile_t_clear(&file);
    puts("PASS test_set_file_type_classification");
}

int main(void) {
    test_lfrfid_tab_extension_filter();
    test_set_file_type_classification();
    puts("All archive_t5577_launch (archive) host tests passed.");
    return 0;
}
