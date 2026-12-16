#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <storage/storage.h>
#include <flipper_application/flipper_application.h>
#include <flipper_application/application_assets.h>
#include <flipper_application/application_manifest.h>
#include <elf.h>
#include <flipper_application/elf/elf_file.h>
#include <flipper_application/elf/elf_file_i.h>
#include <loader/firmware_api/firmware_api.h>
#include <notification/notification_messages.h>

/* -------------------------------------------------------------------------- */
/* Mock firmware symbols, heap headroom, and in-memory Storage implementation */
/* -------------------------------------------------------------------------- */

const NotificationSequence sequence_empty = {0};

uint32_t elf_symbolname_hash(const char* s) {
    uint32_t hash = 0;
    while(*s) {
        hash = hash * 31U + (uint8_t)*s++;
    }
    return hash;
}

static bool mock_resolver(const ElfApiInterface* interface, uint32_t hash, Elf32_Addr* address) {
    (void)interface;
    (void)hash;
    *address = 0x08000001;
    return true;
}

static const ElfApiInterface mock_api_interface = {
    .api_version_major = 87,
    .api_version_minor = 0,
    .resolver_callback = mock_resolver,
};

const ElfApiInterface* const firmware_api_interface = &mock_api_interface;

bool flipper_application_manifest_is_valid(const FlipperApplicationManifest* manifest) {
    return manifest->base.manifest_magic == FAP_MANIFEST_MAGIC &&
           manifest->base.manifest_version == FAP_MANIFEST_SUPPORTED_VERSION;
}

bool flipper_application_manifest_is_target_compatible(const FlipperApplicationManifest* manifest) {
    return manifest->base.hardware_target_id == 7;
}

bool flipper_application_manifest_is_too_old(
    const FlipperApplicationManifest* manifest,
    const ElfApiInterface* api_interface) {
    return manifest->base.api_version.major >= api_interface->api_version_major;
}

bool flipper_application_manifest_is_too_new(
    const FlipperApplicationManifest* manifest,
    const ElfApiInterface* api_interface) {
    return manifest->base.api_version.major <= api_interface->api_version_major;
}

static size_t g_assets_load_calls = 0;
static size_t g_assets_last_offset = 0;
static size_t g_assets_last_size = 0;

bool flipper_application_assets_load(File* file, const char* elf_path, size_t offset, size_t size) {
    (void)file;
    (void)elf_path;
    g_assets_load_calls++;
    g_assets_last_offset = offset;
    g_assets_last_size = size;
    return true;
}

static size_t g_max_free_block = 65536;
static size_t g_low_heap_calls_remaining = 0;
static size_t g_low_heap_value = 64;

size_t memmgr_heap_get_max_free_block(void) {
    if(g_low_heap_calls_remaining > 0) {
        g_low_heap_calls_remaining--;
        return g_low_heap_value;
    }
    return g_max_free_block;
}

/* Mock Storage / File */
struct Storage {
    const uint8_t* data;
    size_t size;

    /* Metadata range tracking (section header table + .shstrtab) */
    size_t shdr_start;
    size_t shdr_end;
    size_t shstrtab_start;
    size_t shstrtab_end;

    /* Payload range tracking for .fapmeta */
    size_t fapmeta_start;
    size_t fapmeta_end;

    /* Counters */
    size_t total_seeks;
    size_t total_reads;
    size_t metadata_seeks;
    size_t metadata_reads;
    size_t fapmeta_body_reads;
};

struct File {
    Storage* storage;
    size_t pos;
    bool open;
    FS_Error error;
};

static bool range_overlaps(size_t off, size_t len, size_t r_start, size_t r_end) {
    if(r_end <= r_start) return false;
    if(len == 0) return off >= r_start && off < r_end;
    return off < r_end && (off + len) > r_start;
}

static bool is_metadata_pos(const Storage* st, size_t off, size_t len) {
    return range_overlaps(off, len, st->shdr_start, st->shdr_end) ||
           range_overlaps(off, len, st->shstrtab_start, st->shstrtab_end);
}

