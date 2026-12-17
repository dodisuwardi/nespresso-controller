/* ============================================================
   Kontroler Nespresso Inissia D40 - Arduino Pro Mini 5V/16MHz
   Versi 4b: LCD 20x4 I2C + ROTARY ENCODER
   ------------------------------------------------------------
   PERBAIKAN v4b: semua enum/struct dipindah ke atas (sebelum
   fungsi pertama) supaya prototype otomatis Arduino IDE tidak
   error "does not name a type".

   Kendali (1 encoder + push):
     HOME (diam) : putar = ganti program
                   tekan = mulai seduh
                   tahan = buka menu
     HEATING/BREW: tekan = batal
     MENU        : putar = pindah item
                   tekan = masuk/keluar mode ubah nilai
                   (saat ubah) putar = geser nilai
                   tahan = simpan & keluar

   Program: RISTRETTO/ESPRESSO/LUNGO = timer preset (auto-stop)
            MANUAL = hitung-naik, stop pakai tekan (mentok aman)

   Wiring encoder: CLK->D2, DT->D4, SW->D7 (+5V, GND).

   >> PROTEKSI KERAS WAJIB: thermal fuse seri ke heater,
      sekring mains, RCD/ELCB, grounding sasis. <<
   Library: LiquidCrystal_I2C
   ============================================================ */

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <EEPROM.h>
#include <avr/wdt.h>
#include <math.h>
#include <stdlib.h>

LiquidCrystal_I2C lcd(0x27, 20, 4);   // ganti 0x3F kalau perlu

/* ---------------- PIN ---------------- */
const uint8_t PIN_HEATER = 5;
const uint8_t PIN_PUMP   = 6;
const uint8_t PIN_NTC    = A0;
const uint8_t PIN_BUZZER = 3;
const uint8_t PIN_LED_HEATER = 8;   // indikator "heater ON"
const uint8_t PIN_LED_PUMP   = 9;   // indikator "pompa ON"
const uint8_t PIN_LED_IDLE   = 10;  // indikator "IDLE" (kedip cepat = FAULT)
const uint8_t PIN_ENC_A  = 2;     // CLK (PCINT18)
const uint8_t PIN_ENC_B  = 4;     // DT  (PCINT20)
const uint8_t PIN_ENC_SW = 7;     // push
#define USE_BUZZER 1

/* ---------------- SETELAN tetap ---------------- */
const float    READY_MARGIN_C = 1.0;
const float    HYST_C         = 2.0;   // histeresis regulasi heater di sekitar setpoint
const float    MAX_TEMP_C     = 115.0;
const float    FLOOR_DROP_C   = 30.0;
const uint32_t HEATUP_TIMEOUT = 90000UL;
const uint16_t BREW_GRACE_MS  = 3000;
const uint16_t DEBOUNCE_MS    = 30;
const uint16_t LONG_MS        = 800;
#define ENC_DIV 4                 // quarter-step per detent (ganti 2 kalau lompat 2)

/* ---------------- NTC kalibrasi 2 titik ---------------- */
const float NTC_RSER = 10000.0;
const float ADC_MAX  = 1023.0;
const float CAL_T1_C = 27.0;  const float CAL_R1 = 96700.0;
const float CAL_T2_C = 92.0;  const float CAL_R2 = 9000.0;   // <- UPDATE stlh ukur panas
float gBeta, gR0, gT0K;

/* ============================================================
   TIPE & STRUCT  -- harus di atas SEMUA fungsi
   ============================================================ */
struct Cfg {
  uint8_t magic, setpoint, tRistretto, tEspresso, tLungo, manualMax;
};
enum BtnEv { EV_NONE, EV_CLICK, EV_LONG };
enum Prog  { P_RISTRETTO, P_ESPRESSO, P_LUNGO, P_MANUAL };
enum State { ST_IDLE, ST_HEATING, ST_BREW, ST_FAULT };
enum Ui    { UI_HOME, UI_MENU };
struct Note { uint16_t f; uint16_t ms; };   // f = 0 berarti jeda diam

