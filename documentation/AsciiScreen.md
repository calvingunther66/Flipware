# ASCII screen over the CLI

The `screen` command prints the 128x64 display on the normal USB serial CLI
(no protobuf RPC), so a script or agent can see the screen and drive menus. It
is built into the firmware (`applications/services/cli/cli_main_commands.c`),
not an SD plugin.

- `screen`: one frame, 32 lines of 128 Unicode half-block cells (`▀ ▄ █` and
  space; each cell is two vertically stacked pixels).
- `screen -s`: a frame about every 100 ms from the cursor home position; Ctrl+C stops.

To press buttons, use the existing `input` command (an SD card CLI plugin):
`input send <up|down|left|right|ok|back> <short|long>`.

With left-handed mode on, the picture is turned back upright. Screens that use a
vertical orientation print sideways, as they appear on the panel.

The frame is taken from the GUI's framebuffer callback (the hook used by the RPC
screen stream). It uses a 1 KiB buffer on the command thread's 3 KiB stack.
`scripts/emu_screen_check.py` checks it in FlipperEmu.