static void storage_reset_counters(Storage* st) {
    st->total_seeks = 0;
    st->total_reads = 0;
    st->metadata_seeks = 0;
    st->metadata_reads = 0;
    st->fapmeta_body_reads = 0;
}

File* storage_file_alloc(Storage* storage) {
    File* f = calloc(1, sizeof(File));
    f->storage = storage;
    f->error = FSE_OK;
    return f;
}

void storage_file_free(File* file) {
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)path;
    (void)access_mode;
    (void)open_mode;
    if(!file || !file->storage || !file->storage->data) return false;
    file->open = true;
    file->pos = 0;
    file->error = FSE_OK;
    return true;
}

bool storage_file_seek(File* file, uint64_t offset, bool from_start) {
    if(!file || !file->open) return false;
    Storage* st = file->storage;
    uint64_t target = from_start ? offset : (file->pos + offset);
    st->total_seeks++;
    if(is_metadata_pos(st, (size_t)target, 1)) {
        st->metadata_seeks++;
    }
    if(target > st->size) {
        file->error = FSE_INTERNAL;
        return false;
    }
    file->pos = (size_t)target;
    file->error = FSE_OK;
    return true;
}

uint64_t storage_file_tell(File* file) {
    return file ? file->pos : 0;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    if(!file || !file->open) return 0;
    Storage* st = file->storage;
    st->total_reads++;
    if(is_metadata_pos(st, file->pos, bytes_to_read)) {
        st->metadata_reads++;
    }
    if(range_overlaps(file->pos, bytes_to_read, st->fapmeta_start, st->fapmeta_end)) {
        st->fapmeta_body_reads++;
    }
    if(file->pos >= st->size) return 0;
    size_t avail = st->size - file->pos;
    size_t n = bytes_to_read < avail ? bytes_to_read : avail;
    memcpy(buff, st->data + file->pos, n);
    file->pos += n;
    file->error = FSE_OK;
    return n;
}

FS_Error storage_file_get_error(File* file) {
    return file ? file->error : FSE_INTERNAL;
}

/* -------------------------------------------------------------------------- */
/* Synthetic 20-section ELF32 .fap fixture builder                            */
/* -------------------------------------------------------------------------- */

typedef struct {
    uint8_t* data;
    size_t size;
    size_t sections_count;
    size_t shdr_start;
    size_t shdr_end;
    size_t shstrtab_start;
    size_t shstrtab_end;
    size_t fapmeta_start;
    size_t fapmeta_end;
    size_t fapassets_offset;
    size_t fapassets_size;
} FapFixture;

typedef struct {
    bool include_fapassets;
    size_t min_shstrtab_size;
} FapBuildOptions;

static void buf_append(uint8_t** buf, size_t* size, size_t* cap, const void* src, size_t n) {
    if(*size + n > *cap) {
        size_t new_cap = *cap ? *cap * 2 : 1024;
        while(new_cap < *size + n)
            new_cap *= 2;
        *buf = realloc(*buf, new_cap);
        assert(*buf != NULL);
        *cap = new_cap;
    }
    memcpy(*buf + *size, src, n);
    *size += n;
}

static uint32_t strtab_add(uint8_t** st, size_t* len, size_t* cap, const char* s) {
    uint32_t off = (uint32_t)*len;
    buf_append(st, len, cap, s, strlen(s) + 1);
    return off;
}

