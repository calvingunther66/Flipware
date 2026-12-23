#include <update_util/dfu_file.h>
#include <toolbox/crc32_calc.h>

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_FLASH_BASE        0x08000000U
#define TEST_FLASH_PAGE_SIZE   0x1000U
#define TEST_FLASH_TOTAL_PAGES 256U
#define TEST_FLASH_FREE_END    0x080C0000U /* 192 pages of 4 KiB */
#define TEST_FLASH_FREE_PAGES  ((TEST_FLASH_FREE_END - TEST_FLASH_BASE) / TEST_FLASH_PAGE_SIZE)

#define TEST_DFU_VENDOR  0x0483U
#define TEST_DFU_PRODUCT 0xDF11U
#define TEST_DFU_DEVICE  0xFFFFU

struct File {
    const uint8_t* data;
    size_t size;
    size_t pos;
    bool open;
};

/* --- Storage stubs --- */

bool storage_file_is_open(File* file) {
    return file && file->open;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    if(!file || !file->open || file->pos >= file->size) {
        return 0;
    }
    size_t avail = file->size - file->pos;
    size_t to_copy = bytes_to_read < avail ? bytes_to_read : avail;
    memcpy(buff, file->data + file->pos, to_copy);
    file->pos += to_copy;
    return to_copy;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    if(!file || !file->open) {
        return false;
    }
    uint64_t target = from_start ? (uint64_t)offset : (uint64_t)file->pos + (uint64_t)offset;
    if(target > file->size) {
        return false;
    }
    file->pos = (size_t)target;
    return true;
}

uint64_t storage_file_tell(File* file) {
    return (file && file->open) ? (uint64_t)file->pos : 0;
}

uint64_t storage_file_size(File* file) {
    return (file && file->open) ? (uint64_t)file->size : 0;
}

/* --- Flash HAL stubs (mirroring targets/f7/furi_hal/furi_hal_flash.c) --- */

size_t furi_hal_flash_get_page_size(void) {
    return TEST_FLASH_PAGE_SIZE;
}

size_t furi_hal_flash_get_base(void) {
    return TEST_FLASH_BASE;
}

const void* furi_hal_flash_get_free_end_address(void) {
    return (const void*)(uintptr_t)TEST_FLASH_FREE_END;
}

int16_t furi_hal_flash_get_page_number(size_t address) {
    const size_t flash_base = furi_hal_flash_get_base();
    if((address < flash_base) ||
       (address > flash_base + TEST_FLASH_TOTAL_PAGES * TEST_FLASH_PAGE_SIZE)) {
        return -1;
    }
    return (int16_t)((address - flash_base) / TEST_FLASH_PAGE_SIZE);
}

/* --- Callback harness mirroring update_task_worker_flasher.c --- */

static bool test_check_address_boundaries(const size_t address) {
    const size_t min_allowed_address = furi_hal_flash_get_base();
    const size_t max_allowed_address = (size_t)furi_hal_flash_get_free_end_address();
    return (address >= min_allowed_address) && (address < max_allowed_address);
}

typedef struct {
    size_t task_calls;
    size_t protected_page_calls;
    uint8_t pages[16];
    uint16_t lens[16];
    uint8_t first_bytes[16];
    uint8_t last_progress;
} TaskRecorder;

static TaskRecorder g_rec;

static void reset_recorder(void) {
    memset(&g_rec, 0, sizeof(g_rec));
}

static bool
    test_task_cb(const uint8_t i_page, const uint8_t* update_block, uint16_t update_block_len) {
    if(g_rec.task_calls < 16) {
        g_rec.pages[g_rec.task_calls] = i_page;
        g_rec.lens[g_rec.task_calls] = update_block_len;
        g_rec.first_bytes[g_rec.task_calls] = update_block_len > 0 ? update_block[0] : 0;
    }
    if(i_page >= TEST_FLASH_FREE_PAGES) {
        g_rec.protected_page_calls++;
    }
    g_rec.task_calls++;
    return true;
}

static void test_progress_cb(const uint8_t progress, void* context) {
    (void)context;
    g_rec.last_progress = progress;
}

/* --- DfuSe image builder --- */

typedef struct {
    uint32_t header_addr;
    uint32_t header_size;
    size_t actual_payload_len;
    uint8_t fill_byte;
} TestDfuElement;

