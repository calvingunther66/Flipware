#include "archive_favorites.h"
#include "archive_files.h"
#include "archive_apps.h"
#include "archive_browser.h"

#include <dialogs/dialogs.h>
#include <toolbox/stream/buffered_file_stream.h>

static bool archive_favorites_read_line(Stream* stream, FuriString* str_result) {
    if(!stream_read_line(stream, str_result)) {
        return false;
    }

    if(buffered_file_stream_get_error(stream) != FSE_OK) {
        return false;
    }

    if(furi_string_end_with_str(str_result, "\n")) {
        furi_string_left(str_result, furi_string_size(str_result) - 1);
    }

    return true;
}

static bool archive_favorites_write_line(Stream* stream, const char* line) {
    size_t expected_len = strlen(line) + 1;
    return stream_write_format(stream, "%s\n", line) == expected_len;
}

static bool archive_favorites_close_stream(Stream* stream) {
    bool closed = buffered_file_stream_close(stream);
    if(!closed) {
        buffered_file_stream_close(stream);
    }
    return closed;
}

uint16_t archive_favorites_count(void* context) {
    furi_assert(context);

    Storage* fs_api = furi_record_open(RECORD_STORAGE);
    Stream* stream = buffered_file_stream_alloc(fs_api);

    FuriString* buffer = furi_string_alloc();

    bool result =
        buffered_file_stream_open(stream, ARCHIVE_FAV_PATH, FSAM_READ, FSOM_OPEN_EXISTING);
    uint16_t lines = 0;

    if(result) {
        while(archive_favorites_read_line(stream, buffer)) {
            if(!furi_string_size(buffer)) {
                continue; // Skip empty lines
            }
            ++lines;
        }
    }

    buffered_file_stream_close(stream);

    furi_string_free(buffer);
    stream_free(stream);
    furi_record_close(RECORD_STORAGE);

    return lines;
}

static bool archive_favourites_rescan(void) {
    FuriString* buffer = furi_string_alloc();
    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* stream = buffered_file_stream_alloc(storage);

    bool result =
        buffered_file_stream_open(stream, ARCHIVE_FAV_PATH, FSAM_READ, FSOM_OPEN_EXISTING);
    if(result) {
        Stream* temp_stream = buffered_file_stream_alloc(storage);
        bool temp_open = buffered_file_stream_open(
            temp_stream, ARCHIVE_FAV_TEMP_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS);
        bool write_ok = temp_open;

        if(temp_open) {
            while(archive_favorites_read_line(stream, buffer)) {
                if(!furi_string_size(buffer)) {
                    continue;
                }

                if(furi_string_search(buffer, "/app:") == 0) {
                    if(archive_app_is_available(NULL, furi_string_get_cstr(buffer))) {
                        if(!archive_favorites_write_line(
                               temp_stream, furi_string_get_cstr(buffer))) {
                            write_ok = false;
                            break;
                        }
                    }
                } else {
                    if(storage_file_exists(storage, furi_string_get_cstr(buffer))) {
                        if(!archive_favorites_write_line(
                               temp_stream, furi_string_get_cstr(buffer))) {
                            write_ok = false;
                            break;
                        }
                    }
                }
            }
        }

        bool read_ok = (buffered_file_stream_get_error(stream) == FSE_OK);
        buffered_file_stream_close(stream);
        bool temp_closed = archive_favorites_close_stream(temp_stream);

        if(temp_open && read_ok && write_ok && temp_closed) {
            storage_common_remove(storage, ARCHIVE_FAV_PATH);
            storage_common_rename(storage, ARCHIVE_FAV_TEMP_PATH, ARCHIVE_FAV_PATH);
            storage_common_remove(storage, ARCHIVE_FAV_TEMP_PATH);
        } else {
            if(temp_open) {
                storage_common_remove(storage, ARCHIVE_FAV_TEMP_PATH);
            }
            result = false;
        }

        stream_free(temp_stream);
    } else {
        buffered_file_stream_close(stream);
    }

    furi_string_free(buffer);
    stream_free(stream);
    furi_record_close(RECORD_STORAGE);

    return result;
}

