# bloodlink

Real OS, network, media, and hardware connection adapters written in **Blood 0.0.19**, wired directly to pure parsers, codecs, and DSP engines in [voidfab/bloodmagic](https://github.com/voidfab/bloodmagic).

Keeping live I/O adapters in `bloodlink` preserves a strict capability boundary: `bloodmagic` remains a portable, low-permission UI/graphics/DSP/protocol library (`caps: []` for core crates), while `bloodlink` explicitly owns OS sockets, subprocess pipes, platform FFI shims, and hardware access.

## Adapters

| Package | Blood Capabilities | `bloodmagic` Dependencies | What It Connects |
| --- | --- | --- | --- |
| `libs/bl_net_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_http_codec`, `bm_wire_rpc` | Real OS non-blocking TCP sockets (`127.0.0.1:0` loopback + live hosts), HTTP/1.1 client/server (chunked + smuggling/CRLF guards), RFC 6455 WebSocket handshake & frames, 19B CRC32C WireRPC |
| `libs/bl_discovery_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_dns_wire`, `bm_device_discovery` | Real OS UDP DNS/mDNS query/response exchange (pointer-loop DoS guards), UDP SSDP/UPnP `M-SEARCH` & XXE/credential-redacting parser, live TCP endpoint reachability/latency probe |
| `libs/bl_video_live` | `[.Process, .Fs, .Clock]` | `bm_media_ingest`, `bm_video_surface` | Real `ffprobe` stream probing and `ffmpeg` rawvideo frame pipes (`BGRA`/`NV12`) for files and live schemes (`rtsp`/`rtsps`/`srt`/`srtla`/`http`/`https`/`udp`/`rtp`) with option-injection guards & URI redaction |
| `libs/bl_audio_live` | `[.Clock]` + macOS C FFI (`CoreAudio`, `AudioToolbox`, `CoreFoundation`) | `bm_audio_input`, `bm_audio_meter`, `bm_audio_io` | Real macOS CoreAudio device enumeration, default I/O queries, `AudioQueueNewInput` SPSC ring-buffer capture handle, and live PCM/WAV bridge into `bm_audio_input` & BS.1770-4 `bm_audio_meter` |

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

## License

MIT — see [LICENSE](LICENSE).
