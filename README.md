# TCGLense card display firmware (Xteink e-readers)

Firmware that turns an **Xteink X4 Pro, X4, X4 Classic or X3** e-reader into a
card display for [TCGLense](https://github.com/PNRxA/tcglense), the
self-hostable trading-card app. Pair it with your account, send a card from the
web app, and the card's picture appears on the e-paper and stays there. E-paper
keeps its image without power, so the device sleeps nearly all the time.

> [!WARNING]
> **This firmware has never run on real hardware.** It compiles for every model
> below, its logic is covered by host-side tests, and a simulator built from the
> same logic has been run end to end against a real TCGLense server. Everything that touches the hardware is
> unverified: see [Untested on real hardware](#untested-on-real-hardware).

> [!CAUTION]
> **Flashing the wrong thing onto a USB-locked unit can brick it for good.**
> Read [Flashing safety](#flashing-safety) before connecting anything.

![The status screens, rendered by the simulator](docs/screens.png)

## Models

| Model | Build env | Chip | Panel (native scan) | Status |
|---|---|---|---|---|
| **X4 Pro** | `x4pro` | ESP32-S3, 8 MB PSRAM | 800 × 480 | builds; never run. The main target |
| X4 | `x4` | ESP32-C3, no PSRAM | 800 × 480 | builds; never run |
| X3 | `x3` | ESP32-C3, no PSRAM | 792 × 528 | builds; never run |
| X4 Classic | `x4classic` | ESP32-S3, 8 MB PSRAM | 800 × 480 | builds; never run |

`x4pro-gray` is the X4 Pro with four grey levels (`bits=2`): experimental.
All have 16 MB flash. You also need 2.4 GHz Wi-Fi and a TCGLense server with
`CARD_DISPLAYS_ENABLED=true`.

## Flashing safety

**Some units are USB-locked.** [CrossPoint's README](https://github.com/crosspoint-reader/crosspoint-reader#usb-locked-devices-xteink-unlocker)
(read December 2026) says some Xteink units bought from third-party stores such
as AliExpress ship with USB flashing locked from the factory, while units bought
directly from xteink.com are not locked. About its unlock tool it says that only
CrossPoint and CrossInk are supported, and that flashing any other firmware on a
USB-locked device "may **permanently brick the device** or leave it **permanently
stuck on that firmware with no recovery path**": the only way back is an
over-the-air update, and firmware without one is a dead end.

**This firmware has no over-the-air update. On a locked unit it is that dead
end. Never flash it onto a locked unit, by any route** (USB, SD card or an
unlock tool).

Buying direct is not a guarantee either:
[at least one buyer's guide](https://pocketink.io/blog/xteink-locked-or-unlocked-buying-guide)
mentions reports of a directly bought X3 that behaved like a locked one. So test
the unit, in this order, and stop at the first step that fails:

1. **Back up the stock firmware.** Wake the device, connect it, then (all
   models have 16 MB of flash):

   ```sh
   pip install esptool
   # X4 Pro, X4 Classic: --chip esp32s3      X4, X3: --chip esp32c3
   esptool.py --chip esp32s3 --port /dev/ttyACM0 flash_id
   esptool.py --chip esp32s3 --port /dev/ttyACM0 --baud 921600 read_flash 0x0 0x1000000 stock-backup.bin
   espefuse.py --chip esp32s3 --port /dev/ttyACM0 summary > efuses.txt     # read-only
   ```

   Keep the file somewhere safe; read it twice and compare the checksums. It
   contains your Wi-Fi password. **No serial port, or the read is refused: treat
   the unit as locked and stop.** Also stop if `efuses.txt` shows secure boot
   (`SECURE_BOOT_EN`) or flash encryption (`SPI_BOOT_CRYPT_CNT`) turned on: an
   unsigned or unencrypted image would not start.
2. **Prove the path with unmodified CrossPoint.** Flash the official release for
   your exact model as its README describes, and check that it boots, shows a
   picture and reacts to the buttons. It supports all four models. Then restore
   your backup once, so you know that works too.
3. **Only then flash this firmware.**

**Restoring the backup** (wake the device first: asleep, it has no USB port):

```sh
esptool.py --chip esp32s3 --port /dev/ttyACM0 --baud 921600 write_flash \
  --flash_mode keep --flash_freq keep --flash_size keep 0x0 stock-backup.bin
```

**The X4 Pro has no USB-C socket.** It charges through magnetic pogo pins with
an adapter. CrossPoint gives a USB `esptool` command for it, and the SDK's
hardware notes give the native USB pins (GPIO19/20) and a USB mass-storage mode,
so the pogo connection can carry data - but we found no primary source for
*which* cable or adapter does. Some are charge-only. If no serial port appears,
suspect the cable first, then a lock.

**Supply risk.** Reports in 2026 say Xteink started blocking custom firmware on
some units; what future batches allow is not settled. The device protocol isn't
tied to Xteink: another e-paper board, for example Waveshare's ESP32-S3 3.97"
800 × 480 (which the SDK used here also supports), could implement it.

## Build and flash

```sh
git clone https://github.com/PNRxA/tcglense-card-display-firmware
cd tcglense-card-display-firmware
git submodule update --init          # not --recursive (THIRD_PARTY_NOTICES.md)
pip install platformio==6.2.0
pio run -e x4pro                     # or x4, x3, x4classic
pio run -e x4pro -t upload           # after the three steps above; press a button first
pio device monitor                   # the log, 115200 baud
```

A cold build downloads several GB of toolchains. `-t merged` also writes
`firmware-merged.bin`, one image for offset `0x0` (it erases the saved Wi-Fi and
pairing; `-t upload` keeps them). **Flash the build for your exact model.** The
C3 builds look for the X3's own chips to tell an X3 from an X4. On the wrong one
they never touch the panel: they say so in the log for a minute and go back to
sleep, on every wake, until you flash the right build. (Only if the probe
contradicts itself do they carry on.) Nothing tells an X4 Pro from an X4 Classic.

A sleeping device has no USB port. Press the power button and flash while it is
awake (about two minutes).

### Flashing a release instead

A [release](https://github.com/PNRxA/tcglense-card-display-firmware/releases)
holds the same images ready-built. **They are as untested as the rest: the
[Flashing safety](#flashing-safety) steps come first, and a locked unit never gets
one.** Per model (`x4pro`, `x4`, `x3`, `x4classic`),
`tcglense-card-display-<version>-<model>-…`:

| File | Offset | |
|---|---|---|
| `…-full.bin` | `0x0` | everything below in one image; for the first time |
| `…-app.bin` | `0x10000` | the firmware alone: updates this firmware and keeps the Wi-Fi and pairing |
| `…-bootloader.bin`, `…-partitions.bin`, `…-boot_app0.bin` | `0x0`, `0x8000`, `0xe000` | the other parts, separately |

Also there: `README-FIRST.txt` (the warning), `…-LICENSES.txt` and `SHA256SUMS`.
Download the files you want and `SHA256SUMS`, then:

```sh
sha256sum --ignore-missing -c SHA256SUMS
# X4 Pro, X4 Classic: --chip esp32s3      X4, X3: --chip esp32c3
esptool.py --chip esp32s3 --port /dev/ttyACM0 --baud 921600 write_flash \
  0x0 tcglense-card-display-0.1.0-x4pro-full.bin
# later, to update:
esptool.py --chip esp32s3 --port /dev/ttyACM0 --baud 921600 write_flash \
  0x10000 tcglense-card-display-0.1.0-x4pro-app.bin
```

### Build flags

Build flags (`platformio.ini`): `TCGE_DEFAULT_SERVER`, `TCGE_PANEL_ROTATION`
(90 if everything is upside down), `TCGE_PANEL_BITS`, `TCGE_AWAKE_WINDOW_S`.
`TCGE_FIRMWARE_VERSION=1.2.3 pio run ...` sets the version.

## Using it

1. **Wi-Fi.** The first time, the display opens a hotspot `TCGLense-Card-XXXX`
   and shows its random password and a QR code to join. A page opens (or browse
   to `http://192.168.4.1`): choose your Wi-Fi, check the **TCGLense server
   URL**, save. To change either later, hold a button for 5 seconds while awake.
   The page can't update the firmware or erase the device.
2. **Pairing.** The display shows a code and a QR code. Scan it, or type the
   code on your server's `/card-displays/pair` page, name the display, approve.
   Without a press for a while the code expires and the display goes to sleep;
   press the power button for a new one.
3. **Send a card** from TCGLense. It appears at the next check, or press the
   power button to fetch it now.

### Sleep and waking

| | What happens |
|---|---|
| **Timer**, every 15 min (the server decides, 1 min to 24 h) | Wi-Fi on, one check, a refresh only if something changed, back to sleep |
| **Button** | the same check, then stays connected for 2 minutes, so a card sent from your phone appears within seconds. A press or a new card restarts the 2 minutes |
| **Unpaired, or no Wi-Fi set up** | no timer at all: only a button wakes it |

- X4 Pro: the power and right buttons wake it. X4, X3: the power button. X4
  Classic: every button but the left side one.
- **Nothing that goes wrong removes a card from the screen** - no Wi-Fi, server
  down, art missing, a broken download. Repeated failures space the checks out,
  up to 4 hours. The exceptions are deliberate: unpairing the display (or a
  password reset) replaces the card with "not paired" at the next check, and
  clearing the card shows "nothing to show".
- After a crash or a brownout it sleeps for 15 minutes instead of looping.
- How long a charge lasts is unknown until someone measures it.

## Protocol

The **Card display device protocol** in TCGLense's
[docs/api-contracts.md](https://github.com/PNRxA/tcglense/blob/main/docs/api-contracts.md),
under `/api/card-displays/device`:

| Request | When |
|---|---|
| `POST /pair` `{"model":"xteink-x4-pro","firmware":"0.1.0"}` | unpaired and awake |
| `POST /token` `{"device_secret":"…"}` | every `interval` s until approved, or a `401` |
| `GET /state?width=800&height=480&bits=1&rotation=270&have=<version>&wait=0&battery=87` | first with `wait=0`, then `wait` up to 25 while awake. No `have` unless a server version is on the screen |
| `GET /frames/{version}/raster?offset=0&limit=4096` | 12 chunks for a 1-bit X4 frame, 13 for an X3 one |
| `POST /frames/{version}/ack` `{"status":"shown"}` or `{"status":"failed","detail":"…"}` | after the refresh; owed until it gets through |

The panel is a landscape scan held in portrait, hence `rotation=270`. Models:
`xteink-x4-pro`, `xteink-x4`, `xteink-x3` (792 × 528), `xteink-x4-classic`.

- The download goes straight into the only frame buffer; there is no second
  copy (the C3 has no room). That is safe because the glass doesn't change
  until a refresh, and a refresh needs every byte. A frame whose size doesn't
  match the panel is refused before downloading and acknowledged as `failed`.
- A `401` on the state, raster or ack wipes the token. A `404` on the raster asks
  for the state again. A `503` keeps the image and is not reported as a failure:
  a timed wake makes three attempts a few seconds apart, then leaves it to the
  next wake.
- **HTTPS is verified** against an embedded Mozilla CA bundle; there is no
  insecure mode. Certificate *dates* are not checked (ESP-IDF's default, and the
  device has no trusted clock). A plain `http://` server is accepted for a LAN:
  the token then travels unencrypted.

## Untested on real hardware

**Verified**, by tests and builds on a PC:

| What | How |
|---|---|
| Protocol, URLs, state machine, wake policy, backoff, raster receiver (1 and 2 bit), rotation, screens, where an HTTP body ends and how long to wait for it | `pio test -e native` |
| Pairing, download, ack, long poll, `503`, clear, unpair over real HTTP | `python3 -m unittest tools/test_tools.py -v` (simulator and mock server) |
| The same against the real TCGLense API, for each model's panel, with real card pictures: what is on the simulated glass equals the server's own preview, pixel by pixel | `tools/live_e2e.py`, by hand, December 2026, plain `http://` ([below](#against-a-real-tcglense-server)); not in CI |
| Every model compiles | `pio run` |

**Read in source, never tried by us.** Pins, panel controllers, buttons and
gauges come from the FreeInk SDK, whose notes mark most X4 Pro items "confirmed
on hardware". The rotation is worked out from CrossPoint's drawing code.

**Unproven** - expect to fix some of these:

- display init, waveforms, a full refresh and panel sleep, on each of the
  controllers a model may have (X4 family: SSD1677, UC8179 or UC8279; X3:
  UC8253 or UC8279), and the boot-time detection between them;
- which way is up;
- the pin maps, and the X4/X3 button ADC thresholds;
- waking by timer and button, and deep-sleep current. On the **X4 and X3** this
  firmware holds GPIO13 high while asleep, because that pin connects the
  battery; CrossPoint lets go of it, which cuts the power but would also stop
  the timer. That costs some charge, and on the X3 it may keep the SD card on;
- the battery percentage;
- grey levels (`x4pro-gray`);
- that the X4 Pro's front light and touch controller really stay off;
- telling an X3 from an X4;
- the HTTP client in `src/` (the simulator has its own, and opens a connection
  per request where the firmware reuses one; only the reading of a response body
  is shared), a TLS connection, and enough memory for one next to the frame
  buffer on the C3;
- the setup portal on iOS and Android, and that it really refuses its update and
  erase routes.

### First power-on

With `pio device monitor` open: does the log name a panel controller? Is the
setup screen upright and sharp? Does the hotspot open? After pairing, does a
card arrive? Does the log say "sleeping for 900 s", and does the device wake by
itself, **on battery**? Does the power button wake it?

## Not in this version

A queue, history or slideshow; anything but a card image; touch and the front
light (both kept off); partial refresh; over-the-air updates; using the
display from an API key or an MCP client (server side).

## Development

`lib/tcge_core` holds every decision as plain C++ (`app.h` is the place to
start); `src/` is the hardware glue; `src/board.h` is what differs per model.

```sh
pio test -e native
tools/build_sim.sh
python3 tools/mock_server.py --port 18090 --auto-approve 3
.pio/sim/cardsim --server http://127.0.0.1:18090 --wake cold --glass glass.png
.pio/sim/cardsim --screens out/      # the status screens
```

`cardsim` runs one wake of the same core, over `http://` only.

### Against a real TCGLense server

`tools/live_e2e.py` plays the signed-in user (pair, send, clear, unpair) while
`cardsim` plays the display, and checks the server's own view after each step.
It needs a throwaway seeded database, because it gives some of the seeded cards
a Scryfall picture, and internet access for the server to fetch those:

```sh
# in a TCGLense checkout:
cd api && SEED_DUMMY_DATA=true ALLOW_INSECURE_DEV_SECRET=true CARD_DISPLAYS_ENABLED=true \
  DATABASE_URL='sqlite:///tmp/cards.db?mode=rwc' PORT=18080 cargo run
# here, once /api/ready answers 200:
python3 tools/live_e2e.py --server http://127.0.0.1:18080 --db /tmp/cards.db --keep out/
```

`tools/contract.py` is the list of requests and expected answers that both this
script (on the real server) and `test_tools.py` (on the mock) check, so the mock
stays honest. When the protocol changes, change it there first.

## Licence

MIT, see `LICENSE`. Third-party parts: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