bool archive_favorites_read(void* context) {
    furi_assert(context);

    ArchiveBrowserView* browser = context;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* stream = buffered_file_stream_alloc(storage);

    FuriString* buffer = furi_string_alloc();
    FileInfo file_info;

    bool need_refresh = false;
    uint16_t file_count = 0;

    archive_file_array_rm_all(browser);

    bool result =
        buffered_file_stream_open(stream, ARCHIVE_FAV_PATH, FSAM_READ, FSOM_OPEN_EXISTING);

    if(result) {
        while(archive_favorites_read_line(stream, buffer)) {
            if(!furi_string_size(buffer)) {
                continue;
            }

            if(furi_string_search(buffer, "/app:") == 0) {
                if(archive_app_is_available(browser, furi_string_get_cstr(buffer))) {
                    archive_add_app_item(browser, furi_string_get_cstr(buffer));
                    file_count++;
                } else {
                    need_refresh = true;
                }
            } else {
                if(storage_common_stat(storage, furi_string_get_cstr(buffer), &file_info) ==
                   FSE_OK) {
                    archive_add_file_item(
                        browser, file_info_is_dir(&file_info), furi_string_get_cstr(buffer));
                    file_count++;
                } else {
                    need_refresh = true;
                }
            }

            furi_string_reset(buffer);
        }
    }
    buffered_file_stream_close(stream);
    furi_string_free(buffer);
    stream_free(stream);
    furi_record_close(RECORD_STORAGE);

    archive_set_item_count(browser, file_count);

    if(need_refresh) { //-V547
        archive_favourites_rescan();
    }

    return result;
}

bool archive_favorites_delete(const char* format, ...) {
    FuriString* filename;
    va_list args;
    va_start(args, format);
    filename = furi_string_alloc_vprintf(format, args);
    va_end(args);

    FuriString* buffer = furi_string_alloc();
    Storage* fs_api = furi_record_open(RECORD_STORAGE);
    Stream* stream = buffered_file_stream_alloc(fs_api);

    bool result =
        buffered_file_stream_open(stream, ARCHIVE_FAV_PATH, FSAM_READ, FSOM_OPEN_EXISTING);

    if(result) {
        Stream* temp_stream = buffered_file_stream_alloc(fs_api);
        bool temp_open = buffered_file_stream_open(
            temp_stream, ARCHIVE_FAV_TEMP_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS);
        bool write_ok = temp_open;

        if(temp_open) {
            while(archive_favorites_read_line(stream, buffer)) {
                if(!furi_string_size(buffer)) {
                    continue;
                }

                if(!furi_string_equal(buffer, filename)) {
                    if(!archive_favorites_write_line(temp_stream, furi_string_get_cstr(buffer))) {
                        write_ok = false;
                        break;
                    }
                }
            }
        }

        bool read_ok = (buffered_file_stream_get_error(stream) == FSE_OK);
        buffered_file_stream_close(stream);
        bool temp_closed = archive_favorites_close_stream(temp_stream);

        if(temp_open && read_ok && write_ok && temp_closed) {
            storage_common_remove(fs_api, ARCHIVE_FAV_PATH);
            storage_common_rename(fs_api, ARCHIVE_FAV_TEMP_PATH, ARCHIVE_FAV_PATH);
            storage_common_remove(fs_api, ARCHIVE_FAV_TEMP_PATH);
        } else {
            if(temp_open) {
                storage_common_remove(fs_api, ARCHIVE_FAV_TEMP_PATH);
            }
            result = false;
        }

        stream_free(temp_stream);
    } else {
        buffered_file_stream_close(stream);
    }

    furi_string_free(buffer);
    furi_string_free(filename);
    stream_free(stream);
    furi_record_close(RECORD_STORAGE);

    return result;
}

bool archive_is_favorite(const char* format, ...) {
    FuriString* filename;
    va_list args;
    va_start(args, format);
    filename = furi_string_alloc_vprintf(format, args);
    va_end(args);

    FuriString* buffer = furi_string_alloc();
    Storage* fs_api = furi_record_open(RECORD_STORAGE);
    Stream* stream = buffered_file_stream_alloc(fs_api);

    bool found = false;
    bool result =
        buffered_file_stream_open(stream, ARCHIVE_FAV_PATH, FSAM_READ, FSOM_OPEN_EXISTING);

    if(result) {
        while(archive_favorites_read_line(stream, buffer)) {
            if(!furi_string_size(buffer)) {
                continue;
            }
            if(furi_string_equal(buffer, filename)) {
                found = true;
                break;
            }
        }
    }

    buffered_file_stream_close(stream);
    furi_string_free(buffer);
    furi_string_free(filename);
    stream_free(stream);
    furi_record_close(RECORD_STORAGE);

    return found;
}

