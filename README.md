[README.md](https://github.com/user-attachments/files/36477613/README.md)
# Nespresso Controller

Pengganti kontrol board mesin kopi **Nespresso Inissia D40** (DeLonghi EN80) yang mati total, dibangun dari nol. Mengendalikan dua beban: **elemen pemanas (thermoblock)** dan **pompa air (Ulka)**, dengan prinsip _brew-on-demand_ — heater hanya menyala saat dipanggil, dan pompa baru boleh jalan setelah suhu seduh tercapai (interlock).

Ada dua versi firmware:

| Versi | MCU | Tampilan | Input | Folder |
|-------|-----|----------|-------|--------|
| AVR  | Arduino Pro Mini 5V/16MHz | LCD 20x4 I2C + 3 LED | Rotary encoder | `avr/` |
| ESP32 | ESP32 DevKit 3.3V | TFT 3.5" ILI9488 (gauge + menu) | Touchscreen (XPT2046) | `esp32/` |

## Hardware inti

- **Elemen heater**: ~50 Ω (~1100 W @ 230V), resistif, dipakai ulang dari mesin.
- **Saklar heater**: triac **BTA412Y** (12A, TO-220 tab terisolasi) di-drive opto-triac **MOC3041** (zero-cross).
- **Pompa**: Ulka vibrasi AC, lewat **SSR zero-cross**.
- **Sensor suhu**: NTC 100k bawaan thermoblock (terukur 96.7 kΩ @ 27°C), pembagi resistor seri 10 kΩ.
- **PSU**: HLK-PM05 (230V → 5V terisolasi).
- **Buzzer**: tipe **pasif/piezo** (bukan buzzer aktif DC), supaya nada melodi bisa dibunyikan.

## Fitur firmware

- Program preset **Ristretto / Espresso / Lungo** (timer, auto-stop) + mode **Manual** (hitung-naik).
- Regulasi heater **histeresis** di sekitar setpoint.
- **Interlock**: pompa hanya jalan saat suhu seduh tercapai.
- Pengaturan tersimpan di **EEPROM** (AVR) / **NVS** (ESP32): suhu seduh & durasi tiap program.
- Proteksi: cutoff suhu maks 115°C, deteksi NTC putus/short, timeout pemanasan, watchdog (AVR).
- Nada buzzer berbeda per kejadian (nyala / mulai seduh / selesai / fault).

## ⚠️ Keselamatan (WAJIB)

Rangkaian bekerja pada **230V AC** dan memanaskan air — risiko setrum dan kebakaran.

- **Thermal fuse 167°C bawaan tetap dipasang SERI dengan heater.** Kalau MCU hang, proteksi termal mekanis inilah penyelamatnya.
- Pasang **fuse mains** dan **RCD/ELCB** di hulu.
- **Grounding sasis** ke PE.
- Kurung sisi 230V dalam enclosure, beri jarak aman dari sisi tegangan rendah.

## Catatan versi ESP32 (3.3V)

- Resistor LED MOC3041 jadi **~150 Ω** (bukan 220 Ω).
- Pembagi NTC ke **3.3V** → **wajib kalibrasi ulang** (`CAL_R2`/`CAL_T2_C` lewat ADC ESP32).
- Trigger SSR pompa 3.3V bisa marginal; bila tak nyala, tambahkan buffer transistor NPN dari 5V.
- Butuh library **TFT_eSPI**; salin `esp32/nespresso_esp32/Setup_Nespresso_ILI9488.h` ke `libraries/TFT_eSPI/User_Setups/` dan daftarkan di `User_Setup_Select.h`.

## Kalibrasi NTC

Model 2 titik, Beta dihitung otomatis. Titik dingin sudah terisi (27°C / 96.7 kΩ). Untuk akurasi, ukur satu titik panas (celup NTC ke air bersuhu diketahui), isi `CAL_T2_C` dan `CAL_R2`, kompilasi ulang.

---

Proyek pribadi — restorasi mesin Nespresso Inissia D40.
