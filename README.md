# amp fx

An [open-field](https://github.com/LaP0573/open-field) pack for the OP-1 Field (OS 1.7.3). The synth engine AMP as a stereo effect, for synth sounds, drum sounds and the master.

![The page of amp fx](docs/images/page.png)

*Captured in the op1emu emulator.*

## Use

Hold SHIFT and press T3, then choose AMP FX. On the mixer, the same keys put it on the master.

| Knob | Value |
|---|---|
| Blue | VOL: the level as it is around 85, up to twice as loud above |
| Ochre | COMP: the compressor, common to both sides |
| Grey | TONE: darker or brighter |
| Red | DRIVE: the distortion |

T3 on the page switches the effect off and on. LFOs can move the four values.

- The AMP engine is not touched: you can use both.
- The engine's tuner is not in the effect.
- The knobs go twice as fast as on the engine, as on most effects.
- With fx train, each wagon has its own amp.
- Without the pack, a sound saved with amp fx plays with no effect.

## Install

The pack needs open-field's base pack (`base.pack`).

1. Copy [`out/amp-fx.pack`](out/amp-fx.pack) into `packs/`, in disk mode.
2. Restart the unit.

If the unit does not start, hold `Help` at boot to disable all packs, then delete the file.

## State

**Version 1, 29 December 2026. Validated on an OP-1 Field.** In the [op1emu](https://github.com/atticusmas/op1emu) emulator with base 89:

- The unit's own AMP code and the pack, side by side on the same input: 40,644 blocks the same bit for bit, with random and extreme settings, from quiet to full scale.
- On a synth sound, a drum sound and the master, with an LFO on DRIVE, after a restart, and on an fx train wagon.
- Runs next to eq fx, 8 tracks, sidechain, master mod, out-in, tape tricks, tape operations and lfo.
- At most 33,435 cycles a block at the unit's timing (45,000 declared).

## How it works

The pack changes no place of the firmware. The AMP engine keeps what it remembers at fixed addresses, so the unit has only one. The pack goes through the same steps on memory of its own, one amp at each place.

| Step | How |
|---|---|
| Volume, drive | The engine's sums (`0x8f017b48`), written again in the pack |
| Compressor | The firmware's functions `0x8d503e14`, `0x8d50408c`, `0x8d503e36` and `0x8d503f38`, on an object of the pack's |
| Tone | The firmware's EQ `0x8d507030`, `0x8d506650` and `0x11a061e0`, on an object of the pack's |

**These are calls into the firmware from the audio thread, which open-field's guide advises against**, and so are a few of the ROM's float functions, used when DRIVE changes. They allocate nothing, wait for nothing and log nothing. The engine runs the same functions on that thread itself, except the two that make the objects, which the firmware calls at the start.

The vibrato that a tremolo LFO adds to the engine is not in the effect.

The effect stands on `cwo`, whose knobs go from 0 to 32767 as the engine's do. The page is made on the unit from its own `inputsynth.svg` and `lfo_popup.svg`; the pack carries the instructions only. The cable's swing is the firmware's own, called from the display thread.

## Build

In an open-field checkout with the open-xy toolchain, copy `examples/amp-fx/` into its `examples/`, then:

```bash
python3 -I tools/pack_build.py pictures \
    --recipe examples/amp-fx/recipe.json \
    --out examples/amp-fx/amp-fx_pictures.s
python3 -I tools/pack_build.py card \
    --recipe examples/amp-fx/recipe.json \
    --out examples/amp-fx/amp-fx_card.s
python3 -I tools/pack_build.py build3 \
    --recipe examples/amp-fx/recipe.json \
    --profile profiles/op1f-1.7.3.json \
    --out out/amp-fx.pack
```

`twin.h` is for tests: with `AMP_FX_TWIN` defined, the engine's own code plays each block next to the pack's, and the log counts the differences.

Built with open-field commit `f30430a` and open-xy commit `f10f6bd`.

No firmware binary is in this repository.

## License

MIT, see [LICENSE](LICENSE). By Reverdy-Carrasco, on top of [open-field](https://github.com/LaP0573/open-field).
