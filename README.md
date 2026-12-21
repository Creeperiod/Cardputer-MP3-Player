# Cardputer ADV MP3 Player

An MP3 player firmware for the **M5Stack Cardputer ADV** (ESP32-S3), written in C on ESP-IDF 5.5 with LVGL. It plays `.mp3` files from the microSD card on the built-in speaker or the 3.5 mm jack, and installs through **M5Launcher** alongside your other firmwares.

> [!CAUTION]
> **This project is vibecoded.** Every line of it was written by an AI coding assistant (Claude Code) from plain-language requests. Nobody has reviewed the code line by line. It was only tested on a single Cardputer ADV with one music library.
>
> * Expect bugs and rough edges, and don't treat the code as an example of good embedded practice.
> * Flashing any firmware can leave your device in a state you need to recover from. **Back up your flash first** (see below) and use it at your own risk.
> * Issues are welcome, but there's no guarantee of fixes or support.

<p align="center">
  <img src="docs/screenshots/hero.png" alt="Browser and now-playing screens" width="820">
</p>

*Screenshots are taken from the device's own framebuffer over USB serial, then upscaled 3× with no smoothing.*

## Features

* **Folder browser** shows 4 tracks per screen: the title, with the artist(s) underneath. Names come from the ID3 tags, or else from file names like `Artist, Collab - Title.mp3`. Tags load in the background, so scrolling never waits on the SD card.
* **Now-playing screen** with a 64×64 album-art thumbnail (embedded art or `cover.jpg`/`folder.jpg`), bitrate, sample rate, time and a progress bar.
* **6-band equalizer** in software, with presets and automatic headroom so boosts don't clip.
* **Resume:** reopens the last folder, track and position after a restart.
* **Shuffle, repeat** (all / one / off), seek, volume and type-a-letter-to-jump in the browser.
* **Battery level**, plus screen-off (manual, or automatic during playback). G0 still plays and pauses with the screen off.
* **Launcher-friendly:** an app-only image under 640 KB that never touches the bootloader or the partition table.

| | | |
|:-:|:-:|:-:|
| <img src="docs/screenshots/browser.png" width="270"><br>Browser | <img src="docs/screenshots/player.png" width="270"><br>Now playing | <img src="docs/screenshots/folders.png" width="270"><br>Folders |
| <img src="docs/screenshots/eq.png" width="270"><br>6-band EQ | <img src="docs/screenshots/help.png" width="270"><br>Key help | |

## Install

### With M5Launcher (recommended)

1. Download `CardputerMP3_vX.Y.Z.bin` from [Releases](../../releases) and copy it to the SD card.
2. On Launcher's start screen press a key, then go to **SD** → select the file → **Install**.
3. Put your music on the same card: FAT32, `.mp3` files in any folders.
4. To get back to Launcher, press `Fn`+`q`, then Enter.

### Build it yourself

Requires ESP-IDF **v5.5**.

```sh
idf.py set-target esp32s3
idf.py build
idf.py -p <PORT> flash monitor      # flashes as a standalone firmware (replaces Launcher!)
```

The first build downloads LVGL, esp_lvgl_port and the Helix MP3 decoder from the Espressif Component Registry. To use it with Launcher, take `build/cardputer_mp3_player.bin` and install it as above instead of running `flash`.

### Back up your flash first

```sh
esptool --port <PORT> read-flash 0 ALL cardputer_backup.bin
```

Restore it with `esptool --port <PORT> write-flash 0 cardputer_backup.bin`.

## Keys

