/*
  B EE 425 - Pico 2 Function Generator
  Hardware: Raspberry Pi Pico 2 H (RP2350), PCB V2.1

  ASSUMPTIONS (confirm on the bench):
  - DDS module on J1 is an AD9833 (GY-9833 type) with a 25 MHz MCLK.
  - OLED on J3 is an SSD1306 128x64 I2C module (address 0x3C or 0x3D).
  - MCP4151 value (5k/10k/50k/100k) does not matter to the firmware:
    the wiper feeds the high-impedance OPA2156 input, so it works as
    a ratiometric voltage divider either way.
  Amplitude shown on the OLED is an estimated setpoint, not a measured
  output. Calibrate FULL_PEAK_MV with an oscilloscope before demo day.

  V2 changes vs the ChatGPT V1.0 draft (checked against the actual PCB):
  1. FIXED the MCP4151 wiper direction. On this PCB the pot's A terminal
     (U1 pin 7) goes to the 1.65 V reference and the B terminal (U1 pin 5)
     goes to the buffered DDS signal. Wiper code 256 = wiper at A = ZERO
     amplitude; code 0 = wiper at B = FULL amplitude. V1.0 had this
     backwards, so its "mute" was actually full output.
  2. Output stage gain corrected to 23.5 (see note at FULL_PEAK_MV).

  REFERENCES (for the project report):
  - Analog Devices, AD9833 data sheet: control register, B28 bit,
    frequency/phase register writes, OPBITEN/DIV2 square-wave mode.
  - Microchip, MCP4151 data sheet: SPI write command for volatile
    wiper 0 (9-bit data, 0x000-0x100).
  - Adafruit SSD1306 and Adafruit GFX Arduino libraries (display).
  - Earle F. Philhower III, Arduino-Pico core (RP2350 support).
  - Firmware structure drafted with OpenAI ChatGPT assistance (V1.0),
    then corrected and verified against the V2.1 PCB netlist.
*/
#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// GPIO numbers, NOT physical header pin numbers. (Verified vs PCB V2.1.)
constexpr uint8_t OLED_SDA = 0, OLED_SCL = 1;
constexpr uint8_t ENC_A = 6, ENC_B = 7, ENC_SW = 8;
constexpr uint8_t BTN_OUT = 12, BTN_AMP = 13, BTN_FREQ = 14, BTN_WAVE = 15;
constexpr uint8_t DDS_SCK = 18, DDS_DATA = 19, DDS_CS = 20, POT_CS = 21;
constexpr uint32_t DDS_CLOCK = 25000000UL;   // AD9833 module MCLK
constexpr uint32_t MIN_FREQ = 10, MAX_FREQ = 100000;
constexpr uint32_t FREQ_STEPS[] = {1, 10, 100, 1000, 10000};
constexpr uint8_t ENC_TRANSITIONS = 4; // change to 2 if encoder has two transitions/detent
constexpr int8_t ENC_DIRECTION = 1;    // change to -1 if rotation is reversed
constexpr uint8_t OLED_WIDTH = 128, OLED_HEIGHT = 64;

// Estimated full-scale peak voltage at the BNC, in millivolts, used only
// to map the requested amplitude onto the digipot wiper.
// Output stage: Vout = 23.5 x (Vin - 1.65 V). Derivation: the OPA2156
// difference amp has R10 = R12 = 2k and R11 = R13 = 47k, so
// gain = R13/R12 = 47k/2k = 23.5 on (signal - VREF).
// Sine/triangle: AD9833 DAC output is about 0.60 Vpp = 0.30 Vpk,
// so full scale = 0.30 x 23.5 = 7.05 Vpk.
// Square: the AD9833 square output is much larger (about 1.65 Vpk after
// the AC coupling on this board), so it gets its own constant.
// CALIBRATE: replace each value with (measured BNC peak mV at wiper
// code 0) once the board is on a scope.
constexpr uint32_t FULL_PEAK_MV[] = {7050, 7050, 38775};
constexpr uint16_t MAX_AMP_MV = 5000;   // project spec: 0 to +/-5 V
constexpr uint16_t AMP_STEP_MV = 100;

enum Wave : uint8_t { SINE = 0, TRIANGLE = 1, SQUARE = 2 };
enum Edit : uint8_t { FREQUENCY, AMPLITUDE };
const char* const WAVE_NAME[] = {"SINE", "TRIANGLE", "SQUARE"};
Wave wave = SINE;
Edit edit = FREQUENCY;
uint32_t frequencyHz = 1000;
uint16_t amplitudeMv = 500;
uint8_t stepIndex = 2;
bool outputEnabled = false;   // start with the output OFF
bool displayReady = false, dirty = true;
Adafruit_SSD1306 oled(OLED_WIDTH, OLED_HEIGHT, &Wire, -1);