static uint8_t*
    build_dfu_image(const TestDfuElement* elements, uint32_t nb_elements, size_t* out_len) {
    size_t elements_bytes = 0;
    for(uint32_t i = 0; i < nb_elements; ++i) {
        elements_bytes += sizeof(ImageElementHeader) + elements[i].actual_payload_len;
    }

    size_t image_size = sizeof(DfuPrefix) + sizeof(TargetPrefix) + elements_bytes;
    size_t total_size = image_size + sizeof(DfuSuffix);
    uint8_t* buf = calloc(1, total_size);
    assert(buf != NULL);

    size_t off = 0;

    DfuPrefix prefix;
    memset(&prefix, 0, sizeof(prefix));
    memcpy(prefix.szSignature, "DfuSe", 5);
    prefix.bVersion = 1;
    prefix.DFUImageSize = (uint32_t)image_size;
    prefix.bTargets = 1;
    memcpy(buf + off, &prefix, sizeof(prefix));
    off += sizeof(prefix);

    TargetPrefix target;
    memset(&target, 0, sizeof(target));
    memcpy(target.szSignature, "Target", 6);
    target.dwTargetSize = (uint32_t)elements_bytes;
    target.dwNbElements = nb_elements;
    memcpy(buf + off, &target, sizeof(target));
    off += sizeof(target);

    for(uint32_t i = 0; i < nb_elements; ++i) {
        ImageElementHeader hdr;
        hdr.dwElementAddress = elements[i].header_addr;
        hdr.dwElementSize = elements[i].header_size;
        memcpy(buf + off, &hdr, sizeof(hdr));
        off += sizeof(hdr);

        if(elements[i].actual_payload_len > 0) {
            memset(buf + off, elements[i].fill_byte, elements[i].actual_payload_len);
            off += elements[i].actual_payload_len;
        }
    }

    DfuSuffix suffix;
    memset(&suffix, 0, sizeof(suffix));
    suffix.bcdDevice = TEST_DFU_DEVICE;
    suffix.idProduct = TEST_DFU_PRODUCT;
    suffix.idVendor = TEST_DFU_VENDOR;
    suffix.bcdDFU = 0x011A;
    suffix.ucDfuSignature_U = 'U';
    suffix.ucDfuSignature_F = 'F';
    suffix.ucDfuSignature_D = 'D';
    suffix.bLength = sizeof(DfuSuffix);
    memcpy(buf + off, &suffix, sizeof(suffix));

    /* Last 4 bytes = inverted CRC32 of all preceding bytes */
    uint32_t crc = crc32_calc_buffer(0, buf, total_size - sizeof(uint32_t));
    uint32_t inv_crc = ~crc;
    memcpy(buf + total_size - sizeof(uint32_t), &inv_crc, sizeof(uint32_t));

    *out_len = total_size;
    return buf;
}

static const DfuValidationParams g_params = {
    .vendor = TEST_DFU_VENDOR,
    .product = TEST_DFU_PRODUCT,
    .device = TEST_DFU_DEVICE,
};

static const DfuUpdateTask g_task = {
    .task_cb = &test_task_cb,
    .progress_cb = &test_progress_cb,
    .address_cb = &test_check_address_boundaries,
    .context = NULL,
};

/* --- Test cases --- */

static void test_wrapped_element_size_rejected(void) {
    const uint32_t elem_addr = 0x080BF000U; /* TEST_FLASH_FREE_END - 4096 */
    const uint32_t elem_size = 0xFFFF2000U; /* wraps: 0x080BF000 + 0xFFFF2000 = 0x080B1000 */
    const TestDfuElement elem = {
        .header_addr = elem_addr,
        .header_size = elem_size,
        .actual_payload_len = 2 * TEST_FLASH_PAGE_SIZE,
        .fill_byte = 0xAA,
    };

    size_t len = 0;
    uint8_t* img = build_dfu_image(&elem, 1, &len);
    File dfuf = {.data = img, .size = len, .pos = 0, .open = true};

    assert(dfu_file_validate_crc(&dfuf, &test_progress_cb, NULL));
    uint8_t n_targets = dfu_file_validate_headers(&dfuf, &g_params);
    assert(n_targets == 1);

    reset_recorder();
    bool ok = dfu_file_process_targets(&g_task, &dfuf, n_targets);
    assert(!ok);
    assert(g_rec.task_calls == 0);
    assert(g_rec.protected_page_calls == 0);

    free(img);
}

