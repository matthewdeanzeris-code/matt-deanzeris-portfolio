// RF range test for the drone WiFi detector (LilyGO T3-S3)
//
// Scans repeatedly for the drone's SSID at a set distance and logs one CSV
// row per scan -- INCLUDING misses -- so you get a detection rate and RSSI
// spread at every distance, not just "it saw it once".
//
// Every row is:
//   1. printed to Serial with a "DATA," prefix (range_logger.py captures it)
//   2. appended to /rangelog.csv on flash (survives power-off, for untethered tests)
//
// Serial commands (115200 baud, newline line ending):
//   d <m>      set distance in meters        e.g.  d 25
//   n <count>  scans per distance point      e.g.  n 20  (default 20)
//   i <ms>     time between scan starts      e.g.  i 500 (default 500 ms)
//   s          start a run at the current distance
//   x          stop the current run
//   note <txt> tag following rows            e.g.  note los_open_field
//   lock       scan only the drone's last-seen channel (much faster scans)
//   unlock     scan all channels
//   dump       print the on-flash log (LOG, lines between LOGSTART/LOGEND)
//   clear      erase the on-flash log
//   ?          help
//
// BOOT button (GPIO0): press = move to the next preset distance and start a run.
// Useful in the field with no laptop.

#include <WiFi.h>
#include <Wire.h>
#include <FS.h>
#include <LittleFS.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ---- Pins (LilyGO T3-S3) ----
const int BOARD_LED = 37;
const int BOOT_BTN  = 0;
const int I2C_SDA   = 18;
const int I2C_SCL   = 17;

Adafruit_SSD1306 display(128, 64, &Wire, -1);

// ---- Target ----
const char* DRONE_NAME_PART = "X69DRONE";   // same match rule as the main sketch
const int   NEAR_RSSI       = -50;          // same "close" cutoff as the main sketch

// ---- Test settings ----
const int   DEFAULT_SAMPLES   = 20;    // scans per distance point
const int   MS_PER_CHANNEL    = 120;   // same dwell as the main sketch
const int   DEFAULT_INTERVAL_MS = 500; // one scan every 0.5 s (needs "lock": an all-channel scan takes ~2.3 s)
const float PRESET_DIST_M[]   = {1, 5, 10, 20, 30, 50, 75, 100, 150, 200, 300};
const int   NUM_PRESETS       = sizeof(PRESET_DIST_M) / sizeof(PRESET_DIST_M[0]);
const char* LOG_PATH          = "/rangelog.csv";
const char* CSV_HEADER =
  "run,sample,millis,distance_m,note,detected,rssi_dbm,channel,bssid,ssid,scan_ms,channel_locked,networks_seen";

// ---- State ----
float distanceM    = 0;
int   samplesPerPt = DEFAULT_SAMPLES;
int   presetIdx    = -1;
int   runNumber    = 0;
int   sampleNum    = 0;
bool  running      = false;
int   scanIntervalMs = DEFAULT_INTERVAL_MS;
unsigned long lastScanStart = 0;
bool  lockChannel  = false;
int   lockedChan   = 0;
String note        = "";

// Last result (for display)
bool lastDetected = false;
int  lastRssi     = -127;
int  hits         = 0;

bool fsOk = false;

// ---------------------------------------------------------------------------

void logRow(const String& row) {
  Serial.print("DATA,");
  Serial.println(row);
  if (fsOk) {
    File f = LittleFS.open(LOG_PATH, FILE_APPEND);
    if (f) { f.println(row); f.close(); }
  }
}

String csvSafe(String s) {
  s.replace(",", "_");
  s.replace("\"", "'");
  return s;
}

