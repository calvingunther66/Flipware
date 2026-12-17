#include "asset_packs_i.h"

#include "settings.h"

#include <assets_icons.h>
#include <core/dangerous_defines.h>
#include <furi_hal.h>
#include <gui/icon_i.h>
#include <storage/storage.h>
#include <strings.h>

#define TAG "AssetPacks"

#define ICONS_FMT ASSET_PACKS_PATH "/%s/Icons%s"
#define FONTS_FMT ASSET_PACKS_PATH "/%s/Fonts/%s"

#define ASSET_PACKS_MAX_ICON_DEPTH 3
#define ASSET_PACKS_NAME_BUF_SIZE  256

// See lib/u8g2/u8g2_font.c
#define U8G2_FONT_DATA_STRUCT_SIZE 23

AssetPacks* asset_packs = NULL;

typedef struct {
    Icon icon;
    uint8_t* frames[];
} AnimatedIconSwap;

typedef struct {
    int32_t width;
    int32_t height;
    int32_t frame_rate;
    int32_t frame_count;
} FURI_PACKED AnimatedIconMetaFile;

static void
    load_icon_animated(const Icon* original, const char* name, FuriString* path, File* file) {
    const char* pack = momentum_settings.asset_pack;
    furi_string_printf(path, ICONS_FMT "/meta", pack, name);
    if(storage_file_open(file, furi_string_get_cstr(path), FSAM_READ, FSOM_OPEN_EXISTING)) {
        AnimatedIconMetaFile meta;
        bool ok = storage_file_read(file, &meta, sizeof(meta)) == sizeof(meta);
        storage_file_close(file);

        if(ok && meta.frame_count > 0) {
            AnimatedIconSwap* swap =
                malloc(sizeof(AnimatedIconSwap) + (sizeof(uint8_t*) * meta.frame_count));
            int i = 0;
            for(; i < meta.frame_count; i++) {
                furi_string_printf(path, ICONS_FMT "/frame_%02d.bm", pack, name, i);
                if(storage_file_open(
                       file, furi_string_get_cstr(path), FSAM_READ, FSOM_OPEN_EXISTING)) {
                    uint64_t frame_size = storage_file_size(file);
                    swap->frames[i] = malloc(frame_size);
                    ok = storage_file_read(file, swap->frames[i], frame_size) == frame_size;
                    storage_file_close(file);
                    if(ok) continue;
                } else {
                    storage_file_close(file);
                    i--;
                }
                break;
            }

            if(i == meta.frame_count) {
                FURI_CONST_ASSIGN(swap->icon.width, meta.width);
                FURI_CONST_ASSIGN(swap->icon.height, meta.height);
                FURI_CONST_ASSIGN(swap->icon.frame_count, meta.frame_count);
                FURI_CONST_ASSIGN(swap->icon.frame_rate, meta.frame_rate);
                FURI_CONST_ASSIGN_PTR(swap->icon.frames, swap->frames);

                IconSwapList_push_back(
                    asset_packs->icons,
                    (IconSwap){
                        .original = original,
                        .replaced = &swap->icon,
                    });
            } else {
                for(; i >= 0; i--) {
                    free(swap->frames[i]);
                }
                free(swap);
            }
        }
    } else {
        storage_file_close(file);
    }
}

typedef struct {
    Icon icon;
    uint8_t* frames[1];
    uint8_t frame[];
} StaticIconSwap;

typedef struct {
    int32_t width;
    int32_t height;
} FURI_PACKED StaticIconBmxHeader;

static void
    load_icon_static(const Icon* original, const char* name, FuriString* path, File* file) {
    furi_string_printf(path, ICONS_FMT, momentum_settings.asset_pack, name);
    if(storage_file_open(file, furi_string_get_cstr(path), FSAM_READ, FSOM_OPEN_EXISTING)) {
        StaticIconBmxHeader header;
        uint64_t file_size = storage_file_size(file);
        if(file_size >= sizeof(header)) {
            uint64_t frame_size = file_size - sizeof(header);
            StaticIconSwap* swap = malloc(sizeof(StaticIconSwap) + frame_size);

            if(storage_file_read(file, &header, sizeof(header)) == sizeof(header) &&
               storage_file_read(file, swap->frame, frame_size) == frame_size) {
                FURI_CONST_ASSIGN(swap->icon.width, header.width);
                FURI_CONST_ASSIGN(swap->icon.height, header.height);
                FURI_CONST_ASSIGN(swap->icon.frame_count, 1);
                FURI_CONST_ASSIGN(swap->icon.frame_rate, 0);
                FURI_CONST_ASSIGN_PTR(swap->icon.frames, swap->frames);
                swap->frames[0] = swap->frame;

                IconSwapList_push_back(
                    asset_packs->icons,
                    (IconSwap){
                        .original = original,
                        .replaced = &swap->icon,
                    });
            } else {
                free(swap);
            }
        }
    }
    storage_file_close(file);
}