static FapFixture build_20_section_fap(const FapBuildOptions* opts) {
    const size_t nsec = 20;
    Elf32_Shdr shdrs[20];
    memset(shdrs, 0, sizeof(shdrs));

    uint8_t* img = NULL;
    size_t img_size = 0;
    size_t img_cap = 0;

    Elf32_Ehdr ehdr;
    memset(&ehdr, 0, sizeof(ehdr));
    ehdr.e_ident[0] = 0x7f;
    ehdr.e_ident[1] = 'E';
    ehdr.e_ident[2] = 'L';
    ehdr.e_ident[3] = 'F';
    ehdr.e_shnum = (Elf32_Half)nsec;
    ehdr.e_shstrndx = (Elf32_Half)(nsec - 1);
    ehdr.e_shentsize = sizeof(Elf32_Shdr);
    ehdr.e_entry = 0;
    buf_append(&img, &img_size, &img_cap, &ehdr, sizeof(ehdr));

    uint8_t* shstr = NULL;
    size_t shstr_len = 0;
    size_t shstr_cap = 0;
    uint8_t zero = 0;
    buf_append(&shstr, &shstr_len, &shstr_cap, &zero, 1); /* index 0 = "" */

    /* Section 1: .text */
    uint8_t text_bytes[16] = {0x00, 0xbf, 0x70, 0x47};
    shdrs[1].sh_name = strtab_add(&shstr, &shstr_len, &shstr_cap, ".text");
    shdrs[1].sh_type = SHT_PROGBITS;
    shdrs[1].sh_flags = SHF_ALLOC | SHF_EXECINSTR;
    shdrs[1].sh_offset = (Elf32_Off)img_size;
    shdrs[1].sh_size = sizeof(text_bytes);
    shdrs[1].sh_addralign = 4;
    buf_append(&img, &img_size, &img_cap, text_bytes, sizeof(text_bytes));

    /* Section 2: .rodata */
    uint8_t rodata_bytes[12] = "hello-fap!!";
    shdrs[2].sh_name = strtab_add(&shstr, &shstr_len, &shstr_cap, ".rodata");
    shdrs[2].sh_type = SHT_PROGBITS;
    shdrs[2].sh_flags = SHF_ALLOC;
    shdrs[2].sh_offset = (Elf32_Off)img_size;
    shdrs[2].sh_size = sizeof(rodata_bytes);
    shdrs[2].sh_addralign = 4;
    buf_append(&img, &img_size, &img_cap, rodata_bytes, sizeof(rodata_bytes));

    /* Section 3: .data */
    uint8_t data_bytes[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    shdrs[3].sh_name = strtab_add(&shstr, &shstr_len, &shstr_cap, ".data");
    shdrs[3].sh_type = SHT_PROGBITS;
    shdrs[3].sh_flags = SHF_ALLOC | SHF_WRITE;
    shdrs[3].sh_offset = (Elf32_Off)img_size;
    shdrs[3].sh_size = sizeof(data_bytes);
    shdrs[3].sh_addralign = 4;
    buf_append(&img, &img_size, &img_cap, data_bytes, sizeof(data_bytes));

    /* Section 4: .bss */
    shdrs[4].sh_name = strtab_add(&shstr, &shstr_len, &shstr_cap, ".bss");
    shdrs[4].sh_type = SHT_NOBITS;
    shdrs[4].sh_flags = SHF_ALLOC | SHF_WRITE;
    shdrs[4].sh_offset = (Elf32_Off)img_size;
    shdrs[4].sh_size = 16;
    shdrs[4].sh_addralign = 4;

    /* Section 5: .fast.rel.text (version=1, records_count=0) */
    uint8_t fast_rel_bytes[5] = {1, 0, 0, 0, 0};
    shdrs[5].sh_name = strtab_add(&shstr, &shstr_len, &shstr_cap, ".fast.rel.text");
    shdrs[5].sh_type = SHT_PROGBITS;
    shdrs[5].sh_flags = 0;
    shdrs[5].sh_offset = (Elf32_Off)img_size;
    shdrs[5].sh_size = sizeof(fast_rel_bytes);
    shdrs[5].sh_addralign = 1;
    buf_append(&img, &img_size, &img_cap, fast_rel_bytes, sizeof(fast_rel_bytes));

    /* Sections 6..16: realistic non-alloc metadata/unused sections */
    const char* extra_names[11] = {
        ".comment",
        ".ARM.attributes",
        ".ARM.exidx",
        ".note.gnu.build-id",
        ".debug_info",
        ".debug_abbrev",
        ".debug_line",
        ".debug_str",
        ".debug_frame",
        ".debug_loc",
        ".debug_ranges",
    };
    for(size_t i = 0; i < 11; i++) {
        size_t idx = 6 + i;
        shdrs[idx].sh_name = strtab_add(&shstr, &shstr_len, &shstr_cap, extra_names[i]);
        shdrs[idx].sh_type = SHT_PROGBITS;
        shdrs[idx].sh_flags = 0;
        shdrs[idx].sh_offset = (Elf32_Off)img_size;
        shdrs[idx].sh_size = 0;
        shdrs[idx].sh_addralign = 1;
    }

    /* Section 17: .fapassets (or unused placeholder when omitted) */
    size_t fapassets_off = 0;
    size_t fapassets_sz = 0;
    if(opts->include_fapassets) {
        uint8_t assets_payload[24] = "MOCK_FAP_ASSETS_PAYLOAD";
        shdrs[17].sh_name = strtab_add(&shstr, &shstr_len, &shstr_cap, ".fapassets");
        shdrs[17].sh_type = SHT_PROGBITS;
        shdrs[17].sh_flags = 0;
        shdrs[17].sh_offset = (Elf32_Off)img_size;
        shdrs[17].sh_size = sizeof(assets_payload);
        shdrs[17].sh_addralign = 1;
        fapassets_off = img_size;
        fapassets_sz = sizeof(assets_payload);
        buf_append(&img, &img_size, &img_cap, assets_payload, sizeof(assets_payload));
    } else {
        shdrs[17].sh_name = strtab_add(&shstr, &shstr_len, &shstr_cap, ".fapunused");
        shdrs[17].sh_type = SHT_PROGBITS;
        shdrs[17].sh_flags = 0;
        shdrs[17].sh_offset = (Elf32_Off)img_size;
        shdrs[17].sh_size = 0;
        shdrs[17].sh_addralign = 1;
    }

    /* Section 18: .fapmeta */
    FlipperApplicationManifest manifest;
    memset(&manifest, 0, sizeof(manifest));
    manifest.base.manifest_magic = FAP_MANIFEST_MAGIC;
    manifest.base.manifest_version = FAP_MANIFEST_SUPPORTED_VERSION;
    manifest.base.api_version.major = 87;
    manifest.base.api_version.minor = 0;
    manifest.base.hardware_target_id = 7;
    manifest.stack_size = 2048;
    manifest.app_version = 1;
    strncpy(manifest.name, "BatchTestApp", sizeof(manifest.name) - 1);
    manifest.has_icon = 0;
    manifest.flags = FlipperApplicationFlagDefault;

    shdrs[18].sh_name = strtab_add(&shstr, &shstr_len, &shstr_cap, ".fapmeta");
    shdrs[18].sh_type = SHT_PROGBITS;
    shdrs[18].sh_flags = 0;
    shdrs[18].sh_offset = (Elf32_Off)img_size;
    shdrs[18].sh_size = sizeof(manifest);
    shdrs[18].sh_addralign = 1;
    size_t fapmeta_start = img_size;
    buf_append(&img, &img_size, &img_cap, &manifest, sizeof(manifest));
    size_t fapmeta_end = img_size;

    /* Optional padding in .shstrtab to exceed ELF_SHSTRTAB_CACHE_MAX (1024) */
    while(shstr_len < opts->min_shstrtab_size) {
        strtab_add(&shstr, &shstr_len, &shstr_cap, ".padding_section_name_for_large_shstrtab");
    }

    /* Section 19: .shstrtab */
    shdrs[19].sh_name = strtab_add(&shstr, &shstr_len, &shstr_cap, ".shstrtab");
    shdrs[19].sh_type = SHT_STRTAB;
    shdrs[19].sh_flags = 0;
    shdrs[19].sh_offset = (Elf32_Off)img_size;
    shdrs[19].sh_size = (Elf32_Word)shstr_len;
    shdrs[19].sh_addralign = 1;
    size_t shstrtab_start = img_size;
    buf_append(&img, &img_size, &img_cap, shstr, shstr_len);
    size_t shstrtab_end = img_size;
    free(shstr);

    /* Append section header table at end of file */
    size_t shdr_start = img_size;
    buf_append(&img, &img_size, &img_cap, shdrs, sizeof(shdrs));
    size_t shdr_end = img_size;

    /* Patch e_shoff in ELF header */
    ehdr.e_shoff = (Elf32_Off)shdr_start;
    memcpy(img, &ehdr, sizeof(ehdr));

    return (FapFixture){
        .data = img,
        .size = img_size,
        .sections_count = nsec,
        .shdr_start = shdr_start,
        .shdr_end = shdr_end,
        .shstrtab_start = shstrtab_start,
        .shstrtab_end = shstrtab_end,
        .fapmeta_start = fapmeta_start,
        .fapmeta_end = fapmeta_end,
        .fapassets_offset = fapassets_off,
        .fapassets_size = fapassets_sz,
    };
}

static Storage storage_from_fixture(const FapFixture* fx, size_t override_size) {
    return (Storage){
        .data = fx->data,
        .size = override_size ? override_size : fx->size,
        .shdr_start = fx->shdr_start,
        .shdr_end = fx->shdr_end,
        .shstrtab_start = fx->shstrtab_start,
        .shstrtab_end = fx->shstrtab_end,
        .fapmeta_start = fx->fapmeta_start,
        .fapmeta_end = fx->fapmeta_end,
    };
}

static bool dummy_process_section(File* file, size_t offset, size_t size, void* context) {
    (void)file;
    (void)offset;
    (void)size;
    size_t* calls = context;
    (*calls)++;
    return true;
}

/* -------------------------------------------------------------------------- */
/* Test cases                                                                 */
/* -------------------------------------------------------------------------- */

static void test_20_section_fap_ipc_budget(void) {
    FapBuildOptions opts = {.include_fapassets = true, .min_shstrtab_size = 0};
    FapFixture fx = build_20_section_fap(&opts);
    Storage st = storage_from_fixture(&fx, 0);

    g_assets_load_calls = 0;
    FlipperApplication* app = flipper_application_alloc(&st, &mock_api_interface);

    /* Measure elf_file_open separately? No, flipper_application_preload includes elf_file_open,
     * which reads the ELF header (offset 0, not metadata) + shstrtab shdr (1 seek + 1 read = 2 metadata IPCs).
     * Let's measure BOTH full flipper_application_preload and post-open metadata IPCs. */
    storage_reset_counters(&st);
    FlipperApplicationPreloadStatus status =
        flipper_application_preload(app, "/ext/apps/test.fap");
    assert(status == FlipperApplicationPreloadStatusSuccess);

    const FlipperApplicationManifest* manifest = flipper_application_get_manifest(app);
    assert(strcmp(manifest->name, "BatchTestApp") == 0);
    assert(g_assets_load_calls == 1);
    assert(g_assets_last_offset == fx.fapassets_offset);
    assert(g_assets_last_size == fx.fapassets_size);
    assert(st.fapmeta_body_reads == 1);

    /* elf_file_open issues 2 metadata IPCs (seek+read shstrtab shdr);
     * section-table scan + .fapassets + .fapmeta lookup metadata IPCs are the remainder. */
    size_t total_meta_ipcs = st.metadata_seeks + st.metadata_reads;
    size_t post_open_meta_ipcs = total_meta_ipcs - 2;
    size_t max_budget = 2 + 2 * ((fx.sections_count - 1 + 7) / 8); /* 2 + 2 * ceil(19/8) = 8 */

    printf(
        "[bench] 20-section .fap preload: total_seeks=%zu total_reads=%zu "
        "post_open_meta_ipcs=%zu (budget<=%zu)\n",
        st.total_seeks,
        st.total_reads,
        post_open_meta_ipcs,
        max_budget);

    assert(post_open_meta_ipcs <= max_budget);
    assert(post_open_meta_ipcs == 8);

    /* Functional parity: map to memory */
    FlipperApplicationLoadStatus map_status = flipper_application_map_to_memory(app);
    assert(map_status == FlipperApplicationLoadStatusSuccess);

    flipper_application_free(app);
    free(fx.data);
}

static void test_large_shstrtab_fallback(void) {
    FapBuildOptions opts = {.include_fapassets = true, .min_shstrtab_size = 1400};
    FapFixture fx = build_20_section_fap(&opts);
    assert(fx.shstrtab_end - fx.shstrtab_start > 1024);

    Storage st = storage_from_fixture(&fx, 0);
    g_assets_load_calls = 0;

    FlipperApplication* app = flipper_application_alloc(&st, &mock_api_interface);
    FlipperApplicationPreloadStatus status = flipper_application_preload(app, "/ext/apps/big.fap");
    assert(status == FlipperApplicationPreloadStatusSuccess);
    assert(strcmp(flipper_application_get_manifest(app)->name, "BatchTestApp") == 0);
    assert(g_assets_load_calls == 1);
    assert(g_assets_last_offset == fx.fapassets_offset);
    assert(g_assets_last_size == fx.fapassets_size);

    flipper_application_free(app);
    free(fx.data);
}

static void test_missing_fapassets_zero_extra_ipcs(void) {
    FapBuildOptions opts = {.include_fapassets = false, .min_shstrtab_size = 0};
    FapFixture fx = build_20_section_fap(&opts);
    Storage st = storage_from_fixture(&fx, 0);

    ELFFile* elf = elf_file_alloc(&st, &mock_api_interface);
    assert(elf_file_open(elf, "/ext/apps/noassets.fap"));
    assert(elf_file_load_section_table(elf) == ElfLoadSectionTableResultSuccess);

    storage_reset_counters(&st);
    size_t cb_calls = 0;
    ElfProcessSectionResult res =
        elf_process_section(elf, ".fapassets", dummy_process_section, &cb_calls);
    assert(res == ElfProcessSectionResultNotFound);
    assert(cb_calls == 0);
    assert(st.total_seeks == 0);
    assert(st.total_reads == 0);
    elf_file_free(elf);

    /* Also verify full flipper_application_preload succeeds without .fapassets */
    g_assets_load_calls = 0;
    FlipperApplication* app = flipper_application_alloc(&st, &mock_api_interface);
    assert(
        flipper_application_preload(app, "/ext/apps/noassets.fap") ==
        FlipperApplicationPreloadStatusSuccess);
    assert(g_assets_load_calls == 0);
    flipper_application_free(app);

    free(fx.data);
}

static void test_preload_manifest_then_preload(void) {
    FapBuildOptions opts = {.include_fapassets = true, .min_shstrtab_size = 0};
    FapFixture fx = build_20_section_fap(&opts);
    Storage st = storage_from_fixture(&fx, 0);

    g_assets_load_calls = 0;
    FlipperApplication* app = flipper_application_alloc(&st, &mock_api_interface);

    /* Step 1: preload_manifest reads .fapmeta once */
    assert(
        flipper_application_preload_manifest(app, "/ext/apps/browse.fap") ==
        FlipperApplicationPreloadStatusSuccess);
    assert(strcmp(flipper_application_get_manifest(app)->name, "BatchTestApp") == 0);
    assert(st.fapmeta_body_reads == 1);
    assert(g_assets_load_calls == 0);

    /* Step 2: follow-up preload skips .fapmeta and processes .fapassets */
    storage_reset_counters(&st);
    assert(
        flipper_application_preload(app, "/ext/apps/browse.fap") ==
        FlipperApplicationPreloadStatusSuccess);
    assert(st.fapmeta_body_reads == 0);
    assert(g_assets_load_calls == 1);
    assert(g_assets_last_offset == fx.fapassets_offset);
    assert(g_assets_last_size == fx.fapassets_size);

    size_t meta_ipcs = st.metadata_seeks + st.metadata_reads;
    assert(meta_ipcs == 8);

    flipper_application_free(app);
    free(fx.data);
}

static void test_truncated_fap_clean_error(void) {
    FapBuildOptions opts = {.include_fapassets = true, .min_shstrtab_size = 0};
    FapFixture fx = build_20_section_fap(&opts);

    /* Truncate in the middle of the section header table (after 5 headers) */
    size_t trunc_size = fx.shdr_start + 5 * sizeof(Elf32_Shdr) + 12;
    Storage st = storage_from_fixture(&fx, trunc_size);

    /* Direct ELFFile check: error returned, section_table_scanned stays false, no leaks */
    ELFFile* elf = elf_file_alloc(&st, &mock_api_interface);
    /* Put shstrtab header before truncation? Wait: shstrndx is 19, which is past trunc_size,
     * so elf_file_open would fail if we truncate before shstrndx.
     * To test elf_file_load_section_table specifically, we truncate right after shdr[18]
     * OR test both! Let's test truncating at shdr_start + 5*40 via flipper_application_preload,
     * and also test truncating section table after opening. */
    assert(!elf_file_open(elf, "/ext/apps/trunc.fap"));
    elf_file_free(elf);

    /* Now open valid file, then shrink storage size before elf_file_load_section_table
     * to simulate a truncated section header table mid-scan. */
    Storage st2 = storage_from_fixture(&fx, 0);
    ELFFile* elf2 = elf_file_alloc(&st2, &mock_api_interface);
    assert(elf_file_open(elf2, "/ext/apps/trunc2.fap"));
    st2.size = fx.shdr_start + 5 * sizeof(Elf32_Shdr) + 12;
    assert(elf_file_load_section_table(elf2) == ElfLoadSectionTableResultError);
    elf_file_free(elf2);

    free(fx.data);
}

static void test_low_heap_stack_fallback(void) {
    FapBuildOptions opts = {.include_fapassets = true, .min_shstrtab_size = 0};
    FapFixture fx = build_20_section_fap(&opts);
    Storage st = storage_from_fixture(&fx, 0);

    /* Force both batch header allocation (320 B) and .shstrtab cache allocation to fail
     * inside elf_file_load_section_table, while allowing subsequent section data allocs. */
    g_low_heap_value = 64;
    g_low_heap_calls_remaining = 2;

    g_assets_load_calls = 0;
    FlipperApplication* app = flipper_application_alloc(&st, &mock_api_interface);
    FlipperApplicationPreloadStatus status = flipper_application_preload(app, "/ext/apps/oom.fap");
    assert(status == FlipperApplicationPreloadStatusSuccess);
    assert(strcmp(flipper_application_get_manifest(app)->name, "BatchTestApp") == 0);
    assert(g_assets_load_calls == 1);
    flipper_application_free(app);

    /* Also verify elf_find_section_fast (via preload_manifest) succeeds under low heap
     * using the stack-allocated Elf32_Shdr fallback. */
    g_low_heap_value = 64;
    g_low_heap_calls_remaining = 10;
    FlipperApplication* app2 = flipper_application_alloc(&st, &mock_api_interface);
    assert(
        flipper_application_preload_manifest(app2, "/ext/apps/oom_manifest.fap") ==
        FlipperApplicationPreloadStatusSuccess);
    assert(strcmp(flipper_application_get_manifest(app2)->name, "BatchTestApp") == 0);
    flipper_application_free(app2);
    g_low_heap_calls_remaining = 0;

    free(fx.data);
}

int main(void) {
    test_20_section_fap_ipc_budget();
    test_large_shstrtab_fallback();
    test_missing_fapassets_zero_extra_ipcs();
    test_preload_manifest_then_preload();
    test_truncated_fap_clean_error();
    test_low_heap_stack_fallback();
    puts("elf_section_batch host tests passed");
    return 0;
}
