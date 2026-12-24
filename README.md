# bloodmoon

Real OS, network, media, and hardware connection adapters written in **Blood 0.0.19**, wired directly to pure parsers, codecs, and DSP engines in [voidfab/bloodmagic](https://github.com/voidfab/bloodmagic).

Keeping live I/O adapters in `bloodmoon` preserves a strict capability boundary: `bloodmagic` remains a portable, low-permission UI/graphics/DSP/protocol library (`caps: []` for core crates), while `bloodmoon` explicitly owns OS sockets, subprocess pipes, platform FFI shims, and hardware access.

## Adapters

| Package | Blood Capabilities | `bloodmagic` Dependencies | What It Connects |
| --- | --- | --- | --- |
| `libs/bl_net_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_http_codec`, `bm_wire_rpc` | Real OS non-blocking TCP sockets (`127.0.0.1:0` loopback + live hosts), HTTP/1.1 client/server (chunked + smuggling/CRLF guards), RFC 6455 WebSocket handshake & frames, 19B CRC32C WireRPC |
| `libs/bl_discovery_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_dns_wire`, `bm_device_discovery` | Real OS UDP DNS/mDNS query/response exchange (pointer-loop DoS guards), UDP SSDP/UPnP `M-SEARCH` & XXE/credential-redacting parser, live TCP endpoint reachability/latency probe |
| `libs/bl_video_live` | `[.Process, .Fs, .Clock]` | `bm_media_ingest`, `bm_video_surface` | Real `ffprobe` stream probing and `ffmpeg` rawvideo frame pipes (`BGRA`/`NV12`) for files and live schemes (`rtsp`/`rtsps`/`srt`/`srtla`/`http`/`https`/`udp`/`rtp`) with option-injection guards & URI redaction |
| `libs/bl_audio_live` | `[.Clock]` + macOS C FFI (`CoreAudio`, `AudioToolbox`, `CoreFoundation`) | `bm_audio_input`, `bm_audio_meter`, `bm_audio_io` | Real macOS CoreAudio device enumeration, default I/O queries, `AudioQueueNewInput` SPSC ring-buffer capture handle, and live PCM/WAV bridge into `bm_audio_input` & BS.1770-4 `bm_audio_meter` |
| `libs/bl_db_live` | `[.Clock, .Fs, .Stdio]` | `bsqlite`, `bm_device_discovery` | Real on-disk SQLite 3 database handle (`exec`, parameterized binds, transactions, `list_tables`, typed rows) with `safe_uri` credential redaction & path-traversal guards |
| `libs/bl_mqtt_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_sensor_bus` | Real MQTT 3.1.1 binary wire codec & non-blocking TCP client/loopback broker (`CONNECT`, `SUBSCRIBE`, `PUBLISH` QoS 0/1, `PUBACK`, `PING`, `DISCONNECT`) wired into `bm_sensor_bus` `+`/`#` wildcards |
| `libs/bl_watch_live` | `[.Fs, .Clock]` | `bm_crypto_hash` | Real OS filesystem `DirWatcher` (SHA-256 content change events, `ReadNonBlockNoFollow`) and incremental `FileTailer` with partial-line buffering, truncation & rotation detection |
| `libs/bl_audio_play` | `[.Clock, .Fs]` + macOS C FFI (`CoreAudio`, `AudioToolbox`, `CoreFoundation`) | `bm_audio_io`, `bm_audio_meter` | Real macOS `AudioQueueNewOutput` handle (bounded ring, gain control) + on-disk WAV/AIFF/FLAC probe, decode, atomic PCM16 WAV write & BS.1770-4 LUFS/4x True Peak audit |
| `libs/bl_redis_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_device_discovery` | Real bounded RESP2 wire codec & non-blocking TCP client/loopback server (`PING`/`AUTH`/`GET`/`SET EX`/`DEL`/`EXISTS`/`INCR`/`PUBLISH`/`SUBSCRIBE` + pipelining) with `redis://` credential redaction |
| `libs/bl_camera_live` | `[.Clock]` + macOS ObjC ARC FFI (`AVFoundation`, `CoreMedia`, `Foundation`) | `bm_media_ingest` | Read-only macOS `AVCaptureDeviceDiscoverySession` camera/format enumeration + safe `ffmpeg` AVFoundation/V4L2 capture argv builder with option-injection guards |
| `libs/bl_serial_live` | `[.Clock]` + POSIX C11 FFI (`termios`, `openpty`) | `bm_sensor_bus` | Real POSIX serial/UART port enumeration (`/dev/cu.*`, `/dev/ttyUSB*`, `/dev/ttyACM*`), raw 8N1 `termios`, and kernel PTY loopback streaming NMEA GGA & KV telemetry into `bm_sensor_bus` |
| `libs/bl_process_live` | `[.Process, .Clock]` | `bm_mcp_server` | Real argv-only OS subprocess supervisor & line-framed JSON-RPC 2.0 / MCP `2024-11-05` stdio client with byte caps, `id` correlation, EOF & exit-code reporting |
| `libs/bl_midi_live` | `[.Clock]` + macOS C FFI (`CoreMIDI`, `CoreFoundation`) | `bm_midi_seq` | Read-only macOS CoreMIDI source/destination enumeration, `MIDIClientCreate`/`Dispose` handle table, MIDI packet parser & SMF/arpeggiator bridge |
| `libs/bl_sysinfo_live` | `[.Clock]` + macOS/POSIX C11 FFI (`sysctl`, Mach, `statvfs`, `getifaddrs`) | `bm_timeseries_db` | Real host telemetry sampling (CPUs, loadavg, RAM, disk, network interfaces, CPU ticks) bridged into Gorilla DoD+XOR compression & Welford anomaly detection |
| `libs/bl_archive_live` | `[.Fs, .Clock]` | `bm_compress_lz`, `bm_merkle_cas`, `bm_crypto_hash` | Real on-disk `BLAR` v1 snapshot bundler (LZ4F + per-file SHA-256 + domain-separated Merkle root), verify/extract/diff with strict zip-slip & zip-bomb guards |
| `libs/bl_http_server` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_http_codec`, `bm_json_query` | Real multi-route HTTP/1.1 + SSE + traversal-proof static-file server over OS TCP sockets (`400`/`403`/`404`/`405`/`413`, iterative `%`-decode, `O_NOFOLLOW`) with JSON query/redaction endpoint |

## Requirements

- **Blood 0.0.19** (`blood` on `PATH`) and Clang 16+
- **`ffmpeg` and `ffprobe`** on `PATH` for `bl_video_live`
- **macOS 15+ arm64** for `bl_audio_live`'s CoreAudio/AudioToolbox shim (non-Apple builds compile clean fallback stubs)

## Quick Start

```sh
blood pkg lock
blood check
blood lint
BLOOD_NO_VERDICT_CACHE=1 blood test
```

## Notes

- Automated tests in `bl_net_live` and `bl_discovery_live` bind real OS loopback sockets (`127.0.0.1:0`) with no external internet dependency.
- Automated tests in `bl_video_live` generate a temporary synthetic MP4 via `ffmpeg`, probe it with `ffprobe`, decode real `BGRA`/`NV12` frames through `VideoPipe`, and delete the temp file.
- Automated tests in `bl_audio_live` perform read-only CoreAudio hardware enumeration and `AudioQueue` open/close lifecycle checks without calling `start()`, avoiding blocking macOS microphone TCC prompts in headless runs.
- Automated tests in `bl_db_live` and `bl_watch_live` use temporary files/directories under `/tmp/` cleaned up via `defer`; `bl_mqtt_live` and `bl_redis_live` bind real OS loopback sockets (`127.0.0.1:0`); `bl_audio_play` keeps output gain at `0.0` and never starts audible speaker playback.
- Automated tests in `bl_camera_live` perform read-only `AVCaptureDeviceDiscoverySession` enumeration without requesting camera permission; `bl_serial_live` exercises real kernel PTY pairs; `bl_process_live` spawns real `/bin/cat`, `/usr/bin/false`, and `python3` MCP stdio child processes.
- Automated tests in `bl_midi_live` perform read-only CoreMIDI enumeration + client create/dispose; `bl_sysinfo_live` samples live macOS host metrics; `bl_archive_live` packs/verifies/extracts/diffs real `/tmp/` directory trees; `bl_http_server` serves live `127.0.0.1:0` HTTP/SSE/static traffic with traversal tests.

## License

MIT — see [LICENSE](LICENSE).
