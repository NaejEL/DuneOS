# Notices for sdk/led

## FastLED (MIT)

Parts of this directory are reimplementations of ideas and constants from FastLED,
<https://github.com/FastLED/FastLED>:

- the `lib8tion` function family (`scale8`, `scale8_video`, `qadd8`, `qsub8`, `lerp`,
  the easing and wave helpers, `beat`/`beatsin`, the rainbow HSV mapping), rewritten
  with different rounding where `docs/dev/sdk/led.md` says so;
- the built-in palettes `rainbow`, `party`, `ocean`, `forest`, `cloud`, `lava` and
  `heat` (colour stops of FastLED's predefined palettes);
- the current model of the power limiter (16, 11 and 15 mA per full red, green and
  blue channel, 1 mA per idle LED), used by `lib/ledstrip`;
- the Fire2012 heat-diffusion scheme behind the `fire` effect.

FastLED is distributed under the MIT licence:

```
The MIT License (MIT)

Copyright (c) 2013 FastLED

Permission is hereby granted, free of charge, to any person obtaining a copy of this
software and associated documentation files (the "Software"), to deal in the Software
without restriction, including without limitation the rights to use, copy, modify,
merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to the following
conditions:

The above copyright notice and this permission notice shall be included in all copies
or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## Original work

The `dune` and `aurora` palettes, the OKLab/OKLCh fixed-point pipeline, the temporal
dither, the hash-based noise and every effect other than `fire` were written for
DuneOS from their behaviour descriptions.

## Not used

No code, tables or data of WLED, and no palette from cpt-city, are included. The
effects are described by what they show, not copied from another effect library.
