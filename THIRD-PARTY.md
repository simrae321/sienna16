# Third-party software

Sienna 16 is Copyright 2026 S. Rae and licensed under the Apache License 2.0 (see `LICENSE` and
`NOTICE`). All the code in this repository is the project's own. It builds on the work of others,
downloaded by the build, each under its own licence.

## Downloaded by the build (`managed_components/`, not in this repository)

| Component | Author | Licence |
|---|---|---|
| ESP-IDF (the framework itself), including the USB host stack | Espressif Systems | Apache 2.0 |
| `waveshare/esp32_p4_wifi6_touch_lcd_7b`: the board support package (screen, touch, I2C, the codec) | Waveshare | Apache 2.0 |
| `espressif/esp_codec_dev`, `espressif/esp_lvgl_adapter` and the other components it brings in | Espressif Systems | Apache 2.0 |
| `lvgl/lvgl` 9.5: the graphics library, including its Montserrat font | LVGL Kft | MIT (Montserrat: SIL Open Font Licence 1.1) |

The board support package also brings in some general libraries (FreeType, libpng, zlib, QOI and
others) under their own permissive licences, which the synth doesn't use directly.

Each component's own `LICENSE` file is in `managed_components/` after a build.

## Published measurements of the DX7
The FM engine (`main/fm.c`) is this project's own code. Its level, envelope, feedback and detune
curves follow the DX7's measured behaviour as published in the Music Synthesizer for Android project
by Raph Levien (Apache 2.0), which the Dexed emulator also uses, including the output-level table
below level 20.

## The effects
`main/fx.c` comes from Amber 16 (the same author). Its reverb follows J. Dattorro's published plate
design ("Effect Design, Part 1", J. Audio Eng. Soc., 1997).

## Trademarks
Yamaha and DX7 are trademarks of Yamaha Corporation. Sienna 16 is an independent project, not
connected with or endorsed by Yamaha. It reads patch banks in the DX7's published SysEx format; no
Yamaha patches are included in this repository.
