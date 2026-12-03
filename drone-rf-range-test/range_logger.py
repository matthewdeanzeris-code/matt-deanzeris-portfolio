#!/usr/bin/env python3
"""
Capture RF range-test data from the RF_Range_Test sketch and export CSV + Excel.

Install once:
    pip install pyserial openpyxl

Live capture (laptop plugged into the board; type sketch commands at the prompt):
    python range_logger.py --port COM5 --out field_test_1
    python range_logger.py --port /dev/ttyACM0 --out field_test_1

Pull the on-board flash log after an untethered test:
    python range_logger.py --port COM5 --out field_test_1 --dump

Rebuild the Excel file from an existing CSV:
    python range_logger.py --from-csv field_test_1.csv --out field_test_1

Outputs:
    <out>.csv   one row per scan (hits AND misses)
    <out>.xlsx  sheets: Raw, Summary (per distance), Chart (RSSI + detection % vs distance)
"""
import argparse
import csv
import statistics
import sys
import threading
import time
from collections import OrderedDict

HEADER = ["run", "sample", "millis", "distance_m", "note", "detected", "rssi_dbm",
          "channel", "bssid", "ssid", "scan_ms", "channel_locked", "networks_seen"]


def disable_quickedit():
    """Windows: clicking in the console (QuickEdit) freezes all output -- and our reader thread with it."""
    if sys.platform != "win32":
        return
    try:
        import ctypes
        k = ctypes.windll.kernel32
        h = k.GetStdHandle(-10)  # STD_INPUT_HANDLE
        mode = ctypes.c_uint32()
        if k.GetConsoleMode(h, ctypes.byref(mode)):
            k.SetConsoleMode(h, (mode.value & ~0x0040) | 0x0080)  # clear QUICK_EDIT, set EXTENDED_FLAGS
    except Exception:
        pass


def open_port(port, baud, quiet=False):
    try:
        import serial
    except ImportError:
        sys.exit("pyserial missing: pip install pyserial")
    ser = serial.Serial()
    ser.port, ser.baudrate, ser.timeout = port, baud, 0.2
    ser.dtr = False   # don't let opening the port reset the ESP32-S3
    ser.rts = False
    try:
        ser.open()
    except serial.SerialException as e:
        if quiet:
            raise
        if "Access is denied" in str(e) or "PermissionError" in str(e):
            sys.exit(f"{port} is in use by another program (Arduino Serial Monitor / upload / another logger). Close it and retry.")
        sys.exit(f"Could not open {port}: {e}")
    time.sleep(0.3)
    return ser