/* ---------------- GLOBAL ---------------- */
Cfg   cfg;
float setpointC = 92.0;

const char* progName[] = { "RISTRETTO", "ESPRESSO", "LUNGO", "MANUAL" };
Prog selProg = P_ESPRESSO, pendingProg = P_ESPRESSO;

State state = ST_IDLE;
Ui    ui = UI_HOME;
bool  menuEditing = false;

float    tempC = 25.0;
uint32_t brewStart = 0, heatStart = 0, brewTargetMs = 0;
bool     manualMode = false;
uint8_t  menuIdx = 0;
const uint8_t MENU_N = 5;
const char* menuName[] = { "Suhu seduh", "Durasi Ristretto", "Durasi Espresso",
                           "Durasi Lungo", "Manual maks" };
bool dirtyLcd = true;

/* encoder */
volatile uint8_t encPrev = 0;
volatile int16_t encQuarter = 0;
const int8_t QDEC[16] = { 0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0 };

/* push button (sw encoder) */
bool swStable = HIGH, swLast = HIGH, swLongSent = false;
uint32_t swEdge = 0, swDown = 0;

char lbuf[24], vbuf[14];

/* ---- nada buzzer (butuh buzzer PASIF/piezo, bukan buzzer aktif DC) ---- */
const Note MEL_BOOT[]  = { {1500, 70}, {2200, 110} };                       // nyala
const Note MEL_READY[] = { {1760, 70}, {0, 40}, {2600, 120} };             // suhu siap / mulai seduh (naik)
const Note MEL_DONE[]  = { {2600, 80}, {0, 40}, {1760, 140} };             // seduh selesai (turun)
const Note MEL_FAULT[] = { {1200,140}, {0,80}, {1200,140}, {0,80}, {1200,200} }; // alarm (3x rendah)
const Note* mel = NULL;
uint8_t  melN = 0, melI = 0;
uint32_t melT = 0;

/* ============================================================
   FUNGSI
   ============================================================ */
void loadCfg() {
  EEPROM.get(0, cfg);
  if (cfg.magic != 0xA5) {
    cfg.magic = 0xA5; cfg.setpoint = 92;
    cfg.tRistretto = 15; cfg.tEspresso = 25; cfg.tLungo = 40; cfg.manualMax = 60;
    EEPROM.put(0, cfg);
  }
  setpointC = cfg.setpoint;
}
void saveCfg() { cfg.magic = 0xA5; EEPROM.put(0, cfg); }

void initNtc() {
  float t1 = CAL_T1_C + 273.15, t2 = CAL_T2_C + 273.15;
  gBeta = log(CAL_R1 / CAL_R2) / (1.0 / t1 - 1.0 / t2);
  gR0 = CAL_R1; gT0K = t1;
}
float readTempC() {
  uint16_t acc = 0;
  for (uint8_t i = 0; i < 16; i++) acc += analogRead(PIN_NTC);
  float adc = acc / 16.0;
  if (adc < 3)    return 999.0;
  if (adc > 1020) return -99.0;
  float rntc = NTC_RSER * (ADC_MAX / adc - 1.0);
  float tK = 1.0 / (1.0 / gT0K + (1.0 / gBeta) * log(rntc / gR0));
  return tK - 273.15;
}

/* encoder */
void encUpdate() {
  uint8_t s = (digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B);
  encPrev = ((encPrev << 2) | s) & 0x0F;
  encQuarter += QDEC[encPrev];
}
ISR(PCINT2_vect) { encUpdate(); }

int8_t encDetents() {
  int16_t q;
  noInterrupts(); q = encQuarter; interrupts();
  int8_t d = q / ENC_DIV;
  if (d != 0) { noInterrupts(); encQuarter -= (int16_t)d * ENC_DIV; interrupts(); }
  return d;
}

