# HermesDisplay

![The HermesDisplay panel sitting in front of a monitor, showing its idle clock with the time, date, device name and IP address.](images/hermes-display-esp32-feature-image.jpg)

A 1.46-inch round ESP32 desk display driven entirely by an AI agent. You ask a Hermes agent for something ("what's on XDA right now", "what's the temperature in the living room") and a few seconds later the answer is a deck of full-screen cards on the panel, scrollable with the rotary knob. All it needs is Wi-Fi and a host.

The panel holds no layout logic. It stores up to ten 360x360 images in PSRAM, scrolls between them with the encoder, and reports scroll, press and hold events over a WebSocket; it has no idea whether it is showing a headline, a thermostat or a train departure board. The host does the rest. The agent writes a deck spec as JSON, and `hermesdisp.py` renders any `html` cards through headless Chromium to 360x360 PNGs, uploads them, and tells the panel to display the deck. Adding a new kind of screen means the agent writing different HTML, not reflashing the firmware.

Cards come in five types. `metric` and `text` are drawn on the device itself from JSON and need no browser or upload, while `html`, `image_url` and `image` are all rendered or fetched on the host and pushed as content-addressed blobs. The firmware is built with PlatformIO and LovyanGFX. Once booted, it advertises over mDNS at `http://hermesdisplay-XXXXXX.local` and can be reached by IP on the same LAN.

This was written [for an XDA article](https://www.xda-developers.com/connected-local-llm-esp32-display-designs-new-screen-every-question/).

## Layout

- `firmware/`: PlatformIO project for the panel — HTTP server, blob cache, deck renderer, encoder and touch input.
- `firmware/include/board_config.h`: pins, screen geometry, ports, and the deck and blob limits.
- `firmware/include/panel_jd9855.h`: the ST77961 init sequence and LovyanGFX panel definition.
- `host/hermesdisp.py`: the host tool — render, preview, push, listen, discover.
- `host/templates/card.html`: the base stylesheet wrapped around every `html` card.
- `skill/hermes-display/`: the Hermes agent skill, to drop into `~/.hermes/profiles/<name>/skills/`.
- `examples/`: deck specs to try.

## Building

Requires [PlatformIO](https://platformio.org/install). Then:

```
cd firmware
pio run -t upload
pio device monitor
```

Board settings are pinned in `platformio.ini` and match Elecrow's Arduino IDE configuration: 16 MB flash in QIO at 80 MHz, OPI PSRAM, and a LittleFS partition for the blob cache. Dependencies (`LovyanGFX 1.2.7`, `ArduinoJson 7.4.3`, `WebSockets 2.7.3`, `WiFiManager 2.0.17`, `Adafruit NeoPixel 1.15.1`) are pinned in `lib_deps` and fetched automatically. The board is programmed over UART0.

## First boot

Join the `HermesDisplay-XXXXXX` Wi-Fi access point and pick your network in the captive portal. Once connected, you'll
see an idle clock and the device's IP. Holding the button for three seconds during boot clears the stored credentials.

## Host tool

```
python3 -m venv .venv && ./.venv/bin/pip install -r host/requirements.txt
./.venv/bin/playwright install chromium

export HERMESDISPLAY_HOST=192.168.1.50 # or leave unset and rely on mDNS
./.venv/bin/python host/hermesdisp.py health
./.venv/bin/python host/hermesdisp.py push examples/xda-articles.json
```

`preview` renders a deck to PNGs without needing a panel, which is how you test a layout:

```
./.venv/bin/python host/hermesdisp.py preview examples/xda-articles.json --out /tmp/preview
```

To route button presses back into an agent:

```
./.venv/bin/python host/hermesdisp.py listen --exec 'hermes -p display chat -q "Display event: $(cat)"'
```

## The skill

Copy `skill/hermes-display/` into `~/.hermes/profiles/<profile>/skills/` and set `HERMESDISPLAY_HOME` to this repo. It teaches the agent the deck schema, the round-screen design rules, and which card type to use. `references/deck-schema.md` documents every field and the push sequence; `references/card-html-guide.md` covers writing HTML against the 272x236 safe area.

## Hardware

Built for the [Elecrow CrowPanel 1.46" HMI ESP32 Rotary Display](https://www.elecrow.com/crowpanel-1-46inch-hmi-esp32-rotary-display-360-360-ips-round-touch-knob-screen.html) ($29.99): an ESP32-S3 with 8 MB PSRAM and 16 MB flash, a 360x360 round IPS panel, CST816T capacitive touch over I2C, a rotary encoder with push, and an 8-LED NeoPixel ring.

## Protocol

| Endpoint | Purpose |
|---|---|
| `GET /health` | Identity, limits, live state, free PSRAM |
| `POST /deck` | Stage a deck; replies with the image hashes it is missing |
| `POST /blob` | Multipart upload of one PNG/JPEG, addressed by `X-Blob-Sha` |
| `POST /show` | Render the staged deck and display it |
| `POST /brightness` | `{"value": 0-100}` |
| `POST /config` | `{"name": "...", "tz": "..."}` |
| `POST /clear` | Back to the idle clock |
| `ws://panel:81` | Device to host events |

Limits are 10 cards per deck (each is a 360x360x16bpp sprite in PSRAM), 16 KB of deck JSON, 256 KB per image blob, and 64 cached blobs. `GET /health` reports the live values.

Images are content-addressed, so pushing the same deck twice uploads nothing the second time and a repeated thumbnail survives across unrelated decks. The panel hashes each upload as it streams it to flash and refuses anything whose digest does not match the header, so a truncated upload can never reach the screen.

## Licence

MIT.
