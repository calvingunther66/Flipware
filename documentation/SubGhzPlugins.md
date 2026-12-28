# Sub-GHz protocols as SD card plugins

Roadmap 2.3, issue [#47](https://github.com/calvingunther66/Flipware/issues/47).
Part 1 moved the 29 previously disabled decoders into SD plugins; Part 2 moved 43
built-in protocols out of firmware flash and added Option C (`subghz_environment_load_plugins`).

> The Sub-GHz library now runs from a flash slot, and its image there has every protocol of
> every bundle ([ModuleSlots.md](ModuleSlots.md)). They take no RAM for their code, and
> nothing is loaded from the SD card for them, so none is left out for lack of memory. In the
> app a bundle is still the unit that is chosen by modulation and that Protocol Plugins
> switches off. The `.fal` files are still built, for apps that carry their own copy of the
> library (Quac!, ESubGHz Chat, ULC Relay). A new protocol goes into its bundle and into
> `plugins/slot_registry.c`.

## Why

The Sub-GHz app already runs from the SD card, but its protocol library stays in the
firmware image: the app reaches it through the API table. Flash is nearly full (about 660
bytes free, with a floor of 512), and 29 decoders had been commented out of
`protocol_items.c` to make room: 25 weather stations, the Schrader TPMS sensor, the
POCSAG pager, X10 and Hormann BiSecur.

A plugin is a `.fal` file, an ELF the app loads into RAM with the same `PluginManager`
that the NFC app uses for its card parsers. Code in a plugin costs no firmware flash,
only SD card space and, while it is loaded, RAM.

## What stays in the firmware

- The registry types and functions (`lib/subghz/registry.c`, `receiver.c`,
  `transmitter.c`, `environment.c`), the protocol base, the block helpers
  (`lib/subghz/blocks`), and `aes_common.c` / `keeloq_common.c`. Plugins call them
  through the API table.
- `subghz_protocol_registry` keeps the 17 protocols that have symbols in
  `targets/f7/api_symbols.csv`: `keeloq`, `faac_slh`, `nice_flor_s`, `came_atomo`,
  `somfy_telis`, `somfy_keytis`, `raw`, `secplus_v2`, `secplus_v1`, `marantec`,
  `phoenix_v2`, `alutech_at_4n`, `kinggates_stylo_4k`, `bin_raw`, `beninca_arc`,
  `jarolift`, and `ditec_gol4`. Add Manually, Seed Capturer, and third-party apps link
  against those symbols directly.
- All `#define SUBGHZ_PROTOCOL_*_NAME` macros stay accessible through
  `lib/subghz/protocols/protocol_items.h` so `subghz_gen_info.c`, unit tests, and
  external apps compile unchanged.

Part 1 added `subghz_block_generic_serialize_common` (API 87.4 to 87.5). Part 2 exported
`subghz_custom_btn_set_original`, `subghz_custom_btn_set_max`,
`subghz_environment_load_plugins`, and `subghz_environment_unload_plugins` (API 88.1 to
88.2).

## What is a plugin

`applications/main/subghz/plugins/` holds 14 bundles. Each is one `.fal`, one `PLUGIN` app in
`application.fam` (`subghz_plugin_<id>`, `fal_embedded`, requires `subghz`), and one entry point
that lists its protocols:

| Bundle | Protocols | Modulation | Loaded first at |
| --- | --- | --- | --- |
| `remotes1` | Princeton, Holtek, Nice FLO, CAME, GateTX, SMC5326, Intertechno_V3, Dooya | AM | all bands |
| `remotes2` | CAME TWEE, Nero Sketch, Nero Radio, iDo 117/111, Hormann HSM, BETT, Doitrand, Power Smart, Clemsa | AM | 433, 868 |
| `remotes3` | Honeywell Sec, Honeywell, Linear, LinearDelta3, MegaCode, Cham_Code, Allstar Firefly | AM | 315 |
| `ht12x` | Holtek_HT12X | AM \| FM | all bands |
| `remotes4` | Mastercode, Legrand, Dickert_MAHS, GangQi, Marantec24, Hollarm, Hay21, Revers_RB2 | AM | 433, 868 |
| `remotes5` | Magellan, Feron, Roger, Elplast, Treadmill37, Doorbell32, KeyFinder, KeyFinder2, Nord ICE | AM | 433, 868 |
| `ws1` | inFactory-TH, ThermoPRO-TX4, Nexus-TH, GT-WT02, GT-WT03, Acurite-606TX, Acurite-609TXC, Acurite-986, Bresser-3CH | AM | all bands |
| `ws2` | LaCrosse_TX, TX141THBv2, Oregon2, Oregon3, Acurite 592TXR, Ambient_Weather | AM | all bands |
| `ws3` | Solight TE44, Auriol HG06061, Oregon-v1, TX8300, Wendox W6726, Auriol AHFL, Kedsum-TH, EMOS E601x, Acurite 5n1, Vauno-EN8822C | AM | all bands |
| `tpms` | Schrader GG4 | AM | 315, 433 |
| `x10` | X10 | AM | 315 |
| `ansonic` | Ansonic | FM | 315, 433 |
| `pager` | POCSAG | FM | all bands |
| `bisecur` | Hormann BiSecur | FM | 868 |

"315" stands for everything below 430 MHz: the North American remotes also use 300, 310, 318,
345, 390 and 418 MHz.

The plugin side is `plugins/subghz_protocol_plugin.h`: a plugin returns a
`SubGhzProtocolPlugin` (a list of `SubGhzProtocol` pointers in feed order) through the
usual `FlipperAppPluginDescriptor`.

The bundles group remotes that are heard in the same place, so that one that is of no use at
the frequency in use can stay out of memory. The table keeps the feed order decoders rely on
(`Honeywell Sec` before `Honeywell`, `Bresser-3CH` before `LaCrosse_TX`, `Solight TE44` before
`Auriol HG06061`), with everyday remotes ahead of weather stations. Nothing but the loader's
table has to know which protocol is where.

## The loader

`helpers/subghz_plugins.c` lives in the Sub-GHz app, so it costs no firmware flash.
Its table, `helpers/subghz_plugins_table.c`, has one row per bundle: id, file name,
modulation and the protocol names inside it. It is what lets the app find the bundle of
a protocol without loading all of them.

- **Registry.** The loader builds a `SubGhzProtocolRegistry` of the firmware protocols
  followed by the protocols of the loaded bundles, and the app gives that to the
  environment. Everything that already looks protocols up by name or index (receiver,
  transmitter, Add Manually through `subghz_transmitter_alloc_init`) works unchanged.
- **Built in.** When the registry of the library has a bundle's protocols itself, as in the module
  slot, "loading" the bundle only adds them to the app's registry. No file is opened and none of
  the checks on memory apply. The environment helper below then has nothing to do.
- **By modulation.** The app asks for the bundles that suit the preset in use: AM bundles
  for `AM270` and `AM650`, FM bundles for `FM238`, `FM476`, `FM12K` and custom presets
  with FM, FSK or MSK in the name. Bundles for the other modulation are unloaded.
- **By band.** There is not enough RAM for all of them next to the app, so the bundles for the
  band of the current frequency are loaded first, in table order, then the ones for other bands
  while there is room. The band is only an order: a decoder for another band is never left out
  when it fits. While hopping every band counts as the current one. A change of band reloads
  only when something had been left out.
- **When.** When receiving starts in Read, and in Decode RAW. Opening the app loads nothing, and
  Read RAW, Saved and the Frequency Analyzer unload all bundles, since they decode nothing and
  can use the memory. A change of settings waits for the next start of receiving.
- **Without encoders.** The remote bundles are built twice from the same sources (see "Receive-only
  files"). Receiving loads the small one. Sending a received signal swaps it for the full one.
- **KeeLoq keys first.** The manufacturer keys (9 KB) are read before the bundles are loaded.
  They are not read any more when less than 22 KB is free, and then a KeeLoq remote shows up
  without its manufacturer.
- **Rebuilding the receiver.** A receiver has one decoder per protocol, and those decoders
  run plugin code. So the receiver is always freed first, the plugins change, and a new
  receiver is allocated from the new registry, with the callback and filters it had. The
  history of decoded signals keeps strings and a hash of the protocol's name, not decoders or
  pointers into a plugin, so it is untouched.
- **Opening one signal.** A `.sub` file, or a received signal whose bundle is not loaded any more,
  loads that one bundle and keeps it until receiving is set up again. If memory is short, the
  bundles loaded for receiving are unloaded for it, and the next start of receiving brings them
  back.
- **RAM guard.** Two checks keep the app alive. Before a bundle is loaded the free heap
  has to cover half the file size (only the loaded sections go to RAM) plus a 28 KiB
  reserve (`SUBGHZ_PLUGINS_HEAP_RESERVE`, for the receiver's decoders, the worker and capture
  headroom; 14 KiB when it is for one signal). After the
  load, a bundle that left less than the 28 KiB reserve is unloaded again. A bundle that
  does not fit is skipped, logged (`SubGhzPlugins`), and surfaced as a non-blocking
  warning in Sub-GHz Read so the app keeps running with what is loaded. The first device
  run showed the initial guard (2x file size plus 16 KiB) was far too strict: it skipped
  four of five AM bundles with 31 KB free although ws1 costs about 9 KB.
- **Add Manually.** `subghz_add_manually.fap` allocates `SubGhzPlugins` without preloading
  by preset, and `subghz_txrx_gen_data_protocol()` calls `subghz_txrx_ensure_protocol()`
  to load only the single bundle for the selected protocol on demand (even if disabled).
- **Environment helper (Option C).** `subghz_environment_load_plugins(env)` loads `.fal`
  bundles (`subghz_plugin_*`, not the `_rx` ones) from `/ext/apps_assets/subghz/plugins` in sorted order while keeping a 12 KiB
  heap reserve, attaches the composed registry to `env`, and falls back cleanly to
  `subghz_protocol_registry` when the plugin directory is missing. `subghz_environment_unload_plugins(env)`
  (and `subghz_environment_free(env)`) unloads them again. `subghz_cli`, `js_subghz`, and
  `subghz_test` use this helper.
- **Disabling bundles and Protocol Plugins UI.** Open `Radio Settings > Protocol Plugins`
  or `Receiver Config > Protocol Plugins` to see loaded/skipped counts, free heap, and
  each bundle's modulation tag and live status (`Loaded`, `Off`, `Low RAM`, `Missing`, or
  `Idle`). Toggling a bundle writes `/ext/subghz/assets/disabled_plugins.txt` (one bundle
  id per line, or deletes the file when no bundles are disabled) and reloads active
  bundles when the radio is idle. Manual edits to `disabled_plugins.txt` (whitespace or
  newline-separated bundle ids, for example `ws2 ws3`) remain compatible. User-disabled
  bundles do not trigger the receiver skip warning, and opening a saved `.sub` file still
  loads and pins its bundle on demand.
- **Failure.** A missing or broken `.fal` is logged and skipped: the app has fewer
  protocols, not a crash. Protocols that are not found are reported the way they always
  were.

## Receive-only files

A bundle has the decoders and the encoders that sit in the same source files, and the encoders are
about a third of it. `remotes1` to `remotes5` are therefore also built as
`subghz_plugin_<id>_rx.fal`, with `SUBGHZ_PLUGIN_RX_ONLY` defined. `SUBGHZ_PLUGIN_ENCODER()`
(`plugins/subghz_plugin_encoder.h`) then points every protocol at one stand-in encoder, and the
linker drops the real ones as unused. The stand-in cannot be allocated but has a `deserialize`,
so the app still offers Send, and `subghz_txrx_tx_start()` loads the full bundle for it.

The weather, TPMS, X10 and pager bundles have next to no encoder code and are built once.

## Calls

Apps are built with `-mlong-calls`: every call loads the address of the function from memory and
jumps to it. The ELF loader can also patch plain `BL` calls, with one trampoline per firmware
function that is used, so the Sub-GHz app and its bundles are built with `-mno-long-calls`. That
takes 4 KB off the app and about 5 % off a bundle.

## Adding or moving a protocol

1. Put the sources in `plugins/<bundle>/` (a new directory for a new bundle).
2. Add the protocol to the bundle's `*_plugin.c`, in feed order. In a `remotes*` bundle write
   its encoder as `.encoder = SUBGHZ_PLUGIN_ENCODER(...)`.
3. Add its name to the bundle's row in `helpers/subghz_plugins_table.c`. For a new
   bundle, add the row, an `App()` in `application.fam` named `subghz_plugin_<id>`,
   and a path in the unit test's list.
4. Run `tests/host/subghz_plugins/run.sh`. It checks the table against the headers, the
   entry points and `application.fam`, and that no protocol is in both a plugin and
   `protocol_items.c`.
5. If the plugin needs a firmware function that is not in `api_symbols.csv`, the build
   says `Symbols not resolved using firmware's API`. Prefer a function that is already
   exported; each new one costs a table entry.

## Tests

- `tests/host/subghz_plugins`: the table, the sources and the manifest agree; which files the
  loader opens, when and in what order.
- `scripts/subghz_read_check.py` (the `subghz` emulator check): Read decodes the unit tests'
  recorded remotes in the running app.
- Unit tests (`applications/debug/unit_tests/tests/subghz/subghz_test.c`): `subghz_test_init()`
  and `subghz_plugins_decoders_test` load the `.fal` bundles via
  `subghz_environment_load_plugins()`, verify all firmware and plugin decoders/encoders
  (including the 29 Part 1 decoders and 43 Part 2 decoders), and decode the captures.

## Future

- A per-bundle RAM readout, if the full AM set turns out to be too much next to the
  app on a real device.
- Splitting `ws_generic.c` out is not possible without plugin-to-plugin linking; if the
  duplicated 3 x 1.6 KiB matters, merge the weather bundles.
