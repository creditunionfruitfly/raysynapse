# The numbers of the mouth

These scripts make [`mouth-weights.inc`](../../engine/sound/mouth-weights.inc), the table that [`mouth.cpp`](../../engine/sound/mouth.cpp) reads the shape of a mouth with. [How it works](../../docs/engineering/how-it-works.md#speech) and [how good it is](../../docs/progress.md#characters-that-look-speak-and-swing) are in the engineering record. They fetch open
recordings, change them the way games change a voice, train a small network and write its numbers. Nobody needs them to
use or build the library.

## Sources

| What | Use | Licence |
| --- | --- | --- |
| [LibriSpeech](https://www.openslr.org/12): dev-other, test-other, a part of train-clean-100. dev-clean to choose, test-clean to measure | English voices | CC BY 4.0 |
| [LibriSpeech Alignments](https://zenodo.org/records/2619474) | When each sound of a language is said | CC BY 4.0 |
| Common Voice 17, one part of the test clips of 13 languages, from the copy [fixie-ai/common_voice_17_0](https://huggingface.co/datasets/fixie-ai/common_voice_17_0) | Voices in other languages. nl, sv-SE and ja are only measured | CC0 1.0 |
| [VoxCommunis](https://huggingface.co/datasets/pacscilab/VoxCommunis) | When each sound is said there | CC0 1.0 |
| [DEMAND](https://zenodo.org/records/1227121), the first channel of 15 places | Noise behind the voices. Three places are only for tests | CC BY 4.0 |

`sources.json` pins every file by revision and SHA-256. The scripts stop at another file. Echo, music, hiss and everything
else are made by the scripts. No text of what is said goes in, only the times of the sounds.

## Run

Python 3.12 and about 5 GB of disk. On a laptop with 4 threads the copies take about an hour and the training another
hour, more when the computer does other work. The downloads come on top.

```sh
uv venv --python 3.12 .venv && uv pip install --python .venv -r requirements.txt
sh make.sh DATA_FOLDER     # A new, empty folder, apart from these scripts.
```

`make.sh` runs these in turn and says what each one makes:

1. `fetch_libri.py`, `fetch_cv.py`, `fetch_noise.py`: downloads, checks, keeps what is needed in `packs/`.
2. `conditions.py`: the test sets.
3. `vary.py`: changed copies of the training voices, as the network hears them, in `heard/`.
4. `train.py` with `mouth.json`, and again from there with `tight.json`, where a third of the clips starts right with the
   first word, as files in games do.
5. `export.py`: the table. Its last argument is a small push towards closed lips and towards rest, because a player
   sees first when lips stay open on a p or a mouth moves in a pause. `lean.py` shows what other pushes do, on the speakers kept to choose with.
6. `judge.py`: how good it is, with the program that `run.cpp` makes out of `mouth.cpp`. `tight.py`: the first word.

```sh
c++ -std=c++23 -O2 -I. tools/mouth/run.cpp engine/sound/mouth.cpp -o run     # In the folder of the repository.
```

The table in the library was made with these scripts one after the other by hand. `make.sh` as a whole has not been run.
The plan in `mouth.json` was 12000 steps for the first 2787 and 9500 from then on.

The others are parts of these: `shapes.py` says which shape the mouth has for a phoneme, `listen.py` what the network
hears, `net.py` the network, `measure.py` what counts as good. `mouth.cpp` does the same as `listen.py` and `net.py`.

Training adds numbers in an order that depends on the machine, so a new table is as good as the old one and not the same.
Run `engine-mouth-tests` after a change. It holds some shapes of the table in `mouth-expected.inc`: write them again with
`engine-mouth-tests write > engine/sound/mouth-expected.inc`.

## Credit

These are in [NOTICES.md](../../NOTICES.md#speech):

- LibriSpeech: Vassil Panayotov, Guoguo Chen, Daniel Povey, Sanjeev Khudanpur. https://www.openslr.org/12, CC BY 4.0.
- LibriSpeech Alignments: Loren Lugosch. https://zenodo.org/records/2619474, CC BY 4.0.
- DEMAND: Joachim Thiemann, Nobutaka Ito, Emmanuel Vincent. https://zenodo.org/records/1227121, CC BY 4.0.
- Mozilla Common Voice and the VoxCommunis Corpus (Ahn, Chodroff), CC0 1.0: no credit needed, and thanks all the same.

The table was made from these recordings by training. No recording is in it.