void doScan() {
  unsigned long t0 = millis();
  uint8_t chan = (lockChannel && lockedChan > 0) ? lockedChan : 0;   // 0 = all channels
  int n = WiFi.scanNetworks(false, true, false, MS_PER_CHANNEL, chan);
  unsigned long scanMs = millis() - t0;

  String target = String(DRONE_NAME_PART);
  target.toLowerCase();

  bool found = false;
  int bestRssi = -127, bestChan = 0;
  String bestBssid = "", bestSsid = "";

  for (int i = 0; i < n; i++) {
    String ssid = WiFi.SSID(i);
    String lower = ssid;
    lower.toLowerCase();
    if (lower.indexOf(target) >= 0 && WiFi.RSSI(i) > bestRssi) {
      found = true;
      bestRssi  = WiFi.RSSI(i);
      bestChan  = WiFi.channel(i);
      bestBssid = WiFi.BSSIDstr(i);
      bestSsid  = ssid;
    }
  }
  WiFi.scanDelete();

  if (found) lockedChan = bestChan;   // remembered for 'lock'

  if (sampleNum == 0 && (int)scanMs > scanIntervalMs) {
    Serial.print("# note: scan took "); Serial.print(scanMs);
    Serial.print(" ms, longer than the "); Serial.print(scanIntervalMs);
    Serial.println(" ms interval -- type 'lock' to hit the interval");
  }

  sampleNum++;
  if (found) hits++;
  lastDetected = found;
  lastRssi = bestRssi;

  String row;
  row.reserve(160);
  row += runNumber;              row += ',';
  row += sampleNum;              row += ',';
  row += millis();               row += ',';
  row += String(distanceM, 1);   row += ',';
  row += csvSafe(note);          row += ',';
  row += found ? 1 : 0;          row += ',';
  if (found) row += bestRssi;    row += ',';   // blank RSSI on a miss
  if (found) row += bestChan;    row += ',';
  row += bestBssid;              row += ',';
  row += csvSafe(bestSsid);      row += ',';
  row += scanMs;                 row += ',';
  row += (lockChannel && chan) ? 1 : 0; row += ',';
  row += (n < 0 ? 0 : n);
  logRow(row);

  digitalWrite(BOARD_LED, (found && bestRssi > NEAR_RSSI) ? HIGH : LOW);

  if (sampleNum >= samplesPerPt) {
    running = false;
    Serial.print("# run "); Serial.print(runNumber);
    Serial.print(" done @ "); Serial.print(distanceM, 1);
    Serial.print(" m: "); Serial.print(hits); Serial.print("/");
    Serial.print(samplesPerPt); Serial.println(" detected");
  }
}

void startRun() {
  runNumber++;
  sampleNum = 0;
  lastScanStart = millis() - scanIntervalMs;   // first scan fires immediately
  hits = 0;
  running = true;
  Serial.print("# run "); Serial.print(runNumber);
  Serial.print(" start @ "); Serial.print(distanceM, 1);
  Serial.print(" m, "); Serial.print(samplesPerPt); Serial.println(" scans");
}

void updateDisplay() {
  display.clearDisplay();
  display.setTextSize(1);

  display.setCursor(0, 0);
  display.print("RANGE TEST  run ");
  display.print(runNumber);

  display.setCursor(0, 12);
  display.print("Dist: ");
  display.print(distanceM, 1);
  display.print(" m");
  if (lockChannel) { display.print("  ch"); display.print(lockedChan); }

  display.setCursor(0, 24);
  display.print(running ? "Scanning " : "Idle     ");
  display.print(sampleNum);
  display.print("/");
  display.print(samplesPerPt);

  display.setCursor(0, 36);
  display.print("Hits: ");
  display.print(hits);
  display.print("  Last: ");
  if (sampleNum == 0)       display.print("-");
  else if (lastDetected)    display.print(lastRssi);
  else                      display.print("miss");

  // RSSI bar: -100 dBm (empty) .. -30 dBm (full)
  int w = lastDetected ? map(constrain(lastRssi, -100, -30), -100, -30, 0, 128) : 0;
  display.drawRect(0, 50, 128, 12, SSD1306_WHITE);
  display.fillRect(0, 50, w, 12, SSD1306_WHITE);

  display.display();
}

void dumpLog() {
  Serial.println("LOGSTART");
  Serial.print("LOG,"); Serial.println(CSV_HEADER);
  if (fsOk) {
    File f = LittleFS.open(LOG_PATH, FILE_READ);
    if (f) {
      while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        if (line.length()) { Serial.print("LOG,"); Serial.println(line); }
      }
      f.close();
    }
  }
  Serial.println("LOGEND");
}