static void free_icon(const Icon* icon) {
    StaticIconSwap* swap = (void*)icon;
    // StaticIconSwap and AnimatedIconSwap have similar structure, but
    // animated one has frames array of variable length, and frame data is
    // in another allocation, while static includes frame in same allocation
    // By checking if the first frame points to later in same allocation, we
    // can tell if it is static or animated
    if(swap->frames[0] != swap->frame) {
        AnimatedIconSwap* anim = (void*)icon;
        for(size_t i = 0; i < anim->icon.frame_count; i++) {
            free(anim->frames[i]);
        }
    }
    free(swap);
}

static void load_font(Font font, const char* name, FuriString* path, File* file) {
    furi_string_printf(path, FONTS_FMT, momentum_settings.asset_pack, name);
    if(storage_file_open(file, furi_string_get_cstr(path), FSAM_READ, FSOM_OPEN_EXISTING)) {
        uint64_t size = storage_file_size(file);
        uint8_t* swap = malloc(size);

        if(size > U8G2_FONT_DATA_STRUCT_SIZE && storage_file_read(file, swap, size) == size) {
            asset_packs->fonts[font] = swap;
            CanvasFontParameters* params = malloc(sizeof(CanvasFontParameters));
            // See lib/u8g2/u8g2_font.c
            params->leading_default = swap[10]; // max_char_height
            params->leading_min = params->leading_default - 2; // good enough
            params->height = MAX((int8_t)swap[15], 0); // ascent_para
            params->descender = MAX((int8_t)swap[16], 0); // descent_para
            asset_packs->font_params[font] = params;
        } else {
            free(swap);
        }
    }
    storage_file_close(file);
}

static void free_font(Font font) {
    free(asset_packs->fonts[font]);
    asset_packs->fonts[font] = NULL;
    free(asset_packs->font_params[font]);
    asset_packs->font_params[font] = NULL;
}

static const char* font_names[] = {
    [FontPrimary] = "Primary",
    [FontSecondary] = "Secondary",
    [FontKeyboard] = "Keyboard",
    [FontBigNumbers] = "BigNumbers",
    [FontBatteryPercent] = "BatteryPercent",
};

static const Icon* find_icon_path(const char* rel, size_t len, bool animated) {
    for(size_t i = 0; i < ICON_PATHS_COUNT; i++) {
        if((ICON_PATHS[i].icon->frame_count > 1) == animated &&
           strncasecmp(ICON_PATHS[i].path, rel, len) == 0 && ICON_PATHS[i].path[len] == '\0') {
            return ICON_PATHS[i].icon;
        }
    }
    return NULL;
}

static bool has_icon_prefix(const char* rel, size_t len) {
    for(size_t i = 0; i < ICON_PATHS_COUNT; i++) {
        if(strncasecmp(ICON_PATHS[i].path, rel, len) == 0 && ICON_PATHS[i].path[len] == '/') {
            return true;
        }
    }
    return false;
}

