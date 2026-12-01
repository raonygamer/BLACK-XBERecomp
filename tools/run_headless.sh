#!/usr/bin/env bash
# Isolated Proton/Cage run. Stop with Ctrl-C; all logs and captures stay in RUN_DIR.
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
run=${RUN_DIR:-"$root/out/test-headless"}
proton=${PROTON:-"$HOME/.local/share/Steam/steamapps/common/Proton - Experimental/proton"}
cage=${CAGE:-"$root/.local/cage-root/usr/bin/cage"}
randr=${WLR_RANDR:-"$root/.local/cage-root/usr/bin/wlr-randr"}
[[ -x "$cage" && -x "$randr" && -x "$proton" ]] || { echo 'Set CAGE, WLR_RANDR and PROTON to installed tools.' >&2; exit 1; }
mkdir -p "$run"
exec 9>"$run/run.lock"
flock -n 9 || { echo 'This test directory already has a run.' >&2; exit 1; }
export BLACK_TEST_LEVEL=${BLACK_TEST_LEVEL:-3} BLACK_TEST_MISSION=1
export STEAM_COMPAT_DATA_PATH="$run/proton-prefix"
mkdir -p "$STEAM_COMPAT_DATA_PATH"
export STEAM_COMPAT_CLIENT_INSTALL_PATH=${STEAM_COMPAT_CLIENT_INSTALL_PATH:-"$HOME/.local/share/Steam"}
export SteamAppId=1 SteamGameId=1
# Route this test's audio into a private null sink; keep Wine's audio devices valid.
export WINEDLLOVERRIDES='d3dcompiler_47=b'
export PULSE_SINK=black-headless-test
if ! pactl list short sinks | grep -q "$PULSE_SINK"; then
    pactl load-module module-null-sink sink_name="$PULSE_SINK" >/dev/null
fi
export MANGOHUD=0
export XBE_CAPTURE_DIR="$run/captures"
export WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=gles2
export LD_LIBRARY_PATH="$root/.local/cage-root/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export BLACK_HEADLESS_PROTON="$proton" BLACK_HEADLESS_RANDR="$randr"
export BLACK_HEADLESS_WIDTH=${TEST_WIDTH:-640} BLACK_HEADLESS_HEIGHT=${TEST_HEIGHT:-360}
export BLACK_HEADLESS_RUN="$run"
python3 - "$root" "$run" "${TEST_BUILD_DIR:-$root/out/build/linux-release}" <<'PY'
import json, os, pathlib, shutil, sys
root, run, build = map(pathlib.Path, sys.argv[1:])
for name in ('BLACK.exe', 'Black.dll'):
    shutil.copy2(build / name, run / name)
# This harness exercises the graphics and development features in a private run directory.
packages = run / 'mods'
packages.mkdir(exist_ok=True)
enabled = []
for name in ('blackout-graphics', 'blackout-development'):
    source = build / 'mods' / name
    if (source / 'mod.dll').is_file():
        shutil.copytree(source, packages / name, dirs_exist_ok=True)
        enabled.append(json.loads((source / 'mod.json').read_text())['uuid'])
(packages / 'enabled.txt').write_text(''.join(uuid + '\n' for uuid in enabled))
if not (run / 'assets').exists():
    (run / 'assets').symlink_to(root / 'assets', target_is_directory=True)
config = {}
config.update(width=int(os.environ['BLACK_HEADLESS_WIDTH']), height=int(os.environ['BLACK_HEADLESS_HEIGHT']),
              fps_cap=15, vsync=False, hdr_output=False, display_mode='windowed', pause_on_focus_loss=False)
# Preserve the source settings and controls; only this isolated copy changes.
lines=[]
for key,value in config.items():
    if isinstance(value,dict): continue
    lines.append(f'{key} = ' + (str(value).lower() if isinstance(value,bool) else repr(value)))
for key,value in config.items():
    if isinstance(value,dict):
        lines += ['',f'[{key}]'] + [f'{k!r} = {v!r}' for k,v in value.items()]
(run/'black.toml').write_text('\n'.join(lines)+'\n')
PY
cd "$run"
# Cage creates its own Wayland socket and Xwayland server. Never use the desktop display.
unset DISPLAY WAYLAND_DISPLAY
exec "$cage" -- bash -c '
    set -e
    "$BLACK_HEADLESS_RANDR" --output HEADLESS-1 --custom-mode "${BLACK_HEADLESS_WIDTH}x${BLACK_HEADLESS_HEIGHT}@15Hz"
    printf "DISPLAY=%s\nWAYLAND_DISPLAY=%s\n" "$DISPLAY" "$WAYLAND_DISPLAY" > "$BLACK_HEADLESS_RUN/display.env"
    exec "$BLACK_HEADLESS_PROTON" run "$BLACK_HEADLESS_RUN/BLACK.exe"
'
