# 3dPrintMini

Turns a cheap GeekMagic SmallTV-Ultra desk clock into a live status screen for a Bambu Lab printer.

<img src="docs/demo.gif" width="300" alt="A print from start to finish, sped up">

> [!WARNING]
> **Flash at your own risk.** This is only for the **ESP8266 SmallTV-Ultra** (240x240 screen, 4 MB flash).
> Do not flash it on the SmallTV Pro or any other ESP32 device, or on a clone whose board you haven't checked.
> Unsupported devices may stop working. You are responsible for what you flash: the author accepts no
> responsibility for bricked or damaged devices, lost data or failed prints.

## What it does

- Progress, time left, finish time, layers and temperatures
- Animated printer, with the object growing in your actual filament colour
- What the printer is doing ("Heating the bed") and why it stopped ("Filament ran out"), with a pulsing alert
- Clock, date, AMS colours and humidity when idle
- You choose how long finished, failed and cancelled prints stay on screen
- Night dimming, optional login, and it finds the printer again if its IP address changes
- Works over your own network and is read-only: no Bambu account, and it can't control the printer

| Idle | Heating | Printing | Paused |
|---|---|---|---|
| <img src="docs/idle.png" width="180" alt="Idle screen"> | <img src="docs/heating.png" width="180" alt="Heating the bed"> | <img src="docs/printing.png" width="180" alt="Printing"> | <img src="docs/paused.png" width="180" alt="Filament ran out"> |

Screenshots are rendered by the firmware's own drawing code. The object is an illustration, not your real model.

**Printers:** A1 mini, A1, A2L, P1P, P1S, P2S, P3C, X1, X1C, X1E, X2D, H2S, H2D, H2D Pro, H2C, H3C.
Developed with a P1S. The other models are only tested with simulated data.

## Install from the stock firmware

No soldering or opening the case needed.

1. **Check the model.** Open the clock's IP address in a browser. The bottom of the settings page should say `Model: SmallTV-Ultra`.
2. **Save a way back.** Download the matching stock firmware from [GeekMagic](https://github.com/GeekMagicClock/smalltv-ultra) and unzip it.
3. Download [`firmware/3dPrintMini-v7.bin`](firmware/3dPrintMini-v7.bin).
4. Open `http://<clock-ip>/update`, choose the file under **Firmware** (not FileSystem) and press **Update Firmware**. Keep the power on until it restarts.
5. Join the Wi-Fi `3dPrintMini-Setup` (password `3dprintmini`) and open `http://192.168.4.1`.
6. Enter your 2.4 GHz Wi-Fi, and the printer's IP address, LAN access code and serial number. All three are in the printer's own menus.

Change settings later at `http://3dprintmini.local` or the clock's IP address. To update, or to go back to stock, upload the new `.bin` at `/update`.

## If something's wrong

- **Dark screen:** join `3dPrintMini-Setup` anyway and change the backlight option.
- **"No data yet":** check the serial number, then try the printer's Developer Mode.
- **Forgot the login:** start the clock out of Wi-Fi range. After about 40 seconds it opens the setup Wi-Fi, where no login is needed.
- **Won't start after flashing:** you'll need to open the case and use a 3.3 V USB-serial adapter. The USB-C port is power only.

The settings page is plain HTTP and has no login by default, so use it on a network you trust.

## Build

`pio run`, or Arduino IDE with ESP8266 core 3.1.2 (NodeMCU 1.0, 160 MHz, 4MB FS:3MB, MMU "16KB cache + 48KB IRAM and 2nd Heap (shared)").

---

Not affiliated with Bambu Lab or GeekMagic. Text uses [Inter](https://rsms.me/inter/) under the [SIL Open Font License](docs/Inter-OFL.txt).
