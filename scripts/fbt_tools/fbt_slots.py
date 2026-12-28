from SCons.Action import Action
from SCons.Builder import Builder


def generate(env):
    env.SetDefault(
        BUILD_SLOT_SCRIPT="${FBT_SCRIPT_DIR}/build_slot.py",
        SLOT_EXTRA_SYMBOLS=[],
    )

    if not env["VERBOSE"]:
        env.SetDefault(
            SLOTEXTERNCOMSTR="\tSLOTEXT\t${TARGET}",
            SLOTMETACOMSTR="\tSLOTGEN\t${TARGET}",
            SLOTLINKCOMSTR="\tSLOTELF\t${TARGET}",
            SLOTBINCOMSTR="\tSLOTBIN\t${TARGET}",
        )

    env.Append(
        BUILDERS={
            "SlotExterns": Builder(
                action=Action(
                    [
                        [
                            "${PYTHON3}",
                            "${BUILD_SLOT_SCRIPT}",
                            "externs",
                            "--archive",
                            "${SOURCE}",
                            "--nm",
                            "${NM}",
                            "--out",
                            "${TARGET}",
                        ]
                    ],
                    "${SLOTEXTERNCOMSTR}",
                ),
            ),
            "SlotMeta": Builder(
                action=Action(
                    [
                        [
                            "${PYTHON3}",
                            "${BUILD_SLOT_SCRIPT}",
                            "meta",
                            "--root",
                            "${ROOT_DIR.abspath}",
                            "--csv",
                            "${SOURCE}",
                            "--group",
                            "${SLOT_GROUP}",
                            "--slot-id",
                            "${SLOT_ID}",
                            "--extra=${','.join(SLOT_EXTRA_SYMBOLS)}",
                            "--out",
                            "${TARGET}",
                        ]
                    ],
                    "${SLOTMETACOMSTR}",
                ),
            ),
            "SlotLink": Builder(
                action=Action(
                    [
                        [
                            "${CC}",
                            "-mcpu=cortex-m4",
                            "-mfloat-abi=hard",
                            "-mfpu=fpv4-sp-d16",
                            "-mlittle-endian",
                            "-mthumb",
                            "-nostartfiles",
                            "-nodefaultlibs",
                            "-nostdlib",
                            "-specs=nano.specs",
                            "-Wl,--gc-sections",
                            "-Wl,--no-warn-rwx-segment",
                            "-Wl,-Map=${TARGET}.map",
                            "-T",
                            "${SLOT_LINKER_SCRIPT}",
                            "-Wl,--just-symbols=${SOURCES[1]}",
                            "-Wl,--defsym=__slot_origin__=${SLOT_ORIGIN}",
                            "-Wl,--defsym=__slot_length__=${SLOT_LENGTH}",
                            "-Wl,--defsym=__slot_ram_offset__=${SLOT_RAM_OFFSET}",
                            "${SLOT_WRAP_FLAGS}",
                            "-o",
                            "${TARGET}",
                            "${SOURCES[0]}",
                            "${SOURCES[2:]}",
                        ]
                    ],
                    "${SLOTLINKCOMSTR}",
                ),
            ),
            "SlotStamp": Builder(
                action=Action(
                    [
                        [
                            "${OBJCOPY}",
                            "-O",
                            "binary",
                            "-S",
                            "${SOURCES[0]}",
                            "${TARGET}.raw",
                        ],
                        [
                            "${PYTHON3}",
                            "${BUILD_SLOT_SCRIPT}",
                            "stamp",
                            "--raw",
                            "${TARGET}.raw",
                            "--fw-elf",
                            "${SOURCES[1]}",
                            "--slot-id",
                            "${SLOT_ID}",
                            "--slot-elf",
                            "${SOURCES[0]}",
                            "--out",
                            "${TARGET}",
                        ],
                    ],
                    "${SLOTBINCOMSTR}",
                ),
            ),
        }
    )


def exists(env):
    return True
