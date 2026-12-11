# Zegar Wi-Fi / NTP z ramką na zdjęcia — ESP32-S3 (Sunton 7" 800×480)
# Wi-Fi / NTP Digital Clock & Photo Frame — ESP32-S3 (Sunton 7" 800×480)


# ---
![Screenshot](/PICTURES/01.jpg) 
![Screenshot](/PICTURES/02.jpg) 
---

> ### ⚡ 1-Click Web Flasher / Szybkie wgrywanie przez przeglądarkę
> 👉 **[Launch Web Flasher (Chrome / Edge)](https://wegi1.github.io/ESP32S3-SUNTON7-CLOCK-ESP-IDF/)** — Flash your **ESP32-S3** board directly via USB without compiling!  
> 👉 **[Otwórz Web Flasher (Chrome / Edge)](https://wegi1.github.io/ESP32S3-SUNTON7-CLOCK-ESP-IDF/)** — Wgraj gotowy firmware na płytkę **ESP32-S3** bezpośrednio przez USB bez kompilacji!


[🇵🇱 Wersja polska](#-wersja-polska) | [🇬🇧 English version](#-english-version)

---

## 🇵🇱 Wersja polska

Wielowątkowy zegar biurkowy z funkcją ramki cyfrowej, stacji pogodowej, rysownika (Paint) oraz dema 3D, napisany w **ESP-IDF v5.5.3** (FreeRTOS) na płytkę **Sunton ESP32-S3 7" (800×480, RGB 16-bit)** z zewnętrznym układem czasu rzeczywistego **DS3231** oraz dotykiem pojemnościowym **GT911**.

### Główne funkcje

* **Ekran główny zegara (800×480):**
  * Duży zegar cyfrowy (godziny, minuty, pulsujący co 500 ms dwukropek, sekundy), nazwa dnia tygodnia oraz pełna data (`RRRR-MM-DD`).
  * Aktualna temperatura zewnętrzna pobierana z sieci (zmiana koloru ramki i czcionki na cyjan przy temperaturze `<= 1.1 °C`).
  * Ikony statusu **Wi-Fi**, synchronizacji **NTP** oraz stanu baterii podtrzymującej **DS3231**.
* **Szybka ręczna edycja czasu i daty z ekranu głównego:**
  * Dotknięcie **godzin**, **minut**, **roku**, **miesiąca** lub **dnia** otwiera pełnoekranowy edytor z przyciskami `-` / `+` (z obsługą szybkiej repetycji przy przytrzymaniu) oraz automatycznym zapisem do systemowego RTC i układu **DS3231**.
  * Dotknięcie **sekund** natychmiast ustawia sekundy na `59` w DS3231 i synchronizuje zegar systemowy.
* **Harmonogramy i zadania w tle (FreeRTOS):**
  * Automatyczna zmiana jasności podświetlenia PWM (8-bit, 5 kHz): tryb dzienny (`06:00–19:59`) i nocny (`20:00–05:59`) zapisywane w pamięci **NVS**.
  * Pobieranie pogody dokładnie co pełne 10 minut (`:00`, `:10`, `:20`, `:30`, `:40`, `:50`) bez dryfu czasowego.
  * Synchronizacja zegara wewnętrznego z DS3231 co 4 godziny oraz cykliczna synchronizacja **NTP** raz na dobę (lub co 4 godziny w razie błędu połączenia).
* **Menu główne (dotknięcie nazwy dnia tygodnia):**
  * **NTP:** ręczna synchronizacja czasu NTP, ręczny odczyt temperatury, przełączanie lokalizacji pogody oraz strefy czasowej (`TZ`) zapisywanych w NVS.
  * **DEMO:** animacja 3D *Vector Dots Ball*.
  * **PAINT:** prosty edytor rysunkowy z wyborem 7 kolorów, 3 grubości pędzla i czyszczeniem ekranu.
  * **SLIDE:** konfiguracja pokazu slajdów ze SPIFFS (`/spiffs/FOTO1.jpg` ... `FOTOn.jpg`) — włącznik `AUTO SLIDE`, liczba zdjęć, interwał czasowy (`5–60 min`), ręczny przegląd zdjęć oraz płynne przejścia PWM (*fade-in / fade-out*) przerywane dotykiem.
  * **WiFi:** uruchomienie portalu konfiguracyjnego SoftAP (`ESP32-CLOCK-SETUP` pod adresem `http://192.168.4.1`) do zapisu danych sieci w `/spiffs/prefs.ini`.
  * **OTA!:** bezprzewodowa aktualizacja oprogramowania przez przeglądarkę w trybie routera (**STA**) lub własnego punktu dostępowego (**AP**: `ESP32-OTA-UPDATE`, `http://192.168.4.4`).

### Sprzęt i mapowanie pinów

| Komponent | Interfejs / Szczegóły | Piny ESP32-S3 |
| :--- | :--- | :--- |
| **Wyświetlacz LCD 7"** | RGB 16-bit (RGB565), 800×480, podwójne buforowanie w PSRAM + VSYNC | `HSYNC=39`, `VSYNC=40`, `DE=41`, `PCLK=42`, `R0..R4=14,21,47,48,45`, `G0..G5=9,46,3,8,16,1`, `B0..B4=15,7,6,5,4` |
| **Podświetlenie LCD** | LEDC PWM 8-bit, 5 kHz | `GPIO 2` |
| **Dotyk GT911** | `I2C_NUM_0` (400 kHz), współdzielony przez *I2C Gatekeeper* | `SDA=19`, `SCL=20` |
| **Zegar RTC DS3231** | `I2C_NUM_1` (100 kHz), współdzielony przez *I2C Gatekeeper* | `SDA=17`, `SCL=18` |

### Wymagania dla zdjęć (SPIFFS)

* **Nazwy plików:** `/spiffs/FOTO1.jpg`, `/spiffs/FOTO2.jpg`, ... (kolejne numery od `1`, wielkie litery są wymagane).
* **Rozdzielczość i kodowanie:** dokładnie **800×480 px**, standardowy **Baseline JPEG** (bez trybu *Progressive*).
* **Maksymalny rozmiar pliku:** `1 MB` na pojedyncze zdjęcie.

### Mapa stref dotyku na ekranie głównym (800×480)

* **Lewa góra (`X: 0..365, Y: 0..275`):** edycja **godzin**
* **Prawa góra (`X: 430..799, Y: 0..275`):** edycja **minut**
* **Środek lewo — sekundy (`X: 0..120, Y: 285..385`):** szybkie ustawienie sekund na `59`
* **Środek prawo — dzień tygodnia i ikony (`X: 130..799, Y: 285..385`):** wejście do **Menu głównego** (`NTP / DEMO / PAINT / SLIDE / WiFi / OTA!`)
* **Dół lewo (`X: 0..195, Y: 390..479`):** edycja **roku**
* **Dół środek-lewo (`X: 200..335, Y: 390..479`):** edycja **miesiąca**
* **Dół środek-prawo (`X: 340..535, Y: 390..479`):** edycja **dnia**
* **Prawy dolny róg — ramka temperatury (`X: 545..799, Y: 390..479`):** ustawienia jasności **SET LIGHT** (dzień / noc)

---

## 🇬🇧 English version

A multithreaded desk clock featuring a digital photo frame, weather station, drawing pad (Paint), and 3D demo, built with **ESP-IDF v5.5.3** (FreeRTOS) for the **Sunton ESP32-S3 7" (800×480, 16-bit RGB)** board with an external **DS3231** real-time clock and **GT911** capacitive touch controller.

### Key Features

* **Main Clock Screen (800×480):**
  * Large digital clock (hours, minutes, 500 ms blinking colon, seconds), weekday name, and full date (`YYYY-MM-DD`).
  * Live outdoor temperature fetched online (frame and font automatically turn cyan when temperature is `<= 1.1 °C`).
  * Status icons for **Wi-Fi**, **NTP** synchronization, and **DS3231** backup battery level.
* **Quick On-Screen Time & Date Editing:**
  * Tapping **hours**, **minutes**, **year**, **month**, or **day** opens a full-screen `-` / `+` number editor (with fast auto-repeat on hold) that saves directly to both the system RTC and the **DS3231** chip.
  * Tapping **seconds** immediately sets seconds to `59` in the DS3231 and resynchronizes the system clock.
* **Background Tasks & Schedules (FreeRTOS):**
  * Automatic PWM backlight brightness schedule (8-bit, 5 kHz): daytime (`06:00–19:59`) and nighttime (`20:00–05:59`) levels stored in **NVS**.
  * Drift-free weather updates triggered strictly every 10 minutes (`:00`, `:10`, `:20`, `:30`, `:40`, `:50`).
  * Internal RTC resynchronization from DS3231 every 4 hours, plus daily **NTP** sync (with a 4-hour retry fallback on failure).
* **Main Menu (tap the weekday name):**
  * **NTP:** manual NTP time sync, manual weather fetch, and cycling weather location & timezone (`TZ`) presets saved in NVS.
  * **DEMO:** 3D *Vector Dots Ball* animation.
  * **PAINT:** touchscreen drawing canvas with 7 colors, 3 brush sizes, and screen clear.
  * **SLIDE:** SPIFFS photo slideshow settings (`/spiffs/FOTO1.jpg` ... `FOTOn.jpg`) — `AUTO SLIDE` toggle, photo count, interval (`5–60 min`), manual gallery viewer, and smooth touch-interruptible PWM *fade-in / fade-out* transitions.
  * **WiFi:** launches a SoftAP captive configuration portal (`ESP32-CLOCK-SETUP` at `http://192.168.4.1`) to store credentials in `/spiffs/prefs.ini`.
  * **OTA!:** browser-based Over-The-Air firmware updates via home router (**STA**) or standalone access point (**AP**: `ESP32-OTA-UPDATE`, `http://192.168.4.4`).

### Hardware & Pinout

| Component | Interface / Details | ESP32-S3 Pins |
| :--- | :--- | :--- |
| **7" LCD Display** | 16-bit RGB (RGB565), 800×480, PSRAM double-buffering + VSYNC | `HSYNC=39`, `VSYNC=40`, `DE=41`, `PCLK=42`, `R0..R4=14,21,47,48,45`, `G0..G5=9,46,3,8,16,1`, `B0..B4=15,7,6,5,4` |
| **LCD Backlight** | LEDC PWM 8-bit, 5 kHz | `GPIO 2` |
| **GT911 Touch** | `I2C_NUM_0` (400 kHz), thread-safe via *I2C Gatekeeper* | `SDA=19`, `SCL=20` |
| **DS3231 RTC** | `I2C_NUM_1` (100 kHz), thread-safe via *I2C Gatekeeper* | `SDA=17`, `SCL=18` |

### Photo Requirements (SPIFFS)

* **Filenames:** `/spiffs/FOTO1.jpg`, `/spiffs/FOTO2.jpg`, ... (sequential numbering starting at `1`, uppercase required).
* **Resolution & Encoding:** strictly **800×480 px**, standard **Baseline JPEG** (non-progressive).
* **Max File Size:** `1 MB` per image.

### Main Screen Touch Zones (800×480)

* **Top-Left (`X: 0..365, Y: 0..275`):** edit **hours**
* **Top-Right (`X: 430..799, Y: 0..275`):** edit **minutes**
* **Middle-Left — Seconds (`X: 0..120, Y: 285..385`):** quick-set seconds to `59`
* **Middle-Right — Weekday & Icons (`X: 130..799, Y: 285..385`):** open **Main Menu** (`NTP / DEMO / PAINT / SLIDE / WiFi / OTA!`)
* **Bottom-Left (`X: 0..195, Y: 390..479`):** edit **year**
* **Bottom Center-Left (`X: 200..335, Y: 390..479`):** edit **month**
* **Bottom Center-Right (`X: 340..535, Y: 390..479`):** edit **day**
* **Bottom-Right — Temperature Box (`X: 545..799, Y: 390..479`):** open **SET LIGHT** brightness menu (day / night)
