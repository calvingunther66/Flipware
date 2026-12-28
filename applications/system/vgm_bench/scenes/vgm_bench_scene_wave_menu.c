#include "../vgm_bench_i.h"
#include "../helpers/bench_vcd.h"

#include <datetime/datetime.h>
#include <furi_hal_rtc.h>
#include <storage/storage.h>

typedef enum {
    WaveMenuDecode,
    WaveMenuNotes,
    WaveMenuNoDecoder,
    WaveMenuAll,
    WaveMenuTrigger,
    WaveMenuSave,
} WaveMenu;

void vgm_bench_scene_wave_menu_on_enter(void* context) {
    VgmBench* app = context;
    Submenu* submenu = app->submenu;
    char header[40], time[24];
    bench_format_time(time, sizeof(time), app->capture.samples, app->capture.rate);
    snprintf(header, sizeof(header), "%s%s", time, app->capture_cut ? " (memory full)" : "");
    submenu_set_header(submenu, header);
    submenu_add_item(submenu, "Decode...", WaveMenuDecode, vgm_bench_submenu_chosen, app);
    if(app->decoded.decoder) {
        submenu_add_item(submenu, "What It Found", WaveMenuNotes, vgm_bench_submenu_chosen, app);
        submenu_add_item(
            submenu, "Remove Decoder", WaveMenuNoDecoder, vgm_bench_submenu_chosen, app);
    }
    submenu_add_item(submenu, "Show All", WaveMenuAll, vgm_bench_submenu_chosen, app);
    submenu_add_item(submenu, "Go to Trigger", WaveMenuTrigger, vgm_bench_submenu_chosen, app);
    submenu_add_item(submenu, "Save as VCD", WaveMenuSave, vgm_bench_submenu_chosen, app);
    submenu_set_selected_item(
        submenu, scene_manager_get_scene_state(app->scene_manager, VgmBenchSceneWaveMenu));
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewSubmenu);
}

static bool write_text(void* context, const char* text, size_t size) {
    return storage_file_write(context, text, size) == size;
}

static void save(VgmBench* app) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    DateTime now;
    furi_hal_rtc_get_datetime(&now);
    char name[40];
    snprintf(
        name,
        sizeof(name),
        "bench_%04u%02u%02u_%02u%02u%02u.vcd",
        now.year,
        now.month,
        now.day,
        now.hour,
        now.minute,
        now.second);
    FuriString* path = furi_string_alloc_printf("%s/%s", APP_DATA_PATH("captures"), name);
    storage_simply_mkdir(storage, APP_DATA_PATH("captures"));
    bool ok = storage_file_open(file, furi_string_get_cstr(path), FSAM_WRITE, FSOM_CREATE_ALWAYS);
    if(ok) ok = bench_vcd_write(&app->capture, bench_pin_names, write_text, file);
    storage_file_close(file);
    if(!ok) storage_simply_remove(storage, furi_string_get_cstr(path));
    storage_file_free(file);
    furi_string_free(path);
    furi_record_close(RECORD_STORAGE);

    char text[96];
    snprintf(text, sizeof(text), "%s\nin apps_data/vgm_bench/\ncaptures", name);
    vgm_bench_show(
        app, ok ? "Saved" : "Not saved", ok ? text : "Is the SD card there,\nand not full?");
}

bool vgm_bench_scene_wave_menu_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    scene_manager_set_scene_state(app->scene_manager, VgmBenchSceneWaveMenu, event.event);
    switch(event.event) {
    case WaveMenuDecode:
        scene_manager_next_scene(app->scene_manager, VgmBenchSceneDecodeSelect);
        return true;
    case WaveMenuNotes:
        note_list_set(
            app->note_list, &app->capture, &app->decoded, wave_view_get_cursor(app->wave_view));
        scene_manager_next_scene(app->scene_manager, VgmBenchSceneDecodeList);
        return true;
    case WaveMenuSave:
        save(app);
        return true;
    case WaveMenuNoDecoder:
        note_list_set(app->note_list, NULL, NULL, 0);
        bench_decoded_clear(&app->decoded);
        break;
    case WaveMenuAll:
        wave_view_go_to(app->wave_view, app->capture.samples / 2, app->capture.samples);
        break;
    case WaveMenuTrigger:
        wave_view_go_to(app->wave_view, app->capture.trigger, 0);
        break;
    default:
        break;
    }
    scene_manager_previous_scene(app->scene_manager);
    return true;
}

void vgm_bench_scene_wave_menu_on_exit(void* context) {
    VgmBench* app = context;
    submenu_reset(app->submenu);
}