| Key | Action |
|---|---|
| `;` / `.` | Up / down in the browser |
| `Enter` | Open a folder or play a track |
| `,` / `Backspace` | Parent folder (in the player: `,` seeks back 10 s, `/` seeks forward) |
| `Tab` | Switch between the browser and the player |
| `Space` / **G0** | Play / pause (G0 works with the screen off) |
| `n` / `p` | Next / previous track |
| `-` / `=` | Volume down / up |
| `s` / `r` | Shuffle / repeat (all → one → off) |
| `x` | Stop |
| `e` | Equalizer: `,` `/` pick a band, `;` `.` ±1 dB, Space toggles it, `p` next preset |
| `b` | Screen off |
| `h` | Help |
| `q` | Exit to Launcher |
| letters / digits | In the browser: jump to the next entry starting with that character. Use **Fn+letter** for the commands above. |

## Audio output

Sound plays on the built-in speaker, or on the 3.5 mm jack when headphones are plugged in. The jack switches the speaker amplifier off in hardware. There's no Bluetooth audio, because the stock Cardputer ADV has no support for wireless headphones.

## Equalizer

There are 6 bands: a 60 Hz low shelf, peaking filters at 150 Hz, 400 Hz, 1 kHz and 2.4 kHz, and a 15 kHz high shelf. They run as float biquads on the S3's FPU, with automatic pre-gain so boosts don't clip. Presets: Flat, Mine (+3, +4, −11.5, 0, −2, +4 dB), Bass, Treble and Vocal. Editing any band switches to "Custom". All settings persist in NVS (namespace `cpmp3`).

## Known limitations

* MP3 only. Non-Latin text (e.g. Cyrillic) shows as boxes, because the bundled Montserrat font has no such glyphs.
* Album art must be baseline JPEG. PNG, progressive JPEG and unsynchronised ID3 tags fall back to a placeholder.
* No PSRAM is used, and folders are limited to 512 entries.
* Only one hardware unit was used for testing.

## Serial control (for testing)

Over the USB serial console (the client must assert DTR), characters act as key presses, and uppercase letters act as Fn+letter. Extra commands:

| Command | What it does |
|---|---|
| `!` | Status line |
| `@` | Print the visible browser rows |
| `$` | Screenshot (see `tools/screenshot.py`) |
| `#` | Dump the album-art thumbnail |
| `?` | Free heap |
| `^` | Press G0 |

## Hardware notes

| Part | Details |
|---|---|
| Codec | ES8311 (I2C 0x18). I2S BCLK 41, WS 43, DOUT 42; MCLK is derived from BCLK. |
| Keyboard | TCA8418 (I2C 0x34, SDA 8, SCL 9) |
| Display | ST7789 240×135 (SPI, gap 40/53) |
| microSD | SPI3 (CS 12) |
| Battery | ADC on GPIO10 |

The full pin map is in `main/board.h`.

## Code layout

| File | Purpose |
|---|---|
| `main/board.h` | Pin map |
| `main/es8311.c`, `main/audio_out.c` | Codec setup, I2S output, volume |
| `main/keyboard.c` | TCA8418 keyboard and the G0 button |
| `main/display.c` | ST7789 and LVGL port |
| `main/sdcard.c` | microSD mount |
| `main/player.c` | Helix MP3 decoder task, playlist, seek, art loading |
| `main/art.c` | ID3 APIC parsing and ROM TJpgDec thumbnails |
| `main/meta.c` | ID3 title and artist reader |
| `main/eq.c` | 6-band biquad EQ |
| `main/settings.c`, `main/battery.c` | NVS persistence, battery ADC |
| `main/ui.c` | Browser, player, overlays and key handling |
| `tools/screenshot.py` | Captures screenshots over serial |

## Third-party components

[LVGL](https://github.com/lvgl/lvgl) (MIT), [esp_lvgl_port](https://components.espressif.com/components/espressif/esp_lvgl_port) (Apache-2.0) and [esp-libhelix-mp3](https://components.espressif.com/components/chmorgan/esp-libhelix-mp3) (the Helix MP3 decoder, RPSL/RCSL). They're fetched at build time and not vendored in this repo.

## License

This project is released under the [MIT License](LICENSE). The third-party components above keep their own licenses.