void printHelp() {
  Serial.println("# d <m> | n <count> | i <ms> | s | x | note <txt> | lock | unlock | dump | clear | ?");
  Serial.print("# distance="); Serial.print(distanceM, 1);
  Serial.print(" samples="); Serial.print(samplesPerPt);
  Serial.print(" lock="); Serial.print(lockChannel ? "on" : "off");
  Serial.print(" ch="); Serial.print(lockedChan);
  Serial.print(" interval_ms="); Serial.print(scanIntervalMs);
  Serial.print(" note="); Serial.println(note);
}

void handleSerial() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  if (cmd.length() == 0) return;

  if (cmd.startsWith("d ")) {
    distanceM = cmd.substring(2).toFloat();
    Serial.print("# distance = "); Serial.println(distanceM, 1);
  } else if (cmd.startsWith("i ")) {
    scanIntervalMs = max(0, (int)cmd.substring(2).toInt());
    Serial.print("# interval = "); Serial.print(scanIntervalMs); Serial.println(" ms");
  } else if (cmd.startsWith("n ")) {
    samplesPerPt = max(1, (int)cmd.substring(2).toInt());
    Serial.print("# samples = "); Serial.println(samplesPerPt);
  } else if (cmd == "s") {
    startRun();
  } else if (cmd == "x") {
    running = false;
    Serial.println("# stopped");
  } else if (cmd.startsWith("note")) {
    note = cmd.length() > 5 ? cmd.substring(5) : "";
    note.trim();
    Serial.print("# note = "); Serial.println(note);
  } else if (cmd == "lock") {
    if (lockedChan == 0) Serial.println("# drone not seen yet -- run once unlocked first");
    else { lockChannel = true; Serial.print("# locked to ch "); Serial.println(lockedChan); }
  } else if (cmd == "unlock") {
    lockChannel = false;
    Serial.println("# scanning all channels");
  } else if (cmd == "dump") {
    dumpLog();
  } else if (cmd == "clear") {
    if (fsOk) LittleFS.remove(LOG_PATH);
    runNumber = 0;
    Serial.println("# log cleared");
  } else {
    printHelp();
  }
}

void handleButton() {
  static bool lastState = HIGH;
  static unsigned long lastChange = 0;
  bool s = digitalRead(BOOT_BTN);
  if (s != lastState && millis() - lastChange > 50) {
    lastChange = millis();
    lastState = s;
    if (s == LOW && !running) {
      presetIdx = (presetIdx + 1) % NUM_PRESETS;
      distanceM = PRESET_DIST_M[presetIdx];
      startRun();
    }
  }
}

// Continue run numbering after a reboot so runs in the flash log stay unique
int lastRunInLog() {
  if (!fsOk) return 0;
  File f = LittleFS.open(LOG_PATH, FILE_READ);
  if (!f) return 0;
  int last = 0;
  while (f.available()) {
    int r = f.readStringUntil('\n').toInt();
    if (r > last) last = r;
  }
  f.close();
  return last;
}

void setup() {
  Serial.begin(115200);
  Serial.setTimeout(50);
  delay(1000);

  pinMode(BOARD_LED, OUTPUT);
  pinMode(BOOT_BTN, INPUT_PULLUP);

  Wire.begin(I2C_SDA, I2C_SCL);
  display.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  display.setTextColor(SSD1306_WHITE);

  fsOk = LittleFS.begin(true);   // format on first use
  if (!fsOk) Serial.println("# LittleFS failed -- serial logging only");
  runNumber = lastRunInLog();

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();

  Serial.println("# === RF RANGE TEST ===");
  Serial.print("# HEADER,"); Serial.println(CSV_HEADER);
  printHelp();
  updateDisplay();
}

void loop() {
  handleSerial();
  handleButton();
  // One scan every scanIntervalMs (start to start). A scan blocks ~2.3 s on all
  // channels or ~0.15-0.2 s when locked, so 0.5 s spacing needs "lock".
  if (running && millis() - lastScanStart >= (unsigned long)scanIntervalMs) {
    lastScanStart = millis();
    doScan();
  }
  updateDisplay();
  delay(5);
}
