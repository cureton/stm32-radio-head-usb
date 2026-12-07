# STM32 radio head USB adapter

Firmware for an STM32F411CE "Black Pill" board that connects a Yaesu FT-9700 head unit and its hand mic to a computer
over USB. All connections are to the head's own link to the radio body. The computer sees:

- a **USB Audio Class 2 (UAC2) microphone** carrying the hand mic's audio, muted unless the mic's PTT is held;
- **HID telephony**, which keeps a call app's own mute (e.g. Teams) in step with PTT;
- a **HID head link** that sends display frames to the head and receives its key, knob and PTT frames, plus the
  head's power button.

No drivers needed. The application is updated over USB through a HID bootloader, from a script or a web page (see
[Firmware update](#firmware-update-over-usb-hid-bootloader)).

![Hand mic plugged into an FT-9700 head unit, whose link to the radio body (TX, RX, mic audio, power button, ground) is wired to a Black Pill board, connected over USB to a computer](docs/hardware.svg)

- **Format:** 16 kHz (wideband voice, audio up to ~6.3 kHz), mono, 16-bit PCM
- **Input:** PB1 (ADC1_IN9), sampled at 64 kHz (4× oversampled)
- **Processing:** 95-tap FIR anti-alias filter (−3 dB at 6.25 kHz), decimation by 4, DC blocker, de-emphasis, PTT mute
  gate
- **USB:** full-speed isochronous IN endpoint, asynchronous (sends 15/16/17 samples per frame to track clock drift)
- **Built with:** [libopencm3](https://github.com/libopencm3/libopencm3), no vendor HAL

## How it works

![Audio pipeline: mic audio on PB1, ADC1 at 64 kHz triggered by TIM2, DMA ring, FIR and decimation by 4, DC blocker, de-emphasis, mute gate driven by PTT and host mute, FIFO, USB isochronous IN to the computer](docs/audio-pipeline.svg)

1. **TIM2** triggers **ADC1** at 64 kHz from the 25 MHz crystal (96 MHz system clock).
2. **DMA2 Stream0** copies conversions into a circular buffer and interrupts on each half (every 1 ms, one packet's worth of output).
3. The interrupt handler low-pass filters, keeps every 4th sample, removes the DC offset, applies de-emphasis, and passes the samples through the mute gate (PTT; see [Push-to-talk](#push-to-talk)) into a FIFO of 16-bit samples.
4. On each USB frame, the IN-completion callback sends the next packet. The ADC clock and the host's USB clock differ slightly, so the packet carries 15, 16 or 17 samples to keep the FIFO near its target level (about 4 ms of latency).

Capture starts when the host opens the microphone and stops when it closes it. Any packet still queued from the previous
recording is flushed first, so each recording starts with a few milliseconds of silence rather than stale audio.

The sample rate is set by `AUDIO_SAMPLE_RATE_HZ` in `src/usb_audio.h`; the ADC rate, filter cutoff, packet sizes and
latency target all follow from it.

## Hardware

| Board pin | Connects to | Purpose |
|---|---|---|
| **PA3** | Head link TX | USART2 RX: key, knob and PTT frames from the head, 19200 8N1 |
| **PA2** | Head link RX | USART2 TX: display frames to the head |
| **PB1** | Head link mic audio | Analog audio input (ADC1_IN9) |
| **PA0** | Head link power button, or the board's KEY button | With the head: power button, reported to the host as HID input report 3 (see [Head link](#head-link-ft-9700-head-unit)). Without the head UART (`HEAD_LINK=0`): push-to-talk, low (pressed) = unmuted. Internal pull-up enabled |
| **GND** | Head link ground | Common ground |
| PA11 / PA12 | USB D− / D+ | USB full-speed |
| SWDIO / SWCLK / GND | ST-Link | Flashing and debugging |
| PC13 | On-board LED (active low) | Mic state: off = muted, on = live (PTT held), blinking = latched open from a call app (see [Calls](#calls-hid-telephony)) |

**Levels:** the STM32 runs at 3.3 V. Check that the head's serial lines and power button line suit it, and that the mic
audio on PB1 stays within 0-3.3 V (the firmware removes any DC bias, so the signal can sit anywhere in that range).
The mic audio is pre-emphasised like any radio mic; the firmware's de-emphasis (`DEEMPHASIS_US`, 750 µs) flattens it.

**Without the head** (`HEAD_LINK=0`) the board is a plain USB microphone: wire a mic module with a gain stage (e.g. a
**MAX9814**, powered from the board's 3.3 V) to PB1 and use the KEY button on PA0 as push-to-talk.

The code assumes a **25 MHz HSE crystal**, as on the common "Black Pill" STM32F411CE boards.

## Building

Requirements: `arm-none-eabi-gcc` with newlib, `make`, and `openocd` for flashing.
On Debian/Ubuntu:

```sh
sudo apt install gcc-arm-none-eabi libnewlib-arm-none-eabi make openocd gdb-multiarch
```

```sh
git clone --recurse-submodules https://github.com/cureton/stm32-radio-head-usb.git
cd stm32-radio-head-usb
make -C libopencm3 TARGETS=stm32/f4      # once
make -C bootloader                       # builds bootloader/bootloader.elf
make -C src                              # builds src/microphone.elf / .bin
```

The application is linked to run behind the bootloader (from `0x08004000`), so a board needs both; see below.

### Releases (GitHub Actions)

`.github/workflows/firmware.yml` builds the bootloader and the application (default options) on every push to `main` and every pull request; the files are downloadable from the run's page. To make a release, tag the commit with the application's version, which is its USB `bcdDevice` (`src/usb_descriptors.c`, 3.09 for the default build):

```sh
git tag v3.09 && git push origin v3.09
```

The workflow checks that the tag matches (`tools/fw_version.py` reads `bcdDevice` from the built image) and creates a GitHub Release with:

| File | Use |
|------|-----|
| `radio-head-app-<version>.bin` | update over USB (`tools/fw_update.html` or `tools/fw_update.py`) |
| `radio-head-full-<version>.bin` | bootloader + application, for a blank board over ST-Link at `0x08000000` |
| `radio-head-bootloader.bin` | the bootloader alone |
| `.elf` files | debugging |
| `fw_update.html`, `SHA256SUMS` | the web updater; checksums |

CI uses Ubuntu's `gcc-arm-none-eabi`, so its binaries are not byte-identical to a local build with another compiler version.

### Test tone

To check the USB side without a microphone attached:

```sh
make -C src clean && make -C src TEST_TONE=1
```

This replaces the ADC data with a 1 kHz sine. Timing still comes from the real TIM2/ADC/DMA, so everything except the analog input is tested.

### De-emphasis (for pre-emphasised sources such as a radio mic)

Some sources, such as radio hand microphones, boost treble by 6 dB/octave (pre-emphasis). The firmware undoes it
with a first-order de-emphasis filter after decimation, **on by default at 750 µs**. To change or disable it:

```sh
make -C src clean && make -C src DEEMPHASIS_US=75   # other time constant (µs)
make -C src clean && make -C src DEEMPHASIS_US=0    # off, for a flat (non-pre-emphasised) mic
```

The filter is normalised to 0 dB at 1 kHz. Use 750 µs for narrowband FM voice (corner 212 Hz), or 50 / 75 µs for
FM broadcast. With 750 µs at 16 kHz it follows the ideal curve within 0.5 dB up to 3 kHz,
cutting slightly less than the ideal above that (about 2 dB less at 6 kHz).
Low frequencies are boosted by up to about 13.6 dB relative to 1 kHz, so leave some headroom in the analog input.

## Flashing

A new board needs the bootloader and the application, once, with an ST-Link connected to the SWD pins:

```sh
openocd -f interface/stlink.cfg -f target/stm32f4x.cfg \
        -c "program bootloader/bootloader.elf verify" \
        -c "program src/microphone.elf verify reset exit"
```

The board should then show up as **"STM32F411 UAC2 Microphone"** (USB ID `1209:0002`). After that the application
can be updated over USB (next section), or still with the ST-Link (`program src/microphone.elf verify reset exit`).

## Firmware update over USB (HID bootloader)

```sh
tools/fw_update.py src/microphone.bin
```

This asks the running application to enter the bootloader, which comes back as **"Radio Head Bootloader"** (USB ID
`1209:0003`, same serial number), erases and writes the new image, checks the CRC of what was written, and resets into
the new application. It takes about 2.5 s. `--info` shows the bootloader's state, `--enter` only switches to the
bootloader, `--boot` starts the application again. The bootloader is a plain vendor HID device, so it needs no driver on
any OS; the tool is Linux only (hidraw) and needs access to the hidraw nodes: install `tools/70-radio-head.rules` in
`/etc/udev/rules.d/`.

**From a web page:** `tools/fw_update.html` does the same in Chrome or Edge (WebHID; Firefox and Safari have none). It is
one self-contained file: open it from disk (or any https or localhost URL), drop `microphone.bin` on it and press
Update. The browser asks you to choose the device; the first time, it asks again for the bootloader when the board
restarts as one. On Linux the browser needs the same udev rule.

Flash layout: the bootloader is in sector 0 (16 KB at `0x08000000`), the application in the rest (496 KB from
`0x08004000`). The application image carries a header 0x200 bytes in (after the vector table) with its size and CRC,
filled in after linking by `tools/app_image.py`. The bootloader runs first at every reset and starts the application
only if that CRC matches, before setting up any clocks or peripherals, so the application starts from the same state as
on a bare chip. It stays in the bootloader (LED blinking) when:

| Reason | LED |
|---|---|
| The application asked (feature report 4 below, which `fw_update.py` sends) | Slow blink (1 Hz) |
| PA0 (the power button) is held while the board powers up or resets | Slow blink |
| The application is missing or its CRC is wrong (blank board, update interrupted) | Fast blink (5 Hz) |

So an interrupted or failed update cannot leave a half-written application running: run `fw_update.py` again. The
bootloader never writes its own sector, and the build refuses an application ELF that would program anything below
`0x08004000`. Without the head link collection (`HEAD_LINK=0` or `HID_TELEPHONY=0`) there is no feature report 4: hold
PA0 while plugging in instead. The update protocol (64-byte reports: info, erase sector, write, read, CRC, boot) is
documented in `common/boot_shared.h`.

## Testing

On Linux:

```sh
arecord -l                                            # find the card
arecord -D hw:Microphone -f S16_LE -r 16000 -c 1 -d 5 test.wav
```

On Windows and macOS, select the device as the input in your sound settings.
Tested on Linux and Windows 11.
On Windows it appears under *Audio inputs and outputs* and can be selected as an input. macOS is untested.

**Windows tips:**

- **Hear it live:** run `mmsys.cpl` → *Recording* → the microphone → *Properties* → *Listen* → tick *Listen to this device*.
- **Test tone sounds faint or muffled:** turn off audio enhancements (*Properties* → *Advanced* → untick *Enable audio enhancements*,
  or *Settings → System → Sound →* the microphone → *Audio enhancements: Off*). Windows' noise suppression treats a steady tone as noise and removes most of it.
  Enhancements are fine to turn back on for speech.

## Debugging

The firmware keeps counters in a global `audio_stats` struct that you can read from GDB while it runs:

```sh
openocd -f interface/stlink.cfg -f target/stm32f4x.cfg &
gdb-multiarch -q src/microphone.elf \
  -ex 'target extended-remote :3333' -ex 'monitor halt' \
  -ex 'p audio_stats' -ex 'monitor resume' -ex 'detach' -ex 'quit'
```

| Field | Meaning |
|---|---|
| `samples_out` | Output samples produced |
| `fifo_underruns` / `fifo_overruns` | FIFO ran empty / full (should stay 0) |
| `adc_overruns` | ADC data lost because DMA fell behind (should stay 0) |
| `pkt_short` / `pkt_long` | 15- and 17-sample packets sent to correct clock drift |
| `adc_min` / `adc_max` | Raw 12-bit ADC range since capture started (useful for setting input level) |

With HID telephony (the default) there is also an **event log** of mute traffic: PTT edges, OS mute requests,
the call app's LED reports and the Phone Mute presses sent, each with a millisecond timestamp.
It is a 128-entry ring in RAM (`trace_buf`, `trace_count`, format in `src/trace.h`), readable over SWD while the firmware runs,
which makes it possible to watch how an app such as Teams behaves during a call. `EVENT_TRACE=0` leaves it out.

## Volume and mute

The device exposes **Mute** and **Volume** controls (−40 dB to +24 dB in 1 dB steps), so the host's input-level slider works.
They are applied digitally after filtering. On Linux they appear as `Mic Capture Switch` / `Mic Capture Volume`:

```sh
amixer -c Microphone -- sset Mic 0dB
```

Hosts choose their own default level when the device first appears (Linux's ALSA may pick +24 dB, and resets it whenever the descriptors change),
so check the slider if a recording sounds too loud or noisy. On Linux, `alsactl store` keeps the level across replugs.
If the analog signal itself is too weak or too strong, adjust `ADC_TO_PCM_GAIN` in `src/audio_adc.c`.

## Push-to-talk

With `PTT_BUTTON=1` (the default) push-to-talk drives the Mute control: held = unmuted, released = muted. The source is:

- **With the head** (`HEAD_LINK=1`, the default): the hand mic's PTT line. The head samples it as a voltage and sends it
  as a 7-bit level in byte 2 of each keypad frame (measured with an HM-48 mic: `0x7f` released, `0x0c`-`0x0d` held;
  other mic models may differ, so check `ptt_stats.head_level` idle and held and adjust the thresholds if needed). The
  firmware picks it out of the stream itself, so PTT works whether or not anything on the host reads the keypad. It is
  thresholded with hysteresis (`PTT_HEAD_PRESS_BELOW` / `PTT_HEAD_RELEASE_ABOVE` in `src/ptt.c`); a press must hold
  for 20 ms (two or three frames), a release mutes at once. If keypad frames stop for 100 ms (head unplugged, cable fault), PTT counts as released, so a
  fault never leaves the mic live. PA0 is not used.
  `ptt_stats` (read over SWD) shows the last level, presses and releases.
- **Without the head** (`HEAD_LINK=0`): a button on **PA0** (the board's KEY button, or any switch that pulls PA0 to
  GND).

**PTT clicks.** The hand mic's PTT switch clicks audibly, on press and on release. The press click is over before the
press is debounced, so it is never sent. The release click reaches the audio 7-16 ms *before* the head reports the
release, so all audio is delayed by a 30 ms lookahead (`make MUTE_LOOKAHEAD_MS=…`, 0 turns it off): a mute drops what
is still in that delay, fading out over 2 ms, which takes the click with it. Unmuting fades in over 5 ms. The cost
is 30 ms of extra latency. `audio_stats.mute_cuts` counts the mutes that cut the delay.

The device starts muted. Each change is reported to the host on an AudioControl **interrupt endpoint** (EP 0x82),
so the OS mute state follows PTT without polling, and apps watching it (or a bridge to an app such as Mumble) can react.

While PTT is enabled it owns mute: if the host or a user tries to mute or unmute the device in a way that disagrees
with PTT, the device accepts the request, keeps its own state, and tells the host to read it again
(after ~20 ms, because Linux caches the value it wrote only after the request completes). Build with `PTT_BUTTON=0`
for an always-live microphone.
The one exception is a call app using the HID telephony interface: during a call, muting or unmuting in the app is
honoured (see [Calls](#calls-hid-telephony)).

## Calls (HID telephony)

Call apps such as Microsoft Teams keep their **own** mute and largely ignore the OS microphone mute, so on its own the
PTT button would leave Teams' mute icon out of step. With `HID_TELEPHONY=1` (the default, needs `PTT_BUTTON=1`) the device
also presents a HID **telephony** interface, like a headset's call buttons (interrupt IN endpoint 0x83):

| Report | Direction | Contents |
|---|---|---|
| Input 1 | Device → app | Hook Switch (mirrors the app's Off-Hook), Phone Mute (a press toggles the app's mute) |
| Output 1 | App → device | LED Off-Hook (a call is up), LED Mute (the app's mute state), LED Ring |

On Linux it binds as a plain `hidraw` device (no input events), so nothing on the desktop reacts to it.

**Mute model.** The device mute (what the audio actually does) is the single source of truth:

- **PTT press / release** sets it. The app usually follows the OS mute change by itself (Teams: ~0.35 s later); if it has
  not after 0.6 s, the device sends a Phone Mute press (held 150 ms, like a real button) to bring it into line.
- **Joining a call**: the device keeps its state (muted unless PTT is held) and pushes the app into line, even though Teams
  tries to unmute the mic when it joins.
- **Muting or unmuting in the app** (button, Ctrl+Shift+M, Ctrl+Space) during a call is **adopted**: unmuting there latches the
  mic open without holding PTT, and the LED blinks to show it. The next PTT release, a mute in the app, or the call ending
  clears it. App changes are only honoured while the app reports a call (Off-Hook).
- **Call end** always returns to the button state, so the mic is never left open after hanging up.
- For 1.5 s after the device changes mute or sends a press, app changes in the other direction are treated as the app
  settling rather than the user.

| LED | Meaning |
|---|---|
| Off | Muted |
| On | Live, PTT held (or no call app involved) |
| Blinking (2 Hz) | Live, latched open from the call app |

Tested with Teams on Windows 11. Teams accepts Phone Mute from this generic (non-certified) device, but missed presses
that were only a few milliseconds long; it also sets Off-Hook for a few seconds when the device is plugged in, with no call.
`HID_TELEPHONY=0` leaves the interface out (bcdDevice 3.04 instead of 3.05).

## Head link (FT-9700 head unit)

With `HEAD_LINK=1` (the default, needs `HID_TELEPHONY=1`) the board also drives a Yaesu FT-9700 head unit (display,
keypad, knobs, the microphone's keys) on **USART2: PA2 = TX to the head, PA3 = RX from the head, 19200 8N1** - the same
wiring as [stm32-head-unit-interface](https://github.com/cureton/stm32-head-unit-interface). Check the head's serial
levels suit the 3.3 V STM32 before connecting.

The host side goes over a vendor-defined collection (usage page 0xFF00) on the same HID interface as telephony. The F411
has only four IN endpoints and all of them are in use, so the link shares interrupt IN endpoint 0x83 with the telephony
reports and adds interrupt OUT endpoint 0x03. Both endpoints are 64 bytes, polled every 1 ms.

| Report | Direction | Contents (after the report ID) |
|---|---|---|
| Input 2 | Device → host | Length byte (0-62), then that many raw bytes from the head, zero padded to 63 |
| Output 2 | Host → device | Length byte 42, then **one whole display frame**, zero padded to 63; length 0 releases the display |
| Input 3 | Device → host | Power button (PA0): bit 0 = pressed, bits 1-7 zero. Sent on every press and release; also readable with GET_REPORT |
| Feature 4 | Host → device | The 4 ASCII bytes `BOOT`: leave the bus and reset into the USB bootloader (see Firmware update) |

**Display.** The host sends a frame when the display changes. The firmware double buffers it and resends the current
frame to the head every 26 ms by itself (a frame takes 21.9 ms on the wire), so the refresh never depends on host
scheduling or USB timing. A new frame takes over at the next frame boundary, never part-way through one. Frames must be
42 bytes with bit 7 set in the first byte only (the head's sync marker); anything else is rejected.

**No host: dashes.** HID has no "port closed" signal, so the firmware cannot tell when the host program exits. Instead
the host must also resend its current frame as a keepalive, at least every 1.5 s (`HEAD_HOST_TIMEOUT_MS`; every 500 ms
is a good rate). Without one for 1.5 s, because the program crashed or hung, the head shows dashes in the frequency
digits (channel digits blank, backlight off, so it is not intrusive), so a stale display never looks valid. The dashes
also show at once on a length-0 display report (send it when the program exits cleanly), on USB reset or suspend (host
asleep, cable unplugged), and from power-up until the first frame.

**Keypad.** The head sends 13-byte frames starting 0x80 about 100 times a second on its own, with or without display
frames. They go to the host unchanged, so host code that framed them from the adapter's serial port works as is. While
nothing on the host reads the HID device, its buffers fill and newer bytes are dropped, so a program that opens it gets
about half a second of old frames first.

```sh
tools/head_display.py blink     # all segments on/off every second, printing keypad changes
tools/head_display.py on|off|watch|release
tools/power_button.py           # print power button presses and releases
```

**Power button.** The button on PA0 is debounced (10 ms) and reported as vendor input report 3 in the same collection,
so it arrives on the same hidraw node as the keypad. The firmware gives it no meaning of its own: what a press (or a
long hold) does is up to the host app. The OS ignores it, as it is a vendor-defined usage, not a system power key.

Counters are in `head_uart_stats` (including `host_timeouts` and `host_releases`), `head_link_stats` and
`power_button_stats` (read over SWD). bcdDevice is 3.09 with the head UART and power button (3.07 with
`HEAD_LINK_LOOPBACK=1`).
Once the interface has an OUT endpoint, hosts send every output report there, including telephony's LED report 1; the
firmware routes it by report ID.

`HEAD_LINK_LOOPBACK=1` leaves the UART out and sends the host's output bytes straight back, to test the USB side alone:
`tools/head_link_test.py --bytes 300000` loops a random stream and checks it comes back intact (about 31 kB/s).

## Source layout

| File | Contents |
|---|---|
| `bootloader/main.c` | HID bootloader: application check and start, flash erase/write, update protocol |
| `common/boot_shared.h` | Flash layout, application header, boot request and protocol shared by both |
| `ld/app.ld`, `ld/bootloader.ld` | Linker scripts: application from `0x08004000` with its header, bootloader in sector 0 |
| `src/main.c` | Clocks, GPIO, USB init, main loop |
| `src/audio_adc.c` | TIM2 / ADC1 / DMA capture, FIR decimator, sample FIFO |
| `src/usb_descriptors.c` | UAC2 descriptors and class requests, status interrupt, streaming callbacks, packet sizing |
| `src/usb_audio.h` | UAC2 constants, entity IDs and audio format parameters |
| `src/ptt.c` | Push-to-talk from the head's mic PTT level (or PA0 without the head): threshold, debounce, device-side mute |
| `src/hid_telephony.c` | HID telephony interface: call state from the app, Phone Mute presses, mute adoption |
| `src/head_link.c` | Head link on the HID interface (vendor report 2) |
| `src/head_uart.c` | USART2 to the head: double-buffered display refresh, keypad bytes to the host |
| `src/power_button.c` | Power button on PA0: debounce, HID input report 3 |
| `src/trace.c` | RAM event log for debugging host interaction |
| `src/app_header.c` | The application header the bootloader checks |
| `src/boot_entry.c` | Feature report 4: reset into the bootloader |
| `src/audio_ep_next_frame.h` | Schedules isochronous IN packets for the correct odd/even frame |
| `src/usb_in_ep.h` | Safe "IN endpoint free" test for main-loop writers (see below) |
| `tools/head_link_test.py` | Host-side loopback test for the head link (`HEAD_LINK_LOOPBACK=1` build) |
| `tools/head_display.py` | Sends display frames to the head and prints keypad frames |
| `tools/power_button.py` | Prints power button presses and releases |
| `tools/fw_update.py` | Updates the application over USB through the bootloader |
| `tools/fw_update.html` | The same as a single web page (WebHID, Chrome/Edge) |
| `tools/app_image.py` | Post-link step: fills in the application header's size and CRC |
| `tools/fw_version.py` | Prints the application's `bcdDevice` from a built image (release tag check) |
| `.github/workflows/firmware.yml` | CI build; GitHub Release on a `v<version>` tag |
| `tools/70-radio-head.rules` | udev rule giving users access to the application and bootloader hidraw nodes |

### Note on libopencm3's IN completion handling

Two races in libopencm3's DWC driver show up once an IN endpoint completes every frame (the head link at full rate):

- When a transfer completes, the hardware clears `EPENA` at once, but the driver sets NAK on the endpoint only later, when
  `usbd_poll()` handles the completion. A packet written from the main loop in between gets that NAK, sits unsent, and is
  flushed by the next `usbd_ep_write_packet()`: the device counts it sent but the host never sees it. Main-loop writers
  (telephony, head link, the audio status word) check `usb_in_ep_free()` first, which also waits for the completion.
- The driver clears each IN endpoint's interrupt flags after testing `XFRC`, so a completion landing in between is lost.
  For the audio endpoint that stops the completion-driven packet chain. The SOF callback restarts it when streaming is on
  but nothing is queued or pending (`audio_chain_restarts` counts these; each costs one 1 ms packet). At full link rate
  this happened about once every 4 seconds; the proper fix is in libopencm3.

### Note on libopencm3's endpoint FIFO size

libopencm3's DWC (OTG FS) driver allocates an IN endpoint's TX FIFO as `max_size / 4` words, **rounding down**.
With 18-byte (9-sample) packets that gives a 16-byte FIFO, and the first long packet corrupts the stream.
The firmware passes a size rounded up to whole words (`AUDIO_EP_FIFO_SIZE`) when it sets up the endpoint.

### Why the Feature Unit has Mute and Volume

Windows needs them. With a Feature Unit that exposed no controls, Windows loaded the driver ("working properly")
but created no recording device. Adding Mute and Volume fixed that.

If a Windows PC has seen an older build, it may have cached the old descriptors. `bcdDevice` is bumped whenever the descriptors change, but if in doubt, uninstall the device in Device Manager and plug it in again.
