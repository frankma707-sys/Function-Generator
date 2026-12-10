# Design Calculations

Board rev V2.1. All resistor values are read from the PCB.

## 1. Output Stage Gain (OPA2156, U3B)

The output stage is a single-op-amp difference amplifier:

- R10 = 2 kΩ (signal into the + input node)
- R11 = 47 kΩ (+ input node to AGND)
- R12 = 2 kΩ (1.65 V reference into the − input)
- R13 = 47 kΩ (feedback)

```
V+   = Vin x R11 / (R10 + R11) = Vin x 47 / 49 = 0.9592 x Vin
Vout = (1 + R13/R12) x V+ − (R13/R12) x Vref
     = 24.5 x 0.9592 x Vin − 23.5 x 1.65
     = 23.5 x (Vin − 1.65 V)
```

**Effective gain on the AC signal is 23.5**, not 24.5 — the input divider
R10/R11 removes the difference. The output is centered on 0 V because the
signal is centered on the same 1.65 V that is subtracted.

Output goes through R14 = 220 Ω to the BNC (short-circuit protection /
isolation). The ±12 V rails let the stage swing well past the ±5 V spec.

## 2. DDS Frequency Word (AD9833)

```
FREQREG = f_out x 2^28 / MCLK,   MCLK = 25 MHz
```

- Resolution: 25,000,000 / 2^28 = **0.093 Hz per step**
- Example, 1 kHz: 1000 x 2^28 / 25,000,000 = **10737**
- 10 Hz → 107; 100 kHz → 1,073,742. Both fit easily in 28 bits.

## 3. Amplitude / Wiper Mapping (MCP4151)

The digipot is wired as a divider on this board:

- B terminal (pin 5) = buffered DDS signal (centered on 1.65 V)
- A terminal (pin 7) = 1.65 V reference
- Wiper (pin 6) → OPA2156 buffer → output stage

Wiper code 0 = wiper at B = **full signal**. Wiper code 256 = wiper at
A = **pure 1.65 V = zero output** after the difference amp. So amplitude
falls as the code rises:

```
Vpk_out = (1 − code/256) x Vpk_dds x 23.5
code    = 256 − 256 x Vpk_target / (Vpk_dds x 23.5)
```

Estimated full-scale peaks at the BNC (wiper code 0), before calibration:

| Waveform | DDS level | Full-scale Vpk | Code for 5.00 Vpk | Step size |
| --- | --- | --- | --- | --- |
| Sine | ≈0.30 Vpk | ≈7.05 V | ≈74 | ≈27.5 mV/code |
| Triangle | ≈0.30 Vpk | ≈7.05 V | ≈74 | ≈27.5 mV/code |
| Square | ≈1.65 Vpk | ≈38.8 V (would clip at the rails first) | ≈223 | ≈151 mV/code |

The square wave out of the AD9833 is much larger than sine/triangle
(it is close to a logic-level signal), so in square mode only the top
end of the wiper range is used. These are estimates — the firmware
constants (`FULL_PEAK_MV`) must be replaced with scope measurements
during calibration.

## 4. Reference Voltage

```
VREF_RAW = 3.3 V x R16 / (R15 + R16) = 3.3 x 10k / 20k = 1.65 V
```

Buffered by one half of the MCP6022 (U2A) to give VREF_1.65V, which
feeds the re-bias resistor (R9, 100 kΩ), the digipot A terminal, and
the output difference amp.

## 5. Power

USB 5 V in. The Pico's 3.3 V rail powers the digital parts, the DDS
module, and the reference divider. A TRACO TMR 1-0522 isolated DC/DC
makes ±12 V (VANA_POS / VANA_NEG) for the OPA2156 output stage.