bool archive_favorites_rename(const char* src, const char* dst) {
    furi_assert(src);
    furi_assert(dst);

    Storage* fs_api = furi_record_open(RECORD_STORAGE);
    Stream* stream = buffered_file_stream_alloc(fs_api);

    FuriString* buffer = furi_string_alloc();
    FuriString* path = furi_string_alloc_set(src);

    bool result =
        buffered_file_stream_open(stream, ARCHIVE_FAV_PATH, FSAM_READ, FSOM_OPEN_EXISTING);

    if(result) {
        Stream* temp_stream = buffered_file_stream_alloc(fs_api);
        bool temp_open = buffered_file_stream_open(
            temp_stream, ARCHIVE_FAV_TEMP_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS);
        bool write_ok = temp_open;

        if(temp_open) {
            while(archive_favorites_read_line(stream, buffer)) {
                if(!furi_string_size(buffer)) {
                    continue;
                }

                const char* out_line =
                    !furi_string_equal(buffer, path) ? furi_string_get_cstr(buffer) : dst;
                if(!archive_favorites_write_line(temp_stream, out_line)) {
                    write_ok = false;
                    break;
                }
            }
        }

        bool read_ok = (buffered_file_stream_get_error(stream) == FSE_OK);
        buffered_file_stream_close(stream);
        bool temp_closed = archive_favorites_close_stream(temp_stream);

        if(temp_open && read_ok && write_ok && temp_closed) {
            storage_common_remove(fs_api, ARCHIVE_FAV_PATH);
            storage_common_rename(fs_api, ARCHIVE_FAV_TEMP_PATH, ARCHIVE_FAV_PATH);
            storage_common_remove(fs_api, ARCHIVE_FAV_TEMP_PATH);
        } else {
            if(temp_open) {
                storage_common_remove(fs_api, ARCHIVE_FAV_TEMP_PATH);
            }
            result = false;
        }

        stream_free(temp_stream);
    } else {
        buffered_file_stream_close(stream);
    }

    furi_string_free(buffer);
    furi_string_free(path);
    stream_free(stream);
    furi_record_close(RECORD_STORAGE);

    return result;
}

void archive_add_to_favorites(const char* file_path) {
    furi_assert(file_path);

    archive_file_append(ARCHIVE_FAV_PATH, "%s\n", file_path);
}

void archive_favorites_save(void* context) {
    furi_assert(context);

    ArchiveBrowserView* browser = context;
    Storage* fs_api = furi_record_open(RECORD_STORAGE);
    Stream* temp_stream = buffered_file_stream_alloc(fs_api);

    bool temp_open = buffered_file_stream_open(
        temp_stream, ARCHIVE_FAV_TEMP_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS);
    bool write_ok = temp_open;

    if(temp_open) {
        for(size_t i = 0; i < archive_file_get_array_size(browser); i++) {
            ArchiveFile_t* item = archive_get_file_at(browser, i);
            if(!archive_favorites_write_line(temp_stream, furi_string_get_cstr(item->path))) {
                write_ok = false;
                break;
            }
        }
    }

    bool temp_closed = archive_favorites_close_stream(temp_stream);

    if(temp_open && write_ok && temp_closed) {
        storage_common_remove(fs_api, ARCHIVE_FAV_PATH);
        storage_common_rename(fs_api, ARCHIVE_FAV_TEMP_PATH, ARCHIVE_FAV_PATH);
        storage_common_remove(fs_api, ARCHIVE_FAV_TEMP_PATH);
    } else if(temp_open) {
        storage_common_remove(fs_api, ARCHIVE_FAV_TEMP_PATH);
    }

    stream_free(temp_stream);
    furi_record_close(RECORD_STORAGE);
}

void archive_favorites_handle_setting_pin_unpin(const char* app_name, const char* setting) {
    DialogMessage* message = dialog_message_alloc();

    FuriString* setting_path = furi_string_alloc_set_str(app_name);
    if(setting) {
        furi_string_push_back(setting_path, '/');
        furi_string_cat_str(setting_path, setting);
    }
    const char* setting_path_str = furi_string_get_cstr(setting_path);

    bool is_favorite = archive_is_favorite("/app:setting/%s", setting_path_str);
    dialog_message_set_header(
        message,
        is_favorite ? "Unpin This Setting?" : "Pin This Setting?",
        64,
        0,
        AlignCenter,
        AlignTop);
    dialog_message_set_text(
        message,
        is_favorite ? "It will no longer be\naccessible from the\nFavorites menu" :
                      "It will be accessible from the\nFavorites menu",
        64,
        32,
        AlignCenter,
        AlignCenter);
    dialog_message_set_buttons(
        message, is_favorite ? "Unpin" : "Go back", NULL, is_favorite ? "Keep pinned" : "Pin");

    DialogsApp* dialogs = furi_record_open(RECORD_DIALOGS);
    DialogMessageButton button = dialog_message_show(dialogs, message);
    furi_record_close(RECORD_DIALOGS);

    if(is_favorite && button == DialogMessageButtonLeft) {
        archive_favorites_delete("/app:setting/%s", setting_path_str);
    } else if(!is_favorite && button == DialogMessageButtonRight) {
        archive_file_append(ARCHIVE_FAV_PATH, "/app:setting/%s\n", setting_path_str);
    }

    furi_string_free(setting_path);
    dialog_message_free(message);
}
