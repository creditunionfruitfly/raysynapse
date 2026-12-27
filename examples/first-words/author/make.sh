#!/bin/sh
# SPDX-License-Identifier: MIT
# Makes speaker.glb again, in about 7 minutes. Nobody needs it to build the scene.
#
#   examples/first-words/author/make.sh DOWNLOADS WORK [shapes]
#
# DOWNLOADS holds the files that ../sources.json names, in the folders it names. WORK is a folder of its own.
# "shapes" leaves the pictures of the last run as they are. BLENDER is Blender 5.1, and PYTHON a Python with numpy, scipy and Pillow.
set -e
[ $# -ge 2 ] || { echo "Usage: make.sh DOWNLOADS WORK [shapes]"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$2"
"${BLENDER:-blender}" -b --factory-startup -t 4 -P "$here/body.py" -- "$1" "$2" $3
"${PYTHON:-python3}" "$here/eyes.py" "$2" $3
"${PYTHON:-python3}" "$here/motion.py" "$1" "$2"
node "$here/pack.mjs" "$2" "$here/../speaker.glb" "$2/plain.glb"
