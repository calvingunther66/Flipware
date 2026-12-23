#include "asset_packs_i.h"

#include "settings.h"

#include <assets_icons.h>
#include <core/dangerous_defines.h>
#include <furi_hal.h>
#include <gui/icon_i.h>
#include <stdlib.h>
#include <storage/storage.h>
#include <strings.h>
#include <toolbox/compress.h>

#define TAG "AssetPacks"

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

static void load_icon_animated(
    const Icon* original,
    FuriString* path,
    File* file,
    CompressIcon* icon_decoder) {
    size_t base_len = furi_string_size(path);
    furi_string_cat_str(path, "/meta");
    if(storage_file_open(file, furi_string_get_cstr(path), FSAM_READ, FSOM_OPEN_EXISTING)) {
        AnimatedIconMetaFile meta;
        bool ok = storage_file_read(file, &meta, sizeof(meta)) == sizeof(meta);
        storage_file_close(file);

        if(ok && meta.width > 0 && meta.width <= UINT16_MAX && meta.height > 0 &&
           meta.height <= UINT16_MAX && meta.frame_rate >= 0 && meta.frame_rate <= UINT8_MAX &&
           meta.frame_count > 0 && meta.frame_count <= UINT8_MAX) {
            AnimatedIconSwap* swap =
                malloc(sizeof(AnimatedIconSwap) + (sizeof(uint8_t*) * (size_t)meta.frame_count));
            if(!swap) return;

            int loaded = 0;
            for(int i = 0; i < meta.frame_count; i++) {
                furi_string_left(path, base_len);
                furi_string_cat_printf(path, "/frame_%02d.bm", i);
                if(storage_file_open(
                       file, furi_string_get_cstr(path), FSAM_READ, FSOM_OPEN_EXISTING)) {
                    uint64_t frame_size = storage_file_size(file);
                    if(frame_size > 0 && frame_size <= ASSET_PACKS_MAX_FRAME_SIZE) {
                        uint8_t* frame = malloc((size_t)frame_size);
                        if(frame) {
                            ok = storage_file_read(file, frame, (size_t)frame_size) == frame_size;
                            storage_file_close(file);
                            if(ok && compress_icon_validate(
                                         icon_decoder,
                                         frame,
                                         (size_t)frame_size,
                                         (uint16_t)meta.width,
                                         (uint16_t)meta.height,
                                         COMPRESS_ICON_MAX_DECODED_SIZE)) {
                                swap->frames[loaded++] = frame;
                                continue;
                            }
                            free(frame);
                            break;
                        }
                    }
                    storage_file_close(file);
                } else {
                    storage_file_close(file);
                }
                break;
            }

            if(loaded == meta.frame_count) {
                FURI_CONST_ASSIGN(swap->icon.width, meta.width);
                FURI_CONST_ASSIGN(swap->icon.height, meta.height);
                FURI_CONST_ASSIGN(swap->icon.frame_count, meta.frame_count);
                FURI_CONST_ASSIGN(swap->icon.frame_rate, meta.frame_rate);
                FURI_CONST_ASSIGN_PTR(swap->icon.frames, swap->frames);

                IconSwapArray_push_back(
                    asset_packs->icons,
                    (IconSwap){
                        .original = original,
                        .replaced = &swap->icon,
                    });
            } else {
                for(int i = 0; i < loaded; i++) {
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

static void load_icon_static(
    const Icon* original,
    FuriString* path,
    File* file,
    CompressIcon* icon_decoder) {
    if(storage_file_open(file, furi_string_get_cstr(path), FSAM_READ, FSOM_OPEN_EXISTING)) {
        StaticIconBmxHeader header;
        uint64_t file_size = storage_file_size(file);
        if(file_size > sizeof(header) &&
           (file_size - sizeof(header)) <= ASSET_PACKS_MAX_FRAME_SIZE &&
           storage_file_read(file, &header, sizeof(header)) == sizeof(header) &&
           header.width > 0 && header.width <= UINT16_MAX && header.height > 0 &&
           header.height <= UINT16_MAX) {
            size_t frame_size = (size_t)(file_size - sizeof(header));
            StaticIconSwap* swap = malloc(sizeof(StaticIconSwap) + frame_size);

            if(swap) {
                if(storage_file_read(file, swap->frame, frame_size) == frame_size &&
                   compress_icon_validate(
                       icon_decoder,
                       swap->frame,
                       frame_size,
                       (uint16_t)header.width,
                       (uint16_t)header.height,
                       COMPRESS_ICON_MAX_DECODED_SIZE)) {
                    FURI_CONST_ASSIGN(swap->icon.width, header.width);
                    FURI_CONST_ASSIGN(swap->icon.height, header.height);
                    FURI_CONST_ASSIGN(swap->icon.frame_count, 1);
                    FURI_CONST_ASSIGN(swap->icon.frame_rate, 0);
                    FURI_CONST_ASSIGN_PTR(swap->icon.frames, swap->frames);
                    swap->frames[0] = swap->frame;

                    IconSwapArray_push_back(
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

static void load_font(Font font, FuriString* path, File* file) {
    if(storage_file_open(file, furi_string_get_cstr(path), FSAM_READ, FSOM_OPEN_EXISTING)) {
        uint64_t size = storage_file_size(file);
        if(size > U8G2_FONT_DATA_STRUCT_SIZE && size <= ASSET_PACKS_MAX_FONT_SIZE) {
            uint8_t* swap = malloc((size_t)size);
            if(swap) {
                if(storage_file_read(file, swap, (size_t)size) == size) {
                    CanvasFontParameters* params = malloc(sizeof(CanvasFontParameters));
                    if(params) {
                        // See lib/u8g2/u8g2_font.c
                        params->leading_default = swap[10]; // max_char_height
                        params->leading_min = params->leading_default - 2; // good enough
                        params->height = MAX((int8_t)swap[15], 0); // ascent_para
                        params->descender = MAX((int8_t)swap[16], 0); // descent_para
                        asset_packs->fonts[font] = swap;
                        asset_packs->font_params[font] = params;
                    } else {
                        free(swap);
                    }
                } else {
                    free(swap);
                }
            }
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

static inline unsigned char ascii_tolower(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c - 'A' + 'a') : c;
}

static int icon_swap_cmp(const void* a, const void* b) {
    uintptr_t lhs = (uintptr_t)((const IconSwap*)a)->original;
    uintptr_t rhs = (uintptr_t)((const IconSwap*)b)->original;
    if(lhs < rhs) return -1;
    if(lhs > rhs) return 1;
    return 0;
}

static const Icon* find_icon_path(const char* rel, size_t len, char term, bool animated) {
    size_t lo = 0;
    size_t hi = ICON_PATHS_COUNT;
    unsigned char term_lower = ascii_tolower((unsigned char)term);

    while(lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const char* path = ICON_PATHS[mid].path;
        int cmp = strncasecmp(path, rel, len);
        if(cmp == 0) {
            unsigned char ch = ascii_tolower((unsigned char)path[len]);
            if(ch < term_lower) {
                cmp = -1;
            } else if(ch > term_lower) {
                cmp = 1;
            }
        }

        if(cmp < 0) {
            lo = mid + 1;
        } else if(cmp > 0) {
            hi = mid;
        } else {
            if(term == '/' || (ICON_PATHS[mid].icon->frame_count > 1) == animated) {
                return ICON_PATHS[mid].icon;
            }
            return NULL;
        }
    }
    return NULL;
}

static void load_icon_dir(
    Storage* storage,
    File* file,
    FuriString* path,
    size_t icons_len,
    char* name_buf,
    CompressIcon* icon_decoder,
    uint8_t depth) {
    File* dir = storage_file_alloc(storage);
    if(storage_dir_open(dir, furi_string_get_cstr(path))) {
        size_t dir_len = furi_string_size(path);
        FileInfo info;
        while(storage_dir_read(dir, &info, name_buf, ASSET_PACKS_NAME_BUF_SIZE)) {
            if(name_buf[0] == '.') continue;

            furi_string_push_back(path, '/');
            furi_string_cat_str(path, name_buf);
            const char* rel = furi_string_get_cstr(path) + icons_len + 1;
            size_t len = furi_string_size(path) - icons_len - 1;

            if(info.flags & FSF_DIRECTORY) {
                const Icon* icon = find_icon_path(rel, len, '\0', true);
                if(icon) {
                    load_icon_animated(icon, path, file, icon_decoder);
                } else if(depth < ASSET_PACKS_MAX_ICON_DEPTH && find_icon_path(rel, len, '/', false)) {
                    load_icon_dir(
                        storage, file, path, icons_len, name_buf, icon_decoder, depth + 1);
                }
            } else if(len > 4 && strcasecmp(rel + len - 4, ".bmx") == 0) {
                const Icon* icon = find_icon_path(rel, len - 4, '\0', false);
                if(icon) {
                    load_icon_static(icon, path, file, icon_decoder);
                }
            }

            furi_string_left(path, dir_len);
        }
    }
    storage_dir_close(dir);
    storage_file_free(dir);
}

static void load_fonts_dir(Storage* storage, File* file, FuriString* path, char* name_buf) {
    File* dir = storage_file_alloc(storage);
    if(storage_dir_open(dir, furi_string_get_cstr(path))) {
        size_t fonts_len = furi_string_size(path);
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
                    furi_string_push_back(path, '/');
                    furi_string_cat_str(path, name_buf);
                    load_font(font, path, file);
                    furi_string_left(path, fonts_len);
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
        if(asset_packs) {
            IconSwapArray_init(asset_packs->icons);

            char* name_buf = malloc(ASSET_PACKS_NAME_BUF_SIZE);
            if(name_buf) {
                File* f = storage_file_alloc(storage);
                size_t pack_len = furi_string_size(p);

                if(ICON_PATHS_COUNT > 0) {
                    CompressIcon* icon_decoder =
                        compress_icon_alloc(COMPRESS_ICON_MAX_DECODED_SIZE);
                    if(icon_decoder) {
                        furi_string_cat_str(p, "/Icons");
                        load_icon_dir(
                            storage, f, p, furi_string_size(p), name_buf, icon_decoder, 0);
                        furi_string_left(p, pack_len);
                        compress_icon_free(icon_decoder);

                        size_t icon_count = IconSwapArray_size(asset_packs->icons);
                        if(icon_count > 1) {
                            qsort(
                                IconSwapArray_get(asset_packs->icons, 0),
                                icon_count,
                                sizeof(IconSwap),
                                icon_swap_cmp);
                        }
                        if(icon_count > 0) {
                            IconSwapArray_reserve(asset_packs->icons, icon_count);
                        }
                    }
                }

                furi_string_cat_str(p, "/Fonts");
                load_fonts_dir(storage, f, p, name_buf);

                free(name_buf);
                storage_file_free(f);
            } else {
                IconSwapArray_clear(asset_packs->icons);
                free(asset_packs);
                asset_packs = NULL;
            }
        }
    }
    furi_string_free(p);
    furi_record_close(RECORD_STORAGE);
}

void asset_packs_free(void) {
    if(!asset_packs) return;

    for
        M_EACH(icon_swap, asset_packs->icons, IconSwapArray_t) {
            free_icon(icon_swap->replaced);
        }
    IconSwapArray_clear(asset_packs->icons);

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

    size_t hi = IconSwapArray_size(asset_packs->icons);
    if(hi == 0) return requested;

    const IconSwap* icons = IconSwapArray_cget(asset_packs->icons, 0);
    uintptr_t target = (uintptr_t)requested;
    size_t lo = 0;
    while(lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uintptr_t current = (uintptr_t)icons[mid].original;
        if(current < target) {
            lo = mid + 1;
        } else if(current > target) {
            hi = mid;
        } else {
            return icons[mid].replaced;
        }
    }
    return requested;
}
