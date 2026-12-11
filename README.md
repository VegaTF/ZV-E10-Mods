# zv-e10

Fujifilm-style film simulation recipes for the first-generation Sony ZV-E10 (firmware 2.03), built on top of [ZV-E10-Custom-LUT](https://github.com/dino2048/ZV-E10-Custom-LUT).

Work in progress. Available now: a recipe translator that turns a Fuji X Weekly style text card into Custom-LUT look and slider values plus native camera settings. Planned: in-camera film grain, Color Chrome and FX Blue.

## Status

| Area | State |
|---|---|
| Custom-LUT base install on firmware 2.03 | Working on hardware |
| Recipe translator (`zvfuji`) | Working: text card in, settings card out |
| Film simulations | 12 looks from Custom-LUT's `fuji-complete-12` bundle; Monochrome and Sepia fall back to Acros |
| Highlight / Shadow | Shadow measured from Fujifilm JPEGs; Highlight estimated from limited data; slider response measured on the camera; H+4 exceeds the slider |
| Color | Camera response measured; Fujifilm per-step size is an approximation |
| White balance and shift, DR, noise reduction | Native camera settings; Sony shift step measured on the camera, Fuji shift step approximate |
| Film grain | Grain core and the four Fujifilm modes working on the PC; translator writes the grain record; camera hook pending |
| Color Chrome / FX Blue | Planned |
| Clarity | Not planned |
| On-camera validation | Tone, saturation and white-balance shift responses measured |

## Requirements

- Sony ZV-E10 (first generation) on firmware 2.03 with ZV-E10-Custom-LUT installed
- Python 3.10+
- [zv-e10-toolkit](https://github.com/dino2048/zv-e10-toolkit) for the USB service session

Modifying camera firmware can damage the camera and void its warranty. Make a verified eMMC backup with zv-e10-toolkit before any change.

This repository contains no Sony firmware. Files extracted from the camera or from Sony updaters stay local.

## Usage

```sh
python -m venv .venv
.venv/Scripts/python -m pip install -r calibration/requirements.txt   # only for calibration tools
.venv/Scripts/python -m zvfuji recipe.txt        # or pipe the recipe through standard input
.venv/Scripts/python -m zvfuji recipe.txt --grain-config zvgrain.cfg   # also write the grain record
```

The grain record is one ASCII line, `zvgrain 1 mode N`, where `1` is the format version and `N` the grain mode: 0 Off, 1 Weak Small, 2 Weak Large, 3 Strong Small, 4 Strong Large. An absent or malformed record means Off.

The translator itself uses only the standard library. It expects the `fuji-complete-12` bundle from ZV-E10-Custom-LUT on the camera.

### Grain core

Needs [LLVM](https://releases.llvm.org/) clang (built and tested with 23.1.5); outputs go to `grain/build/` (ignored).

```sh
python grain/build.py test   # host build + tests; real-photo tests use local camera JPEGs when present
python grain/build.py test -fsanitize=address,undefined -fno-sanitize-recover=undefined
python grain/build.py arm    # Thumb-2 PIC object for the camera (Cortex-A5, VFPv3-D16, no NEON)
```

The ARM build fails if the object needs any external symbol (libc or compiler helpers such as integer division), so the core stays self-contained.

## Accuracy

Highlight, Shadow and Color have no published Fujifilm data. `calibration/fit_fuji_steps.py` fits them from Fujifilm in-camera JPEGs embedded in RAF files (`calibration/data/fuji_tone_samples.json`) against an exact model of the Custom-LUT sliders, and writes `zvfuji/data/fuji_steps.json`. Shadow is measured; Highlight is estimated from limited data; Color, white-balance shift, DR and noise reduction use documented approximations. The card lists effects the camera cannot render yet and any value clamped to a control's range.

## Structure

- `zvfuji/`: recipe parser, translation, grain record and command line
- `grain/`: portable C grain core for camera JPEGs (`python grain/build.py test`), with the vendored MIT FilmPost codec
- `calibration/`: Custom-LUT slider model and the Fuji step fit
- `tests/`: translator tests (`python -m unittest discover -s tests`); calibration tests run from `calibration/`

## License

[GPL-3.0](LICENSE). Not affiliated with Sony or Fujifilm.
