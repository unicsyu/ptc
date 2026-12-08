#!/bin/sh
# Starts the Blender stage preview: viz/blender/run.sh [--render out.png [--samples N] [--wait S]]
# Blender: $BLENDER, else ~/opt/blender-*/blender (newest), else blender on the PATH.
here=$(dirname "$0")
b=${BLENDER:-$(ls -d "$HOME"/opt/blender-*/blender 2>/dev/null | sort -V | tail -1)}
[ -n "$b" ] || b=blender
case " $* " in
*" --render "*) exec "$b" -b --factory-startup --python "$here/ptc_live.py" -- "$@" ;;
esac
# Blender skips its splash screen when it opens a file: start from an empty one.
# Your own preferences load (no --factory-startup), so Blender's one-time
# first-run screen shows only until you pick or import preferences.
blend=${XDG_CACHE_HOME:-$HOME/.cache}/ptc/start.blend
if [ ! -f "$blend" ]; then
    mkdir -p "$(dirname "$blend")"
    "$b" -b --factory-startup --python-expr "import bpy; bpy.ops.wm.save_as_mainfile(filepath='$blend')" >/dev/null 2>&1
fi
exec "$b" "$blend" --python "$here/ptc_live.py" -- "$@"