/* push */
BtnEv swUpdate() {
  bool raw = digitalRead(PIN_ENC_SW);
  if (raw != swLast) { swLast = raw; swEdge = millis(); }
  if (millis() - swEdge < DEBOUNCE_MS) return EV_NONE;
  BtnEv ev = EV_NONE;
  if (raw != swStable) {
    swStable = raw;
    if (swStable == LOW) { swDown = millis(); swLongSent = false; }
    else if (!swLongSent)  ev = EV_CLICK;
  } else if (swStable == LOW && !swLongSent && millis() - swDown >= LONG_MS) {
    swLongSent = true; ev = EV_LONG;
  }
  return ev;
}

uint8_t progSeconds(Prog p) {
  switch (p) {
    case P_RISTRETTO: return cfg.tRistretto;
    case P_ESPRESSO:  return cfg.tEspresso;
    case P_LUNGO:     return cfg.tLungo;
    default:          return 0;
  }
}

/* pemutar nada non-blocking */
void playMel(const Note* m, uint8_t n) {
  mel = m; melN = n; melI = 0; melT = millis();
  if (m[0].f) tone(PIN_BUZZER, m[0].f, m[0].ms); else noTone(PIN_BUZZER);
}
void updateBuzzer() {
  if (!mel) return;
  if (millis() - melT < mel[melI].ms) return;        // nada sekarang belum selesai
  if (++melI >= melN) { mel = NULL; return; }         // habis
  melT = millis();
  if (mel[melI].f) tone(PIN_BUZZER, mel[melI].f, mel[melI].ms); else noTone(PIN_BUZZER);
}
bool tempReady() { return tempC >= (setpointC - READY_MARGIN_C); }
uint8_t clampU(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* transisi */
void goIdle()    { state = ST_IDLE;    dirtyLcd = true; }
void goHeating() { state = ST_HEATING; heatStart = millis(); dirtyLcd = true; }
void goBrew() {
  manualMode   = (pendingProg == P_MANUAL);
  brewTargetMs = manualMode ? 0 : (uint32_t)progSeconds(pendingProg) * 1000UL;
  brewStart = millis(); state = ST_BREW; playMel(MEL_READY, 3); dirtyLcd = true;
}
void onPress() {
  if (state == ST_FAULT) return;
  if (state == ST_IDLE) { pendingProg = selProg; tempReady() ? goBrew() : goHeating(); }
  else goIdle();
}

void menuAdjust(int d) {
  switch (menuIdx) {
    case 0: cfg.setpoint   = clampU(cfg.setpoint   + d, 80, 100); setpointC = cfg.setpoint; break;
    case 1: cfg.tRistretto = clampU(cfg.tRistretto + d, 5, 60);  break;
    case 2: cfg.tEspresso  = clampU(cfg.tEspresso  + d, 5, 60);  break;
    case 3: cfg.tLungo     = clampU(cfg.tLungo     + d, 5, 90);  break;
    case 4: cfg.manualMax  = clampU(cfg.manualMax  + d, 10, 90); break;
  }
}

/* LCD */
void lcdRow(uint8_t r, const char* s) {
  lcd.setCursor(0, r);
  uint8_t i = 0;
  for (; s[i] && i < 20; i++) lcd.write(s[i]);
  for (; i < 20; i++) lcd.write(' ');
}
void renderHome() {
  int t10 = (int)lround(tempC * 10);
  snprintf(lbuf, sizeof lbuf, "Nespresso  %3d.%d%cC", t10 / 10, abs(t10 % 10), 0xDF);
  lcdRow(0, lbuf);

  if (state == ST_FAULT) {
    lcdRow(1, "*** FAULT ***");
    lcdRow(2, "Sensor/suhu bermslh");
    lcdRow(3, "Matikan & nyalakan");
    return;
  }
  snprintf(lbuf, sizeof lbuf, "Mode: %s", progName[selProg]); lcdRow(1, lbuf);

  if (state == ST_HEATING) {
    lcdRow(2, "Memanaskan...");
    snprintf(lbuf, sizeof lbuf, "Suhu %d/%d%cC", (int)tempC, (int)setpointC, 0xDF); lcdRow(3, lbuf);
  } else if (state == ST_BREW) {
    uint32_t el = (millis() - brewStart) / 1000;
    if (manualMode) {
      snprintf(lbuf, sizeof lbuf, "MANUAL  %lu:%02lu", (unsigned long)(el / 60), (unsigned long)(el % 60));
      lcdRow(2, lbuf); lcdRow(3, "Tekan = stop");
    } else {
      uint32_t tgt = brewTargetMs / 1000;
      snprintf(lbuf, sizeof lbuf, "Seduh %lu/%lu d", (unsigned long)el, (unsigned long)tgt); lcdRow(2, lbuf);
      uint8_t n = tgt ? (uint8_t)((el * 14) / tgt) : 0; if (n > 14) n = 14;
      lbuf[0] = '['; for (uint8_t i = 0; i < 14; i++) lbuf[1 + i] = (i < n) ? (char)0xFF : ' ';
      lbuf[15] = ']'; lbuf[16] = 0; lcdRow(3, lbuf);
    }
  } else {                                       // IDLE
    if (selProg == P_MANUAL) lcdRow(2, "Durasi: manual");
    else { snprintf(lbuf, sizeof lbuf, "Durasi: %d detik", progSeconds(selProg)); lcdRow(2, lbuf); }
    lcdRow(3, "Tekan=seduh Tahan=menu");
  }
}
void renderMenu() {
  snprintf(lbuf, sizeof lbuf, "== PENGATURAN %d/%d", menuIdx + 1, MENU_N); lcdRow(0, lbuf);
  lcdRow(1, menuName[menuIdx]);
  if (menuIdx == 0) snprintf(vbuf, sizeof vbuf, "%d %cC", cfg.setpoint, 0xDF);
  else {
    uint8_t v = (menuIdx == 1) ? cfg.tRistretto : (menuIdx == 2) ? cfg.tEspresso
              : (menuIdx == 3) ? cfg.tLungo : cfg.manualMax;
    snprintf(vbuf, sizeof vbuf, "%d detik", v);
  }
  if (menuEditing) {
    snprintf(lbuf, sizeof lbuf, " > %s <", vbuf); lcdRow(2, lbuf);
    lcdRow(3, "Putar nilai Tekan OK");
  } else {
    snprintf(lbuf, sizeof lbuf, "   %s", vbuf); lcdRow(2, lbuf);
    lcdRow(3, "Tekan ubah Tahan klr");
  }
}

/* ---------------- SETUP ---------------- */
void setup() {
  pinMode(PIN_HEATER, OUTPUT); digitalWrite(PIN_HEATER, LOW);
  pinMode(PIN_PUMP,   OUTPUT); digitalWrite(PIN_PUMP,   LOW);
  pinMode(PIN_LED_HEATER, OUTPUT); digitalWrite(PIN_LED_HEATER, LOW);
  pinMode(PIN_LED_PUMP,   OUTPUT); digitalWrite(PIN_LED_PUMP,   LOW);
  pinMode(PIN_LED_IDLE,   OUTPUT); digitalWrite(PIN_LED_IDLE,   LOW);
  pinMode(PIN_ENC_A,  INPUT_PULLUP);
  pinMode(PIN_ENC_B,  INPUT_PULLUP);
  pinMode(PIN_ENC_SW, INPUT_PULLUP);

  encPrev = (digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B);
  PCICR  |= (1 << PCIE2);
  PCMSK2 |= (1 << PCINT18) | (1 << PCINT20);   // D2, D4

  Serial.begin(115200);
  lcd.init(); lcd.backlight();
  lcd.setCursor(0, 0); lcd.print(F("Nespresso v4"));
  lcd.setCursor(0, 1); lcd.print(F("encoder ready"));

  loadCfg();
  initNtc();
  tempC = readTempC();
  delay(600);
  lcd.clear();
  playMel(MEL_BOOT, 2);          // nada nyala
  wdt_enable(WDTO_2S);
}

/* ---------------- LOOP ---------------- */
void loop() {
  wdt_reset();
  updateBuzzer();                 // jalankan melodi non-blocking
  tempC = readTempC();

  if (tempC <= -20.0 || tempC >= 200.0 || tempC >= MAX_TEMP_C) {
    if (state != ST_FAULT) { playMel(MEL_FAULT, 5); dirtyLcd = true; }
    state = ST_FAULT;
  }

  int8_t d = encDetents();
  BtnEv ev = swUpdate();

  if (ui == UI_HOME) {
    if (state == ST_IDLE) {
      if (d != 0) { int p = ((int)selProg + d) % 4; while (p < 0) p += 4; selProg = (Prog)p; dirtyLcd = true; }
      if (ev == EV_CLICK) onPress();
      if (ev == EV_LONG)  { ui = UI_MENU; menuIdx = 0; menuEditing = false; lcd.clear(); dirtyLcd = true; }
    } else {
      if (ev == EV_CLICK) onPress();             // batal
    }
  } else {                                       // UI_MENU
    if (!menuEditing) {
      if (d != 0) { int m = ((int)menuIdx + d) % MENU_N; while (m < 0) m += MENU_N; menuIdx = m; dirtyLcd = true; }
      if (ev == EV_CLICK) { menuEditing = true; dirtyLcd = true; }
      if (ev == EV_LONG)  { saveCfg(); ui = UI_HOME; lcd.clear(); dirtyLcd = true; }
    } else {
      if (d != 0) { menuAdjust(d); dirtyLcd = true; }
      if (ev == EV_CLICK) { menuEditing = false; dirtyLcd = true; }
      if (ev == EV_LONG)  { saveCfg(); ui = UI_HOME; lcd.clear(); dirtyLcd = true; }
    }
  }

  /* logika state */
  if (state == ST_HEATING) {
    if (tempReady()) goBrew();
    else if (millis() - heatStart > HEATUP_TIMEOUT) { playMel(MEL_FAULT, 5); state = ST_FAULT; dirtyLcd = true; }
  } else if (state == ST_BREW) {
    uint32_t el = millis() - brewStart;
    if (manualMode) { if (el >= (uint32_t)cfg.manualMax * 1000UL) { playMel(MEL_DONE, 3); goIdle(); } }
    else            { if (el >= brewTargetMs)                     { playMel(MEL_DONE, 3); goIdle(); } }
    if (state == ST_BREW && el > BREW_GRACE_MS && tempC < setpointC - FLOOR_DROP_C) goIdle();
  }

  /* output: heater DIREGULASI histeresis di sekitar setpoint */
  static bool heaterReg = false;
  if (state == ST_HEATING || state == ST_BREW) {
    if (tempC <= setpointC - HYST_C) heaterReg = true;    // di bawah band -> nyala
    else if (tempC >= setpointC)     heaterReg = false;   // suhu tercapai -> MATI
    // di antara band: pertahankan (histeresis)
  } else {
    heaterReg = false;                                    // IDLE / FAULT -> mati
  }
  bool heater = heaterReg && (tempC < MAX_TEMP_C);        // + pengaman keras
  bool pump = (state == ST_BREW);
  digitalWrite(PIN_HEATER, heater ? HIGH : LOW);
  digitalWrite(PIN_PUMP,   pump   ? HIGH : LOW);

  /* LED indikator: heater / pompa / idle */
  digitalWrite(PIN_LED_HEATER, heater ? HIGH : LOW);
  digitalWrite(PIN_LED_PUMP,   pump   ? HIGH : LOW);
  if (state == ST_FAULT)
    digitalWrite(PIN_LED_IDLE, (millis() % 200 < 100) ? HIGH : LOW); // kedip = FAULT
  else
    digitalWrite(PIN_LED_IDLE, (state == ST_IDLE) ? HIGH : LOW);

  /* LCD refresh */
  static uint32_t tLcd = 0;
  if (dirtyLcd || millis() - tLcd >= 250) {
    tLcd = millis(); dirtyLcd = false;
    (ui == UI_MENU) ? renderMenu() : renderHome();
  }
}