def live_capture(port, baud, csv_path):
    import serial
    conn = {"ser": open_port(port, baud)}
    lock = threading.Lock()
    rows = []
    stop = threading.Event()

    def reconnect():
        """Board reset / replugged: native USB drops out. Wait for it to come back."""
        try:
            conn["ser"].close()
        except Exception:
            pass
        print("\n  [board disconnected -- waiting for it to come back...]")
        while not stop.is_set():
            time.sleep(0.5)
            try:
                with lock:
                    conn["ser"] = open_port(port, baud, quiet=True)
                print("  [reconnected]")
                return
            except serial.SerialException:
                continue

    with open(csv_path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(HEADER)

        def reader():
            while not stop.is_set():
                try:
                    line = conn["ser"].readline().decode(errors="replace").strip()
                except (serial.SerialException, OSError):
                    reconnect()
                    continue
                if not line:
                    continue
                if line.startswith("DATA,"):
                    row = line[5:].split(",")
                    if len(row) != len(HEADER):
                        print(f"\n[skipped malformed row] {line}")
                        continue
                    w.writerow(row)
                    f.flush()                      # data on disk even if the laptop dies
                    rows.append(row)
                    d = dict(zip(HEADER, row))
                    status = f"{d['rssi_dbm']} dBm ch{d['channel']}" if d["detected"] == "1" else "MISS"
                    print(f"  run {d['run']} #{d['sample']}  {d['distance_m']} m  {status}  ({d['scan_ms']} ms)")
                else:
                    print(f"  {line}")

        t = threading.Thread(target=reader, daemon=True)
        t.start()

        print("Connected. Type sketch commands (d 10, s, lock, ...). 'q' = quit and build Excel.")
        print("Asking the board for its status...\n")
        try:
            conn["ser"].write(b"?\n")
        except Exception:
            pass
        try:
            while True:
                cmd = input().strip()
                if cmd.lower() in ("q", "quit", "exit"):
                    break
                try:
                    with lock:
                        conn["ser"].write((cmd + "\n").encode())
                except (serial.SerialException, OSError):
                    print("  [not connected right now -- retype the command once it says reconnected]")
        except (KeyboardInterrupt, EOFError):
            pass
        stop.set()
        t.join(timeout=1)
    try:
        conn["ser"].close()
    except Exception:
        pass
    print(f"\nSaved {len(rows)} rows -> {csv_path}")


def dump_flash(port, baud, csv_path):
    ser = open_port(port, baud)
    ser.reset_input_buffer()
    ser.write(b"dump\n")
    rows, started, deadline = [], False, time.time() + 120
    while time.time() < deadline:
        line = ser.readline().decode(errors="replace").strip()
        if line == "LOGSTART":
            started = True
        elif line == "LOGEND":
            break
        elif started and line.startswith("LOG,"):
            row = line[4:].split(",")
            if row[0] == "run":
                continue  # header
            if len(row) == len(HEADER):
                rows.append(row)
            deadline = time.time() + 5
    ser.close()
    if not started:
        sys.exit("No response to 'dump' -- is RF_Range_Test running on the board?")
    with open(csv_path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(HEADER)
        w.writerows(rows)
    print(f"Dumped {len(rows)} rows from flash -> {csv_path}")


def load_csv(path):
    with open(path, newline="") as f:
        return [r for r in csv.DictReader(f)]


def summarize(rows):
    """Group by (distance, note) in order of first appearance."""
    groups = OrderedDict()
    for r in rows:
        key = (float(r["distance_m"]), r.get("note", ""))
        groups.setdefault(key, []).append(r)

    out = []
    for (dist, note), rs in groups.items():
        rssi = [int(r["rssi_dbm"]) for r in rs if r["detected"] == "1" and r["rssi_dbm"]]
        n = len(rs)
        out.append({
            "distance_m": dist,
            "note": note,
            "scans": n,
            "detections": len(rssi),
            "detection_pct": round(100 * len(rssi) / n, 1) if n else 0,
            "rssi_mean": round(statistics.mean(rssi), 1) if rssi else None,
            "rssi_median": statistics.median(rssi) if rssi else None,
            "rssi_min": min(rssi) if rssi else None,
            "rssi_max": max(rssi) if rssi else None,
            "rssi_stdev": round(statistics.stdev(rssi), 1) if len(rssi) > 1 else None,
            "runs": ",".join(sorted({r["run"] for r in rs}, key=int)),
        })
    return out


def build_xlsx(rows, xlsx_path):
    try:
        from openpyxl import Workbook
        from openpyxl.chart import ScatterChart, Reference, Series
        from openpyxl.styles import Font, PatternFill
    except ImportError:
        sys.exit("openpyxl missing: pip install openpyxl  (CSV was still saved)")

    bold = Font(bold=True)
    hdr_fill = PatternFill("solid", fgColor="DDDDDD")
    wb = Workbook()

    # Raw
    ws = wb.active
    ws.title = "Raw"
    ws.append(HEADER)
    numeric = {"run", "sample", "millis", "detected", "rssi_dbm", "channel",
               "scan_ms", "channel_locked", "networks_seen"}
    for r in rows:
        vals = []
        for h in HEADER:
            v = r.get(h, "")
            if v == "":
                vals.append(None)
            elif h == "distance_m":
                vals.append(float(v))
            elif h in numeric:
                vals.append(int(v))
            else:
                vals.append(v)
        ws.append(vals)
    for c in ws[1]:
        c.font, c.fill = bold, hdr_fill
    ws.freeze_panes = "A2"
    ws.auto_filter.ref = ws.dimensions

    # Summary
    summary = sorted(summarize(rows), key=lambda s: (s["distance_m"], s["note"]))
    ss = wb.create_sheet("Summary")
    cols = ["distance_m", "note", "scans", "detections", "detection_pct", "rssi_mean",
            "rssi_median", "rssi_min", "rssi_max", "rssi_stdev", "runs"]
    ss.append(cols)
    for s in summary:
        ss.append([s[c] for c in cols])
    for c in ss[1]:
        c.font, c.fill = bold, hdr_fill
    ss.freeze_panes = "A2"
    for col in "ABCDEFGHIJK":
        ss.column_dimensions[col].width = 13

    # Chart: mean RSSI and detection % vs distance
    if summary:
        n = len(summary) + 1
        cs = wb.create_sheet("Chart")
        x = Reference(ss, min_col=1, min_row=2, max_row=n)   # true distance scale, not evenly spaced labels
        for anchor, col, title, ytitle in [("A1", 6, "Mean RSSI vs distance", "RSSI (dBm)"),
                                           ("A20", 5, "Detection rate vs distance", "Detected (%)")]:
            ch = ScatterChart()
            ch.title, ch.style = title, 13
            ch.x_axis.title, ch.y_axis.title = "Distance (m)", ytitle
            ser = Series(Reference(ss, min_col=col, min_row=1, max_row=n), x, title_from_data=True)
            ser.marker.symbol = "circle"
            ch.series.append(ser)
            if col == 5:
                ch.y_axis.scaling.min, ch.y_axis.scaling.max = 0, 100
            ch.x_axis.delete = False
            ch.y_axis.delete = False
            ch.height, ch.width = 9, 18
            cs.add_chart(ch, anchor)

    wb.save(xlsx_path)
    print(f"Excel -> {xlsx_path}")

    print("\n distance  note             det%   mean   min   max")
    for s in summary:
        mean = "" if s["rssi_mean"] is None else s["rssi_mean"]
        print(f" {s['distance_m']:>7}  {s['note'][:15]:<15} {s['detection_pct']:>5}  "
              f"{mean!s:>5} {s['rssi_min']!s:>5} {s['rssi_max']!s:>5}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", help="serial port, e.g. COM5 or /dev/ttyACM0")
    p.add_argument("--baud", type=int, default=115200)
    p.add_argument("--out", default=time.strftime("range_test_%Y%m%d_%H%M%S"),
                   help="output name without extension")
    p.add_argument("--dump", action="store_true", help="download the on-board flash log instead of live capture")
    p.add_argument("--from-csv", help="skip serial; build Excel from this CSV")
    p.add_argument("--min-run", type=int, default=0,
                   help="only keep runs >= this number (e.g. to separate tests in a --dump)")
    a = p.parse_args()

    csv_path, xlsx_path = a.out + ".csv", a.out + ".xlsx"

    if a.from_csv:
        csv_path = a.from_csv
    elif not a.port:
        p.error("--port is required unless --from-csv is used")
    elif a.dump:
        dump_flash(a.port, a.baud, csv_path)
    else:
        disable_quickedit()
        live_capture(a.port, a.baud, csv_path)

    rows = load_csv(csv_path)
    if a.min_run:
        rows = [r for r in rows if int(r["run"]) >= a.min_run]
        if not a.from_csv:
            with open(csv_path, "w", newline="") as f:
                w = csv.DictWriter(f, fieldnames=HEADER)
                w.writeheader()
                w.writerows(rows)
    if not rows:
        sys.exit("No data rows -- nothing to put in Excel.")
    build_xlsx(rows, xlsx_path)


if __name__ == "__main__":
    main()
