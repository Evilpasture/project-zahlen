# Engine-independent image codecs

Use `find_package(ZahlenImage CONFIG REQUIRED)`, link `Zahlen::Image`, and
include `<Image/Image.hpp>`. The library requires C++26 with `-fno-exceptions`
and `-fno-rtti`, and does not require `Zahlen::Engine` or C++26 reflection.

```cpp
#include <Image/Image.hpp>

auto image = ZHLN::Image::ReadRGBA8("source.png");
if (image) {
    auto written = ZHLN::Image::WritePNG(
        "copy.png", image->pixels, image->width, image->height);
}
```

## Functions

Decoded pixels are returned as owned `std::vector` buffers, and fallible calls
return `std::expected<T, Error>`. There is no global flip or gamma state.

- **`Inspect`** — returns source dimensions and channel count without allocating
  pixel memory.
- **`IsHDR`** — returns `true` for a recognized HDR format, `false` for a
  recognized LDR format, and an error for empty or unrecognized input. Call a
  decode function to validate the full payload.
- **`DecodeRGBA8` / `ReadRGBA8`** — decodes tightly packed, top-to-bottom RGBA8
  pixels with alpha set to `255` when absent. No vertical flip or color-profile
  conversion is applied.
- **`DecodeFloatRGBA`** — decodes tightly packed RGBA floats while preserving
  HDR values. LDR inputs use STB's default gamma-to-linear conversion. If you
  need exact sRGB values, use `DecodeRGBA8` and apply your own transfer
  function.
- **`EncodePNGToMemory` / `WritePNG`** — encodes 1 to 4 channels with an
  optional byte stride (`0` means tightly packed). Both functions validate
  dimensions, codec length limits, stride arithmetic, and span size before
  encoding. File paths are passed as `std::string_view` and converted to
  filesystem paths. Empty paths, embedded NUL bytes, and open/read/write/close
  errors return an `Error`.

Out-of-memory process allocation failures are not reported as a recoverable
`Error`.
