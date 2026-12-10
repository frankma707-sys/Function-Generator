# Function Generator — B EE 425 Design Project

A microprocessor-based function generator built on a custom PCB, designed
for the B EE 425 design project (Fall 2026). A Raspberry Pi Pico 2 H
(RP2350) controls an AD9833 DDS module and an MCP4151 digital
potentiometer. The board runs standalone — no laptop needed after flashing.

Author: Yufei Ma

## Specifications

| Item | Value |
| --- | --- |
| Waveforms | Sine, triangle, square |
| Frequency range | 10 Hz to 100 kHz |
| Output amplitude | 0 to ±5 V peak at the BNC |
| Display | SSD1306 128×64 OLED (I2C) |
| Controls | Rotary encoder with push button, 4 push buttons |
| Analog rails | ±12 V (TRACO TMR 1-0522 DC/DC from USB 5 V) |
| PCB | Custom 2-layer board, KiCad (rev V2.1) |

## Signal Chain

```
AD9833 DDS module -> 22 uF coupling cap -> re-bias at 1.65 V -> MCP6022 buffer
-> MCP4151 digipot (amplitude) -> OPA2156 buffer
-> OPA2156 difference amp, gain 23.5 x (signal - 1.65 V) -> 220 ohm -> BNC
```

The 1.65 V reference comes from a 10k/10k divider on the 3.3 V rail,
buffered by the second half of the MCP6022. The digipot wiper sits between
the buffered DDS signal and the 1.65 V reference, so the amplitude is
always centered on 1.65 V and the difference amp turns it back into a
ground-centered output of up to ±5 V.

## Repository Layout

- `hardware/` — KiCad PCB layout (rev V2.1)
- `software/` — Arduino firmware for the Pico 2 H
  - `software/firmware_instructions/firmware-guide.md` — how to build,
    flash, calibrate, and troubleshoot the firmware
- `calculations/` — design calculations (output gain, DDS tuning word,
  amplitude/wiper mapping)

## Status

- Firmware compiles clean for the Raspberry Pi Pico 2 (Arduino-Pico
  core 6.5.0, verified with arduino-cli).
- Bench calibration of the amplitude constants is still pending — see
  the Calibration section of the firmware guide.

## References

- Analog Devices, *AD9833 Data Sheet* — control register, frequency
  register programming, square/triangle modes.
- Microchip, *MCP4151 Data Sheet* — SPI wiper write command.
- Texas Instruments, *OPA2156 Data Sheet*; Microchip, *MCP6022 Data Sheet*.
- Adafruit SSD1306 and Adafruit GFX Arduino libraries.
- Earle F. Philhower III, Arduino-Pico core (RP2350 support).
- Firmware V1.0 structure was drafted with OpenAI ChatGPT assistance;
  V2.0 corrects the digipot wiper direction and output gain against the
  V2.1 PCB netlist (see the header of the `.ino` file).

## License

MIT — see `LICENSE`.
