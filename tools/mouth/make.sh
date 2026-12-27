#!/bin/sh
# Makes mouth-weights.inc again from public recordings. See README.md.
#   sh make.sh DATA_FOLDER
set -e
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1/packs" "$1/heard" "$1/raw" "$1/nets"
data=$(cd "$1" && pwd)
python="${PYTHON:-$here/.venv/bin/python} -I"

$python "$here/fetch_noise.py" "$data"
$python "$here/fetch_libri.py" "$data" dev-clean test-clean dev-other test-other train-clean-100
languages="es fr it pl ru tr pt hi cs hu"
$python "$here/fetch_cv.py" "$data" $languages nl sv-SE ja
$python "$here/conditions.py" "$data" choose test nl sv-SE ja known

for pack in libri-dev-other libri-test-other libri-train-clean-100 $(printf 'cv-%s ' $languages); do
    $python "$here/vary.py" "$data" "$pack" 4
done

train() { # In parts, so that a computer that is needed for something else can be interrupted between them.
    until $python "$here/train.py" "$data" "$@" | tee /dev/stderr | grep -q '^done'; do :; done
}
train "$data/nets/first.pt" "$(cat "$here/mouth.json")"
train "$data/nets/mouth.pt" "$(cat "$here/tight.json")" "$data/nets/first.pt"

$python "$here/export.py" "$data/nets/mouth.pt" "$data/mouth-weights.inc" 0.7,0.2,0.9
echo "Copy $data/mouth-weights.inc beside mouth.cpp, build run.cpp with mouth.cpp, and measure:"
echo "  $python judge.py $data ours ./run test-plain test-child test-street test-music test-echo test-phone test-pressed test-quiet test-nl test-sv-SE test-ja"