// AD9833 control bits: B28=1 (full 28-bit freq write in two words),
// RESET=1 holds the DAC at mid-scale, MODE=1 selects triangle,
// OPBITEN=1 + DIV2=1 gives a square wave at the programmed frequency.
constexpr uint16_t DDS_B28 = 0x2000, DDS_RESET = 0x0100;
constexpr uint16_t DDS_TRIANGLE = 0x0002, DDS_SQUARE = 0x0028;

void ddsWrite(uint16_t word) {
  // AD9833 samples data on the falling clock edge, clock idles high.
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE2));
  digitalWrite(DDS_CS, LOW);
  SPI.transfer(uint8_t(word >> 8));
  SPI.transfer(uint8_t(word));
  digitalWrite(DDS_CS, HIGH);
  SPI.endTransaction();
}

uint16_t waveControl() {
  switch (wave) {
    case TRIANGLE: return DDS_TRIANGLE;
    case SQUARE: return DDS_SQUARE;
    default: return 0;
  }
}

void setDdsFrequency(uint32_t hz) {
  // 28-bit tuning word = hz * 2^28 / MCLK, rounded, written LSB then MSB.
  // (Requires B28 = 1 in the control register, which configureOutput()
  // sets and every later control write keeps.)
  uint32_t word = uint32_t(((uint64_t(hz) << 28) + DDS_CLOCK / 2) / DDS_CLOCK);
  ddsWrite(uint16_t(0x4000 | (word & 0x3FFF)));
  ddsWrite(uint16_t(0x4000 | ((word >> 14) & 0x3FFF)));
}

// MCP4151: write volatile wiper 0. Command = address 0, write, 9-bit data.
// PCB WIRING (V2 fix): B terminal = DDS signal, A terminal = 1.65 V ref.
// Code 0   -> wiper at B -> FULL signal (maximum amplitude)
// Code 256 -> wiper at A -> pure 1.65 V -> ZERO amplitude (true mute,
// because the output stage amplifies (signal - 1.65 V))
void setWiper(uint16_t code) {
  if (code > 256) code = 256;
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(POT_CS, LOW);
  SPI.transfer(uint8_t((code >> 8) & 0x01));
  SPI.transfer(uint8_t(code & 0xFF));
  digitalWrite(POT_CS, HIGH);
  SPI.endTransaction();
}

uint16_t targetWiper() {
  if (!outputEnabled || amplitudeMv == 0) return 256;  // muted
  uint32_t full = FULL_PEAK_MV[wave];
  // Fraction of full-scale signal we want, 0..256 counts from the B end.
  uint32_t fromB = (uint32_t(amplitudeMv) * 256 + full / 2) / full;
  if (fromB > 256) fromB = 256;
  return uint16_t(256 - fromB);   // convert to a wiper code (V2 fix)
}

void updateAmplitude() { setWiper(targetWiper()); }

// Waveform/output changes: mute first so the BNC never sees a glitch
// at full amplitude while the DDS mode bits are being changed.
void configureOutput() {
  setWiper(256);   // mute (wiper at the 1.65 V reference)
  ddsWrite(DDS_B28 | DDS_RESET);
  setDdsFrequency(frequencyHz);
  ddsWrite(0xC000); // phase register 0 = zero phase
  if (outputEnabled) {
    ddsWrite(DDS_B28 | waveControl());
    updateAmplitude();
  }
}

// Interrupt-driven quadrature encoder so OLED updates do not lose counts.
volatile int32_t encoderEdges = 0;
volatile uint8_t encoderLast = 0;
const int8_t QUAD[] = {0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0};
void encoderISR() {
  uint8_t now = (digitalRead(ENC_A) << 1) | digitalRead(ENC_B);
  encoderEdges += QUAD[(encoderLast << 2) | now];
  encoderLast = now;
}

struct Button {
  uint8_t pin;
  bool raw = HIGH, stable = HIGH;
  uint32_t changed = 0;
  explicit Button(uint8_t p) : pin(p) {}
  void begin() { pinMode(pin, INPUT_PULLUP); raw = stable = digitalRead(pin); changed = millis(); }
  bool pressed() {   // 25 ms debounce, active-low buttons
    bool state = digitalRead(pin);
    uint32_t now = millis();
    if (state != raw) { raw = state; changed = now; }
    if (raw != stable && now - changed >= 25) {
      stable = raw;
      return stable == LOW;
    }
    return false;
  }
};
Button outButton(BTN_OUT), ampButton(BTN_AMP), freqButton(BTN_FREQ),
       waveButton(BTN_WAVE), encoderButton(ENC_SW);