static void load_icon_dir(
    Storage* storage,
    File* file,
    FuriString* path,
    FuriString* rel_path,
    char* name_buf,
    uint8_t depth) {
    furi_string_printf(
        path, ICONS_FMT, momentum_settings.asset_pack, furi_string_get_cstr(rel_path));

    File* dir = storage_file_alloc(storage);
    if(storage_dir_open(dir, furi_string_get_cstr(path))) {
        FileInfo info;
        while(storage_dir_read(dir, &info, name_buf, ASSET_PACKS_NAME_BUF_SIZE)) {
            if(name_buf[0] == '.') continue;

            size_t rel_len = furi_string_size(rel_path);
            furi_string_cat_printf(rel_path, "/%s", name_buf);
            const char* rel_slash = furi_string_get_cstr(rel_path);
            const char* rel = rel_slash + 1;
            size_t len = furi_string_size(rel_path) - 1;

            if(info.flags & FSF_DIRECTORY) {
                const Icon* icon = find_icon_path(rel, len, true);
                if(icon) {
                    load_icon_animated(icon, rel_slash, path, file);
                } else if(depth < ASSET_PACKS_MAX_ICON_DEPTH && has_icon_prefix(rel, len)) {
                    load_icon_dir(storage, file, path, rel_path, name_buf, depth + 1);
                }
            } else if(len > 4 && strcasecmp(rel + len - 4, ".bmx") == 0) {
                const Icon* icon = find_icon_path(rel, len - 4, false);
                if(icon) {
                    load_icon_static(icon, rel_slash, path, file);
                }
            }

            furi_string_left(rel_path, rel_len);
        }
    }
    storage_dir_close(dir);
    storage_file_free(dir);
}

static void load_fonts_dir(Storage* storage, File* file, FuriString* path, char* name_buf) {
    furi_string_printf(path, ASSET_PACKS_PATH "/%s/Fonts", momentum_settings.asset_pack);
    File* dir = storage_file_alloc(storage);
    if(storage_dir_open(dir, furi_string_get_cstr(path))) {
        FileInfo info;
        while(storage_dir_read(dir, &info, name_buf, ASSET_PACKS_NAME_BUF_SIZE)) {
            if(name_buf[0] == '.' || (info.flags & FSF_DIRECTORY)) continue;

            size_t len = strlen(name_buf);
            if(len <= 4 || strcasecmp(name_buf + len - 4, ".u8f") != 0) continue;

            size_t stem_len = len - 4;
            for(Font font = 0; font < FontTotalNumber; font++) {
                if(asset_packs->fonts[font] == NULL &&
                   strncasecmp(name_buf, font_names[font], stem_len) == 0 &&
                   font_names[font][stem_len] == '\0') {
                    load_font(font, name_buf, path, file);
                    break;
                }
            }
        }
    }
    storage_dir_close(dir);
    storage_file_free(dir);
}

void asset_packs_init(void) {
    if(asset_packs) return;

    const char* pack = momentum_settings.asset_pack;
    if(pack[0] == '\0') return;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* p = furi_string_alloc_printf(ASSET_PACKS_PATH "/%s", pack);
    FileInfo info;
    if(storage_common_stat(storage, furi_string_get_cstr(p), &info) == FSE_OK &&
       info.flags & FSF_DIRECTORY) {
        asset_packs = malloc(sizeof(AssetPacks));
        IconSwapList_init(asset_packs->icons);

        File* f = storage_file_alloc(storage);
        char* name_buf = malloc(ASSET_PACKS_NAME_BUF_SIZE);

        if(ICON_PATHS_COUNT > 0) {
            FuriString* rel_path = furi_string_alloc();
            load_icon_dir(storage, f, p, rel_path, name_buf, 0);
            furi_string_free(rel_path);
        }

        load_fonts_dir(storage, f, p, name_buf);

        free(name_buf);
        storage_file_free(f);
    }
    furi_string_free(p);
    furi_record_close(RECORD_STORAGE);
}

void asset_packs_free(void) {
    if(!asset_packs) return;

    for
        M_EACH(icon_swap, asset_packs->icons, IconSwapList_t) {
            free_icon(icon_swap->replaced);
        }
    IconSwapList_clear(asset_packs->icons);

    for(Font font = 0; font < FontTotalNumber; font++) {
        if(asset_packs->fonts[font] != NULL) {
            free_font(font);
        }
    }

    free(asset_packs);
    asset_packs = NULL;
}

const Icon* asset_packs_swap_icon(const Icon* requested) {
    if(!asset_packs) return requested;
    if((uintptr_t)requested < FLASH_BASE || (uintptr_t)requested > (FLASH_BASE + FLASH_SIZE)) {
        return requested;
    }
    for
        M_EACH(icon_swap, asset_packs->icons, IconSwapList_t) {
            if(icon_swap->original == requested) {
                return icon_swap->replaced;
            }
        }
    return requested;
}
