# Inkscreen refrigerator memo

A self-hosted memo board for the fridge, on a ZECTRIX NOTE4 e-ink screen. It shows your
iPhone reminders, the weather and local news, and talks only to your own server.

Loops through to-dos + memo, weather, and local news. The display wakes, fetches the
pages from our own Cloudflare Worker (`service/`), shows one, and sleeps.

- Upper / lower edge button: previous / next.
- Round button: on Local news, choose a story, then open it; in a story, go back. On other pages, update now.
  Hold 1 second in a story: read it aloud (any button stops). Hold 5 seconds: Wi-Fi setup.
- Below 20% the pages show "Battery low"; below 10% it updates hourly.
- One screen per 15 minutes; hourly between 23:00 and 06:00. Change in `service/wrangler.toml`.
- Town, timezone and news feed: `service/wrangler.toml`, then `wrangler deploy` in `service/`.
- Wi-Fi: if it cannot connect after power-on, it shows QR codes for setting up Wi-Fi from a phone.

## First-time setup
1. In `service/`: `wrangler kv namespace create fridge-ink-store`, put its id in `wrangler.toml`, then
   `wrangler deploy` and `wrangler secret put API_KEY` (a long random value).
2. In `firmware/`: copy `src/secrets.example.h` to `src/secrets.h`, fill it in, then run
   `tools/make_setup.sh YOUR_SETUP_PASS`.
3. Back up the whole factory flash before flashing: `esptool --port PORT read-flash 0 0x1000000 backup/factory-16MB.bin`.
   For the first flash also write `0xd000 .pio/build/note4/ota_data_initial.bin`.

Only for the black-and-white NOTE4, not the four-colour NOTE4C.

## Reading aloud (optional)
Create a Google Cloud API key restricted to the Cloud Text-to-Speech API, then in `service/`:
`wrangler secret put GOOGLE_TTS_KEY`. Choose the voice with `VOICE` in `wrangler.toml`. Only news text is sent to Google.

## Send lists to it
`POST /todos` replaces the to-do list (plain text, one per line). `POST /memo` replaces the memo.
The iPhone shortcut posts JSON (`{"text": "one\ntwo"}`) to `/todos`; lines starting with `Memo:` or `备忘：` become the memo.
All need the header `Authorization: Bearer <key>`; the key is in `.secrets/api_key`.

## Build and flash (from `firmware/`)
    pio run
    esptool --port /dev/cu.usbmodem2101 write-flash 0x20000 .pio/build/note4/firmware.bin
If the port is missing because the device sleeps: hold OK, press the recessed RESET, release OK.

## Go back to the factory firmware
    esptool --port /dev/cu.usbmodem2101 write-flash 0 backup/factory-16MB.bin
`backup/` contains the Wi-Fi password and `.secrets/` the service key. Do not share either.

Display driver: itopinion/zectrix-note4-epd-demo (MIT). Waveform header: shantanugoel/hearth (MIT).
Fonts: Atkinson Hyperlegible and Noto Sans SC (OFL 1.1). See `licenses/`.