static void test_valid_in_range_element(void) {
    const TestDfuElement elem = {
        .header_addr = TEST_FLASH_BASE,
        .header_size = 2 * TEST_FLASH_PAGE_SIZE,
        .actual_payload_len = 2 * TEST_FLASH_PAGE_SIZE,
        .fill_byte = 0x5A,
    };

    size_t len = 0;
    uint8_t* img = build_dfu_image(&elem, 1, &len);
    File dfuf = {.data = img, .size = len, .pos = 0, .open = true};

    assert(dfu_file_validate_crc(&dfuf, &test_progress_cb, NULL));
    uint8_t n_targets = dfu_file_validate_headers(&dfuf, &g_params);
    assert(n_targets == 1);

    reset_recorder();
    bool ok = dfu_file_process_targets(&g_task, &dfuf, n_targets);
    assert(ok);
    assert(g_rec.task_calls == 2);
    assert(g_rec.protected_page_calls == 0);
    assert(
        g_rec.pages[0] == 0 && g_rec.lens[0] == TEST_FLASH_PAGE_SIZE &&
        g_rec.first_bytes[0] == 0x5A);
    assert(
        g_rec.pages[1] == 1 && g_rec.lens[1] == TEST_FLASH_PAGE_SIZE &&
        g_rec.first_bytes[1] == 0x5A);
    assert(g_rec.last_progress == 100);

    free(img);
}

static void test_element_ending_at_free_end_address(void) {
    const TestDfuElement elem = {
        .header_addr = TEST_FLASH_FREE_END - TEST_FLASH_PAGE_SIZE, /* 0x080BF000 */
        .header_size = TEST_FLASH_PAGE_SIZE, /* last byte 0x080BFFFF < 0x080C0000 */
        .actual_payload_len = TEST_FLASH_PAGE_SIZE,
        .fill_byte = 0x3C,
    };

    size_t len = 0;
    uint8_t* img = build_dfu_image(&elem, 1, &len);
    File dfuf = {.data = img, .size = len, .pos = 0, .open = true};

    assert(dfu_file_validate_crc(&dfuf, &test_progress_cb, NULL));
    uint8_t n_targets = dfu_file_validate_headers(&dfuf, &g_params);
    assert(n_targets == 1);

    reset_recorder();
    bool ok = dfu_file_process_targets(&g_task, &dfuf, n_targets);
    assert(ok);
    assert(g_rec.task_calls == 1);
    assert(g_rec.protected_page_calls == 0);
    assert(g_rec.pages[0] == TEST_FLASH_FREE_PAGES - 1);
    assert(g_rec.lens[0] == TEST_FLASH_PAGE_SIZE);
    assert(g_rec.first_bytes[0] == 0x3C);

    free(img);
}

static void test_element_crossing_free_end_skipped(void) {
    const TestDfuElement elem = {
        .header_addr = TEST_FLASH_FREE_END - TEST_FLASH_PAGE_SIZE,
        .header_size = TEST_FLASH_PAGE_SIZE + 1, /* last byte == TEST_FLASH_FREE_END */
        .actual_payload_len = TEST_FLASH_PAGE_SIZE + 1,
        .fill_byte = 0x77,
    };

    size_t len = 0;
    uint8_t* img = build_dfu_image(&elem, 1, &len);
    File dfuf = {.data = img, .size = len, .pos = 0, .open = true};

    assert(dfu_file_validate_crc(&dfuf, &test_progress_cb, NULL));
    uint8_t n_targets = dfu_file_validate_headers(&dfuf, &g_params);
    assert(n_targets == 1);

    reset_recorder();
    bool ok = dfu_file_process_targets(&g_task, &dfuf, n_targets);
    assert(ok);
    assert(g_rec.task_calls == 0);
    assert(g_rec.protected_page_calls == 0);

    free(img);
}

static void test_non_wrapping_oob_skipped_then_valid_flashed(void) {
    const TestDfuElement elems[2] = {
        {
            .header_addr = TEST_FLASH_FREE_END, /* out-of-range, non-wrapping */
            .header_size = TEST_FLASH_PAGE_SIZE,
            .actual_payload_len = TEST_FLASH_PAGE_SIZE,
            .fill_byte = 0xEE,
        },
        {
            .header_addr = TEST_FLASH_BASE + TEST_FLASH_PAGE_SIZE,
            .header_size = TEST_FLASH_PAGE_SIZE,
            .actual_payload_len = TEST_FLASH_PAGE_SIZE,
            .fill_byte = 0x42,
        },
    };

    size_t len = 0;
    uint8_t* img = build_dfu_image(elems, 2, &len);
    File dfuf = {.data = img, .size = len, .pos = 0, .open = true};

    assert(dfu_file_validate_crc(&dfuf, &test_progress_cb, NULL));
    uint8_t n_targets = dfu_file_validate_headers(&dfuf, &g_params);
    assert(n_targets == 1);

    reset_recorder();
    bool ok = dfu_file_process_targets(&g_task, &dfuf, n_targets);
    assert(ok);
    assert(g_rec.task_calls == 1);
    assert(g_rec.protected_page_calls == 0);
    assert(
        g_rec.pages[0] == 1 && g_rec.lens[0] == TEST_FLASH_PAGE_SIZE &&
        g_rec.first_bytes[0] == 0x42);

    free(img);
}

