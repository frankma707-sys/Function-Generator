# Firmware Guide

Authored by Yufei Ma

How to build, flash, and extend the firmware for the BEE 425 function
generator (board rev V2.1). The firmware runs on a Raspberry Pi Pico 2 H
(RP2350) and is written in C++ for the Arduino framework
(`Pico2_FunctionGenerator_V2.ino`).

The firmware does not generate the waveform itself. The AD9833 DDS chip
makes the waveform on its own. The Pico only reads the controls, updates
the display, and writes new settings to the AD9833 and the MCP4151
digital pot when something changes.

## Contents

1. [Setup](#setup)
2. [Build and Flash](#build-and-flash)
3. [Pin Map](#pin-map)
4. [Signal Chain](#signal-chain)
5. [AD9833 DDS](#ad9833-dds)
6. [MCP4151 Digital Pot](#mcp4151-digital-pot)
7. [Sharing the SPI Bus](#sharing-the-spi-bus)
8. [Amplitude Math](#amplitude-math)
9. [Controls](#controls)
10. [OLED Display](#oled-display)
11. [Calibration](#calibration)
12. [Bring-Up Order](#bring-up-order)
13. [Troubleshooting](#troubleshooting)

## Setup

You need:

- **Arduino IDE 2.x**
- The **Raspberry Pi Pico/RP2040/RP2350 core by Earle F. Philhower**.
  In File → Preferences → Additional Boards Manager URLs, paste:

  ```
  https://github.com/earlephilhower/arduino-pico/releases/download/global/package_rp2040_index.json
  ```

  Then install the core from the Boards Manager.
- The **Adafruit SSD1306** and **Adafruit GFX** libraries (Library
  Manager; Adafruit BusIO comes in as a dependency).

Select the board **Raspberry Pi Pico 2** before compiling.

The sketch is verified to compile clean with Arduino-Pico core 6.5.0
(checked with arduino-cli, FQBN `rp2040:rp2040:rpipico2`).

## Build and Flash

1. Open `software/Pico2_FunctionGenerator_V2.ino` in the Arduino IDE.
2. Tools → Board → **Raspberry Pi Pico 2**.
3. Plug the Pico in over USB and press **Upload**. If the board does not
   appear, hold **BOOTSEL** while plugging in, then upload — the core
   handles the rest.
4. The board powers everything from USB, including the ±12 V converter,
   so the analog section is live while the Pico is plugged in.

## Pin Map

Checked against the V2.1 PCB files.

| Signal | Pico pin | GPIO | Notes |
| --- | --- | --- | --- |
| OLED SDA | 1 | GP0 | I2C0 |
| OLED SCL | 2 | GP1 | I2C0 |
| Encoder A | 9 | GP6 | Pull-up on |
| Encoder B | 10 | GP7 | Pull-up on |
| Encoder push | 11 | GP8 | Pull-up on, active low |
| Output button | 16 | GP12 | Pull-up on, active low |
| Amplitude button | 17 | GP13 | Pull-up on, active low |
| Frequency button | 19 | GP14 | Pull-up on, active low |
| Waveform button | 20 | GP15 | Pull-up on, active low |
| SPI SCK | 24 | GP18 | SPI0, shared by both chips |
| SPI TX (MOSI) | 25 | GP19 | SPI0, shared by both chips |
| AD9833 FSYNC (CS) | 26 | GP20 | Active low |
| MCP4151 CS | 27 | GP21 | Active low |
| Reset button (SW6) | 30 | RUN | Hardware reset, no firmware needed |

There are **no external pull-up resistors** on the buttons or the
encoder. The firmware uses the Pico's internal pull-ups
(`INPUT_PULLUP`).

## Signal Chain

```
AD9833 module --> 22 uF coupling cap --> re-bias at 1.65 V --> MCP6022 buffer
--> MCP4151 wiper (amplitude) --> OPA2156 buffer
--> difference amp x23.5 on (signal - 1.65 V) --> 220 ohm --> BNC
```

- **Coupling cap (C3, 22 uF):** removes the DDS DC level; R9 (100 k)
  re-centers the signal on 1.65 V.
- **MCP6022 (U2):** one half buffers the 1.65 V reference (from a
  10k/10k divider), the other half buffers the re-biased DDS signal.
- **MCP4151 (U1):** amplitude. Its wiper picks a point between the
  signal and 1.65 V, so the AC amplitude scales around 1.65 V.
- **OPA2156 (U3):** one half buffers the wiper; the other half is the
  difference amp that subtracts 1.65 V and applies the gain of 23.5.
- **Rails:** ±12 V from a TRACO TMR 1-0522, so the output can reach the
  ±5 V spec without clipping.

## AD9833 DDS

**SPI mode 2** (CPOL = 1, CPHA = 0), MSB first, 16-bit words. FSYNC
(GP20) goes low for each word.

The master clock on the module is **25 MHz**. The frequency register
value is:

```
FREQREG = f_out x 2^28 / 25,000,000
```

That gives 0.093 Hz per step. For example, 1 kHz is 10737.

Control register bits used:

| Bit | Name | Value | Meaning |
| --- | --- | --- | --- |
| 13 | B28 | 0x2000 | Write the 28-bit frequency as two 14-bit halves |
| 8 | RESET | 0x0100 | Stop the output and hold the DAC at mid-scale |
| 5 | OPBITEN | 0x0020 | Square wave output |
| 3 | DIV2 | 0x0008 | With OPBITEN, square wave at the set frequency |
| 1 | MODE | 0x0002 | Triangle instead of sine |

Waveform bits:

| Waveform | Bits |
| --- | --- |
| Sine | 0 |
| Triangle | MODE |
| Square | OPBITEN + DIV2 |

Output levels to know:

- Sine and triangle are about **0.6 Vpp** (0.30 V peak).
- Square is a **much larger signal, about 3.3 Vpp** before the coupling
  cap. That is about 5.5 times bigger, so the wiper code has to stay
  near the top of its range in square mode (see
  [Amplitude Math](#amplitude-math)).

## MCP4151 Digital Pot

**SPI mode 0** (CPOL = 0, CPHA = 0), MSB first. Each write is **16
bits**: a command byte (address 0, write command, and data bit 8),
then the low data byte. Hold CS (GP21) low for the full 16 bits. The
wiper has 257 positions, codes 0 to 256.

How the pot is wired on **this** board — read this before touching the
amplitude code:

| Terminal | Pin | Connects to |
| --- | --- | --- |
| B (P0B) | 5 | Buffered DDS signal |
| Wiper (P0W) | 6 | OPA2156 buffer input |
| A (P0A) | 7 | 1.65 V reference |

So **code 0 is full amplitude and code 256 is zero amplitude** — the
opposite of the usual "code = volume" assumption. Code 256 is a true
mute: the wiper sits at 1.65 V, and the output stage amplifies
(signal − 1.65 V), which is 0.

The pot's SDI/SDO pin reaches the SPI bus through a 2.2 k resistor
(R8). The firmware only writes the wiper and never reads it back, so
keep the last value in a variable.

## Sharing the SPI Bus

Both chips use the same SCK and MOSI lines (GP18, GP19), with separate
chip selects. Rules:

1. **Set both CS pins high at startup**, before the first transfer.
2. **Switch the SPI mode before each chip's transfer.** The AD9833
   needs mode 2 and the MCP4151 needs mode 0. A chip ignores the bus
   while its CS is high. The firmware does this with a separate
   `SPI.beginTransaction()` per write.
3. **Keep the SPI clock at 1 MHz.** That is far faster than this
   project needs and keeps edges slow and quiet near the analog
   section.
4. **Only write when a setting changes.** While nothing is changing,
   the bus stays quiet and adds no noise to the analog section.

## Amplitude Math

```
Vpk_out = (1 - code/256) x Vpk_dds x 23.5
code    = 256 - 256 x Vpk_target / (Vpk_dds x 23.5)
```

Estimated starting points (measure the real numbers during
[Calibration](#calibration)):

| Waveform | Full-scale Vpk (code 0) | Code for 5.00 Vpk | Output change per code step |
| --- | --- | --- | --- |
| Sine / triangle | about 7.05 V | about 74 | about 27.5 mV |
| Square | about 38.8 V (clips at the rails first) | about 223 | about 151 mV |

The firmware stores these as `FULL_PEAK_MV[]` in millivolts and maps
the requested amplitude (0 to 5000 mV peak, in 100 mV steps) onto the
wiper. Because the square wave is so much bigger at the DDS, it gets
its own constant.

The spec output range is ±5 V. The firmware caps the amplitude setting
at 5.00 Vpk. The op-amps run on ±12 V, so the output would not clip
until about ±11 V, but the spec is ±5 V.

### Output Off

For the output button:

- **Off:** set the wiper to code 256 (mute), then set the AD9833 RESET
  bit. The BNC sits at 0 V.
- **On:** rewrite the frequency, clear RESET with the waveform bits,
  then restore the wiper for the current amplitude setting.

The firmware starts with the output **off**.

## Controls

### Rotary Encoder (EC11, on the PCB)

- A = GP6, B = GP7, push = GP8.
- Both pins are read on any edge of either one (interrupt), using a
  16-entry quadrature lookup table. A table rejects contact bounce and
  is more reliable than "read B on the A edge."
- This encoder gives **4 transitions per click**, so the count is
  divided by 4. If the knob works backwards, flip `ENC_DIRECTION` in
  the sketch.
- Turning the knob changes whichever setting is selected (frequency or
  amplitude). Frequency steps are 1 Hz, 10 Hz, 100 Hz, 1 kHz, 10 kHz.

### Buttons

- All four buttons and the encoder push pull to GND when pressed.
  They read **0 when pressed** and 1 when released.
- Debounce in software: accept a press only after the pin has been
  stable for **25 ms**.
- Use:
  - **OUTPUT (GP12):** output on/off.
  - **AMP (GP13):** the knob now changes amplitude.
  - **FREQ (GP14):** the knob now changes frequency.
  - **WAVE (GP15):** cycle sine, triangle, square.
  - **Encoder push (GP8):** cycle the frequency step size; in
    amplitude mode it switches back to frequency.
- **RESET (SW6)** is wired to the Pico's RUN pin and resets the Pico
  in hardware. No code needed.

## OLED Display

- 0.96 in SSD1306, 128 x 64, I2C (assumed — confirm the module).
- I2C0 on GP0 (SDA) and GP1 (SCL), 400 kHz. In the Arduino core the
  pins must be set before `Wire.begin()`:

  ```cpp
  Wire.setSDA(0); Wire.setSCL(1); Wire.begin();
  ```

- Address is usually **0x3C**; some modules use 0x3D. The firmware
  probes both and keeps running without a display if neither answers.
- The screen shows the waveform, ON/OFF state, frequency, amplitude
  setpoint in V peak, and the current step size. The selected setting
  is marked with `>`.

## Calibration

The amplitude on the display is a **setpoint**, computed from the
estimated constants. Calibrate it once per waveform:

1. Set the output ON, amplitude to maximum, frequency to 1 kHz.
2. Measure the peak voltage at the BNC with an oscilloscope.
3. Put the measured peak (in mV) into `FULL_PEAK_MV[]` for that
   waveform in the sketch.
4. Re-upload and check a few setpoints (0.5 V, 1 V, 3 V, 5 V) against
   the scope.

Also check the frequency at 10 Hz, 1 kHz, and 100 kHz. If every
frequency is off by the same ratio, the module's clock is not exactly
25 MHz — adjust `DDS_CLOCK` in the sketch.

## Bring-Up Order

1. Power from USB. Check +3.3 V, +12 V, −12 V, and the 1.65 V
   reference at the test points before plugging in the DDS module.
2. Flash the firmware. The OLED should show the settings screen and
   the output should be OFF.
3. Look at the DDS module output on J1 (pin 7) with a scope: a 1 kHz
   sine of about 0.6 Vpp.
4. Check the buffered signal after the coupling cap: same waveform,
   centered on 1.65 V.
5. Press OUTPUT and turn the amplitude up and down. The BNC output
   should follow, centered on 0 V.
6. Run the [Calibration](#calibration) steps.

## Troubleshooting

- **Amplitude knob works backwards** — the wiper direction is wrong.
  On this board code 0 is full amplitude and code 256 is mute; see
  [MCP4151 Digital Pot](#mcp4151-digital-pot).
- **Full blast at the BNC when the output is "off"** — same cause:
  something wrote wiper code 0 thinking it was mute.
- **OLED stays dark** — check the module is really an SSD1306, that
  SDA/SCL are on GP0/GP1 (`Wire.setSDA/setSCL` before `Wire.begin()`),
  and try address 0x3D.
- **No waveform at the BNC but the DDS pin has one** — walk the signal
  chain test points in order: coupling cap, MCP6022 buffer, wiper,
  OPA2156 buffer, output stage.
- **Square wave clips flat at the top and bottom** — normal if the
  amplitude is set too high: the square starts about 5.5x bigger than
  sine, so it hits the ±12 V rails long before the sine does. Turn it
  down.
- **Frequency is off by a fixed ratio** — the DDS module clock is not
  25 MHz. Measure it and change `DDS_CLOCK`.