void handleControls() {
  if (outButton.pressed()) {
    outputEnabled = !outputEnabled;
    configureOutput(); dirty = true;
  }
  if (ampButton.pressed()) { edit = AMPLITUDE; dirty = true; }
  if (freqButton.pressed()) { edit = FREQUENCY; dirty = true; }
  if (waveButton.pressed()) {
    wave = Wave((uint8_t(wave) + 1) % 3);
    configureOutput(); dirty = true;
  }
  if (encoderButton.pressed()) {
    if (edit == FREQUENCY) stepIndex = (stepIndex + 1) % 5;
    else edit = FREQUENCY;
    dirty = true;
  }
  noInterrupts();
  int32_t detents = encoderEdges / ENC_TRANSITIONS;
  encoderEdges -= detents * ENC_TRANSITIONS;
  interrupts();
  detents *= ENC_DIRECTION;
  if (!detents) return;
  if (edit == FREQUENCY) {
    int64_t next = int64_t(frequencyHz) + int64_t(detents) * FREQ_STEPS[stepIndex];
    if (next < MIN_FREQ) next = MIN_FREQ;
    if (next > MAX_FREQ) next = MAX_FREQ;
    frequencyHz = uint32_t(next);
    setDdsFrequency(frequencyHz); // phase keeps running, no reset glitch
  } else {
    int64_t next = int64_t(amplitudeMv) + int64_t(detents) * AMP_STEP_MV;
    if (next < 0) next = 0;
    if (next > MAX_AMP_MV) next = MAX_AMP_MV;
    amplitudeMv = uint16_t(next);
    updateAmplitude();
  }
  dirty = true;
}

void showSettings() {
  if (!displayReady) return;
  oled.clearDisplay(); oled.setTextColor(SSD1306_WHITE); oled.setTextSize(1);
  oled.setCursor(0, 0); oled.print(WAVE_NAME[wave]);
  oled.setCursor(88, 0); oled.print(outputEnabled ? "ON" : "OFF");
  oled.drawFastHLine(0, 10, 128, SSD1306_WHITE);
  oled.setCursor(0, 15); oled.print(edit == FREQUENCY ? "> FREQ" : "  FREQ");
  oled.setCursor(0, 25); oled.setTextSize(2); oled.print(frequencyHz); oled.print("Hz");
  oled.setTextSize(1); oled.setCursor(0, 44);
  oled.print(edit == AMPLITUDE ? "> AMP " : "  AMP ");
  oled.print(amplitudeMv / 1000); oled.print('.'); oled.print((amplitudeMv % 1000) / 100);
  oled.print(" Vpk set");
  oled.setCursor(0, 55); oled.print("Step:");
  if (edit == FREQUENCY) { oled.print(FREQ_STEPS[stepIndex]); oled.print("Hz"); }
  else oled.print("0.1V");
  oled.display();
}

void setup() {
  // Both chip selects idle high before the shared SPI bus is used;
  // the two chips use different SPI modes, set per transaction.
  pinMode(DDS_CS, OUTPUT); digitalWrite(DDS_CS, HIGH);
  pinMode(POT_CS, OUTPUT); digitalWrite(POT_CS, HIGH);
  SPI.setSCK(DDS_SCK); SPI.setTX(DDS_DATA); SPI.begin();
  configureOutput(); // wiper muted and DDS held in reset before anything else

  pinMode(ENC_A, INPUT_PULLUP); pinMode(ENC_B, INPUT_PULLUP);
  encoderLast = (digitalRead(ENC_A) << 1) | digitalRead(ENC_B);
  attachInterrupt(digitalPinToInterrupt(ENC_A), encoderISR, CHANGE);
  attachInterrupt(digitalPinToInterrupt(ENC_B), encoderISR, CHANGE);
  outButton.begin(); ampButton.begin(); freqButton.begin(); waveButton.begin(); encoderButton.begin();

  Wire.setSDA(OLED_SDA); Wire.setSCL(OLED_SCL); Wire.begin();
  Wire.setClock(400000);
  // Probe both common SSD1306 addresses; no halt if the display is absent.
  for (uint8_t address = 0x3C; address <= 0x3D; ++address) {
    Wire.beginTransmission(address);
    if (Wire.endTransmission() == 0) {
      displayReady = oled.begin(SSD1306_SWITCHCAPVCC, address, false, false);
      if (displayReady) break;
    }
  }
  showSettings();
}

void loop() {
  handleControls();
  static uint32_t lastDisplay = 0;
  if (dirty && millis() - lastDisplay >= 60) {
    showSettings(); dirty = false; lastDisplay = millis();
  }
  delay(1);
}