static void test_oversized_element_past_payload_rejected(void) {
    /* Non-wrapping, in-range header, but claims 16 KiB when file only has 4 KiB before DfuSuffix */
    const TestDfuElement elem = {
        .header_addr = TEST_FLASH_BASE,
        .header_size = 4 * TEST_FLASH_PAGE_SIZE,
        .actual_payload_len = TEST_FLASH_PAGE_SIZE,
        .fill_byte = 0x99,
    };

    size_t len = 0;
    uint8_t* img = build_dfu_image(&elem, 1, &len);
    File dfuf = {.data = img, .size = len, .pos = 0, .open = true};

    assert(dfu_file_validate_crc(&dfuf, &test_progress_cb, NULL));
    uint8_t n_targets = dfu_file_validate_headers(&dfuf, &g_params);
    assert(n_targets == 1);

    reset_recorder();
    bool ok = dfu_file_process_targets(&g_task, &dfuf, n_targets);
    assert(!ok);
    assert(g_rec.task_calls == 0);

    free(img);
}

static void test_zero_length_elements(void) {
    const TestDfuElement elems[3] = {
        {
            .header_addr = TEST_FLASH_BASE,
            .header_size = 0,
            .actual_payload_len = 0,
            .fill_byte = 0,
        },
        {
            .header_addr = TEST_FLASH_FREE_END,
            .header_size = 0,
            .actual_payload_len = 0,
            .fill_byte = 0,
        },
        {
            .header_addr = TEST_FLASH_BASE + 2 * TEST_FLASH_PAGE_SIZE,
            .header_size = TEST_FLASH_PAGE_SIZE,
            .actual_payload_len = TEST_FLASH_PAGE_SIZE,
            .fill_byte = 0x11,
        },
    };

    size_t len = 0;
    uint8_t* img = build_dfu_image(elems, 3, &len);
    File dfuf = {.data = img, .size = len, .pos = 0, .open = true};

    assert(dfu_file_validate_crc(&dfuf, &test_progress_cb, NULL));
    uint8_t n_targets = dfu_file_validate_headers(&dfuf, &g_params);
    assert(n_targets == 1);

    reset_recorder();
    bool ok = dfu_file_process_targets(&g_task, &dfuf, n_targets);
    assert(ok);
    assert(g_rec.task_calls == 1);
    assert(g_rec.pages[0] == 2 && g_rec.first_bytes[0] == 0x11);

    free(img);
}

static void test_unaligned_and_truncated_rejected(void) {
    const TestDfuElement elem = {
        .header_addr = TEST_FLASH_BASE + 0x100U,
        .header_size = TEST_FLASH_PAGE_SIZE,
        .actual_payload_len = TEST_FLASH_PAGE_SIZE,
        .fill_byte = 0xAB,
    };

    size_t len = 0;
    uint8_t* img = build_dfu_image(&elem, 1, &len);
    File dfuf = {.data = img, .size = len, .pos = 0, .open = true};

    uint8_t n_targets = dfu_file_validate_headers(&dfuf, &g_params);
    assert(n_targets == 1);

    reset_recorder();
    bool ok = dfu_file_process_targets(&g_task, &dfuf, n_targets);
    assert(!ok);
    assert(g_rec.task_calls == 0);
    free(img);

    /* Truncated file smaller than DfuPrefix + DfuSuffix */
    uint8_t tiny[8] = {0};
    File tiny_file = {.data = tiny, .size = sizeof(tiny), .pos = 0, .open = true};
    assert(dfu_file_validate_headers(&tiny_file, &g_params) == 0);
    assert(!dfu_file_process_targets(&g_task, &tiny_file, 1));
}

int main(void) {
    test_wrapped_element_size_rejected();
    test_valid_in_range_element();
    test_element_ending_at_free_end_address();
    test_element_crossing_free_end_skipped();
    test_non_wrapping_oob_skipped_then_valid_flashed();
    test_oversized_element_past_payload_rejected();
    test_zero_length_elements();
    test_unaligned_and_truncated_rejected();
    printf("dfu_file_bounds: all 8 tests passed\n");
    return 0;
}
