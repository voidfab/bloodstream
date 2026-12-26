# Field recording with bs_robotics_cli

Build from the Bloodstream root with Blood 0.0.19 and a C compiler. Use a new output file for each take. The shell redirection below writes newline-delimited JSON to disk. Progress and diagnostics go to standard error. Captures can contain precise positions and sensor identifiers. Use a private directory.

```sh
blood pkg fetch
blood build bs_robotics_cli.main --release -o ./bs_robotics_cli
umask 077
./bs_robotics_cli capture --loopback --seconds 16 > bench.ndjson
```

Open the result in [Field Recorder](https://voidfab.github.io/bloodmagic/web_signals_studio/recorder/) with **Open**. Browsers with a local file picker can also use **Connect → Follow file** while it grows. Choose **Latest** to follow the incoming data after inspecting an older reading.

## Inputs

| Option | What it opens |
| --- | --- |
| `--loopback` | A private PTY pair and two IPv4 loopback sockets. Generates checksummed GPS fixes, two scalar channels and a 360-ray room scan at 10 Hz. All lines include `"sample":true`. Runs alone. |
| `--serial /dev/ttyUSB0` | An explicit port from the `bs_serial_live` device allowlist. ASCII, LF or CRLF, up to 2,048 bytes per line. Replace the example with the actual device path. |
| `--baud 115200` | Serial speed, default 115200. Accepts the rates supported by `bs_serial_live`. |
| `--lidar` | A loopback-only receiver. The chosen UDP port is printed on standard error. Send [BLDR v1](../../libs/bs_lidar_udp_live/src/lidar_udp_live.blood) packets to that local port. A sensor with another protocol needs a local adapter. |
| `--seconds 60` | Duration from 1 to 86400 seconds. The default is 10 seconds for the loopback test and 60 for device capture. |

Use `--serial` and `--lidar` together to collect both. The command neither discovers devices nor writes commands to a selected physical serial device.

```sh
./bs_robotics_cli capture --serial /dev/ttyUSB0 --baud 9600 --lidar --seconds 60 > take.ndjson
```

Serial input accepts checksummed GGA and RMC, comma-separated `key=value` telemetry or one scalar `bm_sensor_bus` JSON reading per line. An invalid or oversized line is discarded through the next newline. A final fragment counts as a rejection. Scan packets carry from 1 to 768 finite binary64 ranges and a CRC32C trailer. The command reports accepted and rejected counts, and returns a failure status on a capture error or a take without valid records.

## Recording contract

```json
{"type":"serial","ts_ms":1798301880375,"clock":"receipt","sample":true,"line":"bench/pressure=9000,bench/temperature=25"}
```

Each line records the host wall clock at receipt in whole Unix milliseconds. Serial rows retain the original line excluding its terminator. Scan rows have `"type":"bldr"` and `"hex"` containing the validated little-endian packet, including its checksum. The sensor's 64-bit sequence and microsecond clock survive a JSON round trip without conversion to floating point. A receiver clock, a GNSS time of day and the system clock may all have different origins. The file contains no implicit sensor pose.

The browser reader accepts takes up to 32 MiB. Split long captures into separate files before opening. The command can continue writing even after the browser stops following. Stop the capture separately or let its duration elapse.

## Verification

```sh
blood check bs_robotics_cli
blood lint bs_robotics_cli
BLOOD_NO_VERDICT_CACHE=1 blood test bs_robotics_cli bs_serial_live bs_lidar_udp_live --timeout 180
```
