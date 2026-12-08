# Drone RF range test (LilyGO T3-S3)

Measures how far away the board can detect the drone's WiFi, and how reliably.
One row is logged per scan (hits and misses) to the board's flash and over USB;
`range_logger.py` turns it into `.csv` + `.xlsx` (Raw / Summary / Chart).

Files:
- `RF_Range_Test/RF_Range_Test.ino` - board sketch
- `range_logger.py` - laptop script (Windows/Mac/Linux)

---

## Part 1 - One-time laptop setup (Windows)

### 1.1 Arduino IDE + ESP32 support
1. Install Arduino IDE 2 from arduino.cc/en/software.
2. File > Preferences > "Additional boards manager URLs", paste:
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json`
3. Tools > Board > Boards Manager > search **esp32** > install **esp32 by Espressif Systems**.
4. Tools > Manage Libraries > search **Adafruit SSD1306** > Install > "Install all"
   (pulls in Adafruit GFX and BusIO).

### 1.2 Python
Open Command Prompt (Windows key, type `cmd`, Enter):

```
winget install -e --id Python.Python.3.13
```

Close cmd, open a new one, then:

```
pip install pyserial openpyxl
```

### 1.3 Download the code

```
mkdir %USERPROFILE%\Downloads\RF_Range_Test
cd %USERPROFILE%\Downloads
curl -L -o range_logger.py https://raw.githubusercontent.com/matthewdeanzeris-code/matt-deanzeris-portfolio/claude/vibrant-ride-ylhpdq/drone-rf-range-test/range_logger.py
curl -L -o RF_Range_Test\RF_Range_Test.ino https://raw.githubusercontent.com/matthewdeanzeris-code/matt-deanzeris-portfolio/claude/vibrant-ride-ylhpdq/drone-rf-range-test/RF_Range_Test/RF_Range_Test.ino
```

---

## Part 2 - Upload the sketch to the board

1. Plug the board in by USB-C.
2. Arduino IDE > File > Open > `Downloads\RF_Range_Test\RF_Range_Test.ino`.
3. Tools menu - set exactly:

   | Setting | Value |
   |---|---|
   | Board | ESP32S3 Dev Module |
   | Port | COM4 (or whatever appears) |
   | **USB CDC On Boot** | **Enabled** (without this, nothing reaches the laptop) |
   | Flash Size | 4MB |
   | Partition Scheme | Huge APP (3MB No OTA/1MB SPIFFS) |

4. Click Upload (arrow). First compile takes a few minutes.
5. If it sits on "Hard resetting via RTS pin..." - that's fine, the upload is done.
6. **Close the Arduino IDE completely.**
7. Unplug the board, wait 3 s, plug back in. OLED should read `RANGE TEST run 0`.

If upload says COM4 is busy: close every Serial Monitor/Plotter, then in cmd
`taskkill /IM esptool.exe /F` and `taskkill /IM arduino-cli.exe /F`, retry.
Still stuck: hold BOOT, tap RST, release BOOT, upload.

---

## Part 3 - Run a test (6 m hover height example)

### Setup in the field
- **Board:** fixed spot, fixed height (~1.5 m on a tripod/post), same orientation
  every test. Don't move it during the test. Nobody stands between board and drone.
- **Drone:** hover at **6 m** at every distance.
- **Distance:** measure along the ground from the board to the point under the drone.
  (Under ~20 m the real slant distance is noticeably longer:
  10 m ground at 6 m height = 11.7 m slant. Above 20 m the difference is <5%.)
- Laptop can stay with the board, or not at all - the board logs to its own flash.

### Start the logger
```
cd %USERPROFILE%\Downloads
python range_logger.py --port COM4 --out test4_air6m
```
It should print the help line (`# d <m> | n <count> | s ...`) within a few seconds.

### Commands - type one per line, Enter after each

| Step | Type | What happens |
|---|---|---|
| 1 | `clear` | Wipes the board's memory. **Only after the previous test is saved.** |
| 2 | `note air_6m` | Labels every row from now on |
| 3 | `d 5` then `s` | Run at 5 m (20 scans). Unlocked scans take ~2.3 s each, so this first one takes ~45 s. Wait for OLED 20/20 |
| 4 | `lock` | Scan only the drone's channel - now scans run every 0.5 s (20 scans = 10 s) |
| 5 | `d 10` then `s` | Wait for 20/20 |
| 6 | repeat | 20, 50, 100, 150, 200, 300, 400, 500 m ... until Hits < ~10/20 |

Watch the **OLED**, not the laptop window - the USB output can freeze mid-test;
the board keeps scanning and saving regardless.

If a long-range run shows sudden strings of MISS while the previous distance was
strong, the drone may have changed channel: `unlock`, redo that distance.

### Save the results
1. Close the cmd window (X).
2. Unplug the board, wait 3 s, plug back in.
3. New cmd window:
   ```
   cd %USERPROFILE%\Downloads
   python range_logger.py --port COM4 --out test4_air6m --dump
   ```
4. Open `Downloads\test4_air6m.xlsx` (`start test4_air6m.xlsx`).

---

## Command reference

| Command | Meaning |
|---|---|
| `d <m>` | set distance (m) |
| `n <count>` | scans per distance (default 20) |
| `i <ms>` | time between scans (default 500 ms; needs `lock` to keep up) |
| `s` / `x` | start / stop a run |
| `note <text>` | label rows (no spaces/commas: `air_6m`, `behind_wall`) |
| `lock` / `unlock` | scan drone's channel only / all channels |
| `dump` | (used by `--dump`) print flash log |
| `clear` | erase flash log |
| `?` | status |

BOOT button = next preset distance (1, 5, 10, 20, 30, 50, 75, 100, 150, 200, 300 m) + start run.

Logger options: `--dump` pull from flash, `--min-run N` keep runs >= N only,
`--from-csv file.csv` rebuild Excel from a CSV.
