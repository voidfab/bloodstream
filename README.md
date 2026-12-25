# bloodstream

Real OS, network, media, and hardware connection adapters written in **Blood 0.0.19**, wired directly to pure parsers, codecs, and DSP engines in [voidfab/bloodmagic](https://github.com/voidfab/bloodmagic).

Keeping live I/O adapters in `bloodstream` preserves a strict capability boundary: `bloodmagic` remains a portable, low-permission UI/graphics/DSP/protocol library (`caps: []` for core crates), while `bloodstream` explicitly owns OS sockets, subprocess pipes, platform FFI shims, and hardware access.

## Adapters

| Package | Blood Capabilities | `bloodmagic` Dependencies | What It Connects |
| --- | --- | --- | --- |
| `libs/bs_net_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_http_codec`, `bm_wire_rpc` | Real OS non-blocking TCP sockets (`127.0.0.1:0` loopback + live hosts), HTTP/1.1 client/server (chunked + smuggling/CRLF guards), RFC 6455 WebSocket handshake & frames, 19B CRC32C WireRPC |
| `libs/bs_discovery_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_dns_wire`, `bm_device_discovery` | Real OS UDP DNS/mDNS query/response exchange (pointer-loop DoS guards), UDP SSDP/UPnP `M-SEARCH` & XXE/credential-redacting parser, live TCP endpoint reachability/latency probe |
| `libs/bs_video_live` | `[.Process, .Fs, .Clock]` | `bm_media_ingest`, `bm_video_surface` | Real `ffprobe` stream probing and `ffmpeg` rawvideo frame pipes (`BGRA`/`NV12`) for files and live schemes (`rtsp`/`rtsps`/`srt`/`srtla`/`http`/`https`/`udp`/`rtp`) with option-injection guards & URI redaction |
| `libs/bs_audio_live` | `[.Clock]` + macOS C FFI (`CoreAudio`, `AudioToolbox`, `CoreFoundation`) | `bm_audio_input`, `bm_audio_meter`, `bm_audio_io` | Real macOS CoreAudio device enumeration, default I/O queries, `AudioQueueNewInput` SPSC ring-buffer capture handle, and live PCM/WAV bridge into `bm_audio_input` & BS.1770-4 `bm_audio_meter` |
| `libs/bs_db_live` | `[.Clock, .Fs, .Stdio]` | `bsqlite`, `bm_device_discovery` | Real on-disk SQLite 3 database handle (`exec`, parameterized binds, transactions, `list_tables`, typed rows) with `safe_uri` credential redaction & path-traversal guards |
| `libs/bs_mqtt_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_sensor_bus` | Real MQTT 3.1.1 binary wire codec & non-blocking TCP client/loopback broker (`CONNECT`, `SUBSCRIBE`, `PUBLISH` QoS 0/1, `PUBACK`, `PING`, `DISCONNECT`) wired into `bm_sensor_bus` `+`/`#` wildcards |
| `libs/bs_watch_live` | `[.Fs, .Clock]` | `bm_crypto_hash` | Real OS filesystem `DirWatcher` (SHA-256 content change events, `ReadNonBlockNoFollow`) and incremental `FileTailer` with partial-line buffering, truncation & rotation detection |
| `libs/bs_audio_play` | `[.Clock, .Fs]` + macOS C FFI (`CoreAudio`, `AudioToolbox`, `CoreFoundation`) | `bm_audio_io`, `bm_audio_meter` | Real macOS `AudioQueueNewOutput` handle (bounded ring, gain control) + on-disk WAV/AIFF/FLAC probe, decode, atomic PCM16 WAV write & BS.1770-4 LUFS/4x True Peak audit |
| `libs/bs_redis_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_device_discovery` | Real bounded RESP2 wire codec & non-blocking TCP client/loopback server (`PING`/`AUTH`/`GET`/`SET EX`/`DEL`/`EXISTS`/`INCR`/`PUBLISH`/`SUBSCRIBE` + pipelining) with `redis://` credential redaction |
| `libs/bs_camera_live` | `[.Clock]` + macOS ObjC ARC FFI (`AVFoundation`, `CoreMedia`, `Foundation`) | `bm_media_ingest` | Read-only macOS `AVCaptureDeviceDiscoverySession` camera/format enumeration + safe `ffmpeg` AVFoundation/V4L2 capture argv builder with option-injection guards |
| `libs/bs_serial_live` | `[.Clock]` + POSIX C11 FFI (`termios`, `openpty`) | `bm_sensor_bus` | Real POSIX serial/UART port enumeration (`/dev/cu.*`, `/dev/ttyUSB*`, `/dev/ttyACM*`), raw 8N1 `termios`, and kernel PTY loopback streaming NMEA GGA & KV telemetry into `bm_sensor_bus` |
| `libs/bs_process_live` | `[.Process, .Clock]` | `bm_mcp_server` | Real argv-only OS subprocess supervisor & line-framed JSON-RPC 2.0 / MCP `2024-11-05` stdio client with byte caps, `id` correlation, EOF & exit-code reporting |
| `libs/bs_midi_live` | `[.Clock]` + macOS C FFI (`CoreMIDI`, `CoreFoundation`) | `bm_midi_seq` | Read-only macOS CoreMIDI source/destination enumeration, `MIDIClientCreate`/`Dispose` handle table, MIDI packet parser & SMF/arpeggiator bridge |
| `libs/bs_sysinfo_live` | `[.Clock]` + macOS/POSIX C11 FFI (`sysctl`, Mach, `statvfs`, `getifaddrs`) | `bm_timeseries_db` | Real host telemetry sampling (CPUs, loadavg, RAM, disk, network interfaces, CPU ticks) bridged into Gorilla DoD+XOR compression & Welford anomaly detection |
| `libs/bs_archive_live` | `[.Fs, .Clock]` | `bm_compress_lz`, `bm_merkle_cas`, `bm_crypto_hash` | Real on-disk `BLAR` v1 snapshot bundler (LZ4F + per-file SHA-256 + domain-separated Merkle root), verify/extract/diff with strict zip-slip & zip-bomb guards |
| `libs/bs_http_server` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_http_codec`, `bm_json_query` | Real multi-route HTTP/1.1 + SSE + traversal-proof static-file server over OS TCP sockets (`400`/`403`/`404`/`405`/`413`, iterative `%`-decode, `O_NOFOLLOW`) with JSON query/redaction endpoint |
| `libs/bs_clipboard_live` | `[.Clock]` + macOS ObjC ARC FFI (`AppKit`, `Foundation`) | `bm_clipboard_dnd` | Real macOS `NSPasteboard` adapter (read-only general queries + isolated unique pasteboards with `releaseGlobally`) bridged to `bm_clipboard_dnd.PayloadBag` & format negotiation |
| `libs/bs_keychain_live` | `[.Fs, .Clock]` + POSIX C11 FFI (`arc4random_buf`/`getrandom`, `0600` atomic write) | `bm_crypto_hash` | Real on-disk `0600`-permission authenticated encrypted secret vault (`BLKV` v1: HKDF-SHA256 + SHA-256 CTR + HMAC-SHA256 via `ct_eq`, zero blocking Keychain modals) |
| `libs/bs_dns_server` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_dns_wire`, `bm_pcap_inspect` | Real OS UDP authoritative DNS/mDNS zone server (`A`/`AAAA`/`TXT`/`SRV`/`CNAME`/`PTR`/`NXDOMAIN`/`REFUSED`) with live Ethernet+IPv4+UDP `.pcap` recording |
| `libs/bs_metrics_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_http_codec`, `bm_timeseries_db` | Real live OS UDP StatsD receiver (`c`/`g`/`ms` + `@rate`) -> Gorilla DoD+XOR/Welford series -> live TCP Prometheus `/metrics` HTTP exposition server |
| `libs/bs_audio_vqe_live` | `[.Fs, .Clock]` | `bm_audio_vqe`, `bm_audio_spectral`, `bm_audio_ab_compare`, `bm_audio_io` | Real on-disk WAV/AIFF VQE pipeline (NLMS AEC, AGC2, de-esser, dereverb, GCC-PHAT DOA, Mel/MFCC, YIN F0, LPC formants, SI-SDR/MCD audit) with atomic WAV + JSON/MD receipt output |
| `libs/bs_hls_live` | `[.Net, .Process, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_http_codec`, `bm_media_ingest` | Real live HTTP/1.1 HLS (`.m3u8` + MPEG-TS `.ts`) client & loopback origin server with `0x47` 188B sync verification, `ffprobe` codec check, credential redaction & `403` traversal guards |
| `libs/bs_upnp_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_http_codec`, `bm_device_discovery` | Real two-stage UDP SSDP `M-SEARCH` -> SSRF-guarded HTTP/1.1 XML device-description fetcher with XXE rejection, credential redaction & `<serviceType>` extraction |
| `libs/bs_stun_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_crypto_hash` | Real RFC 5389/8489 STUN wire codec (`XOR-MAPPED-ADDRESS` IPv4/IPv6, `MESSAGE-INTEGRITY-SHA256`, `FINGERPRINT` CRC32) + live OS UDP binding client & loopback server |
| `libs/bs_rtsp_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_media_ingest` | Real RFC 2326 RTSP 1.0 TCP client/loopback server, SDP parser & RFC 3550 RTP v2 UDP packet/jitter adapter wired to `bm_media_ingest` |
| `libs/bs_ws_server` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_http_codec`, `bm_crypto_hash` | Real OS non-blocking TCP RFC 6455 WebSocket server & broadcast hub (SHA-1/Base64 upgrade, masking/UTF-8/size guards, ping/pong, fragmentation) |
| `libs/bs_pcap_live` | `[.Fs, .Clock]` | `bm_pcap_inspect` | Real on-disk classic `.pcap` (LE/BE) & `.pcapng` (SHB/IDB/EPB) reader/writer, streaming iterator, BPF-like filter (`proto dns`, `host`) & flow tracker |
| `libs/bs_srt_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_media_ingest` | Real OS UDP SRT-style ARQ transport (`HANDSHAKE`/`KEEPALIVE`/`ACK`/`NAK`/retransmit ring/reorder buffer) + MPEG-TS `0x47` 188B streaming & `passphrase=` redaction |
| `libs/bs_fts_kv_live` | `[.Clock, .Fs, .Stdio]` | `bsqlite`, `bm_fulltext_index`, `bm_btree_kv` | Real on-disk WAL SQLite3 + `bm_btree_kv` ordered KV & `bm_fulltext_index` BM25 hybrid store with atomic transactions & cold-start hydration |
| `libs/bs_tcp_proxy_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_net_sim` | Real OS non-blocking TCP L4 reverse proxy & deterministic fault injector (latency/jitter/Gilbert-Elliott burst loss/rate pacing/RST/retrans) |
| `libs/bs_raft_udp` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_raft_core` | Real OS UDP multi-node Raft RPC transport (CRC32-framed `RequestVote`/`AppendEntries`/`InstallSnapshot`, partition/heal & safety checks) |
| `libs/bs_quic_udp` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_quic_frame` | Real OS UDP plaintext RFC 9000 QUIC v1 packet/frame exchange (wire framing/transport loopback only, NOT encrypted QUIC TLS; stream reassembly & ACK ranges) |
| `libs/bs_tls_probe` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_tls_record` | Real OS TCP TLS 1.3 record/handshake wire probe & responder (wire framing/inspection & downgrade-sentinel checks only, NOT cryptographic TLS security) |
| `libs/bs_rtp_rtcp_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_sdp_rtp` | Real OS UDP paired RFC 3550 RTP v2 + RTCP (`SR`/`RR`/`BYE`) session with RFC 4566 SDP offer/answer negotiation, jitter, loss & SSRC collision detection |
| `libs/bs_syslog_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_fulltext_index` | Real OS UDP RFC 5424 syslog collector/sender with structured-data escaping, severity/facility filtering & live BM25F full-text log search |
| `libs/bs_tensor_file_live` | `[.Fs, .Clock]` | `bm_tensor_ops` | Real on-disk atomic `BTNS` v1 tensor/checkpoint store (f32 + symmetric int8) with per-entry & file CRC32C, `O_NOFOLLOW` & path-traversal guards |
| `libs/bs_bpe_vocab_live` | `[.Fs, .Clock]` | `bm_bpe_token` | Real on-disk BPE corpus trainer & atomic CRC32C-verified binary vocab cache (`load_or_train`, lossless UTF-8 stats, fail-closed on tamper) |
| `libs/bs_vector_store_live` | `[.Fs, .Clock]` | `bm_vector_ann` | Real on-disk atomic `BANN` v1 persistent IVF-Flat vector ANN store (Cosine/L2/Dot, tombstone vacuum, tag filters, recall reports & CRC32C) |
| `libs/bs_sandbox_exec_live` | `[.Fs, .Clock]` | `bm_expr_vm` | Real on-disk atomic `BXVM` v1 bytecode store & fuel-bounded sandbox runner with allowlisted host calls, receipts & CRC32C tamper guards |
| `libs/bs_control_loop_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_pid_mpc` | Real OS UDP clocked PID/Kalman/MPC closed-loop controller, plant simulator & telemetry broadcaster (`BSCL` v1 CRC32C, watchdog & gap checks) |
| `libs/bs_nav_planner_live` | `[.Fs, .Clock]` | `bm_astar_grid` | Real on-disk PGM (`P2`/`P5`) occupancy map loader/exporter, obstacle inflation, A*/Dijkstra/Theta* LOS planner, flow field & atomic JSON receipts |
| `libs/bs_arm_servo_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_kinematics_6dof` | Real OS UDP 6-DOF joint command & FK/IK telemetry servo (`BSAR` v1 CRC32C) with joint-limit/slew watchdog, cubic trajectories & E-Stop |
| `libs/bs_lidar_udp_live` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_lidar_slam` | Real OS UDP 2D `LaserScan` streamer (`BLDR` v1 CRC32C) + live ICP/LogOddsMap/PoseGraph loop-closure SLAM & atomic PGM (`P5`) export |
| `libs/bs_spatial_audio_live` | `[.Fs, .Clock]` | `bm_spatial_hrtf` | Real on-disk mono/stereo WAV binaural HRTF panner, FOA ACN/SN3D rotator/decoder, Doppler & shoebox early-reflection renderer (`O_NOFOLLOW` + atomic write) |
| `libs/bs_master_chain_live` | `[.Fs, .Clock]` | `bm_dynamics_master`, `bm_audio_io` | Real on-disk stereo WAV mastering chain (3-band LR4 multiband comp -> M/S width -> soft clipper -> 4x true-peak limiter) + atomic WAV & JSON receipts |
| `libs/bs_pitch_shift_live` | `[.Fs, .Clock]` | `bm_pitch_time` | Real on-disk WAV phase-vocoder stretcher, WSOLA stretcher & duration-preserving pitch shifter (`-24..+24` st) + atomic WAV & spectrum JSON receipts |
| `libs/bs_granular_render_live` | `[.Fs, .Clock]` | `bm_granular_synth`, `bm_audio_io` | Real on-disk WAV granular cloud, freeze-scrub, shimmer diffuser & comb resonator offline renderer + atomic stereo WAV & JSON receipts |
| `libs/bs_policy_gate_live` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_policy_eval` | Real OS loopback HTTP policy decision service (`/v1/decide`, `/v1/snapshot`, `/v1/reload`, `/healthz`), atomic CRC32C policy bundle storage & JSONL audit log |
| `libs/bs_token_audit_live` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_token_claims` | Real OS loopback HTTP/file JWS token framing & claims auditor (explicitly non-cryptographic framing/claims inspection only, caller supplies signature verification; redacts raw tokens & signatures) |
| `libs/bs_rate_proxy_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_rate_governor` | Real OS loopback HTTP rate-limiting reverse proxy (`TokenBucket`/`LeakyBucket`/`SlidingWindow`/`GCRA`, `429 Retry-After`, AIMD adaptive shedding, per-tenant eviction) |
| `libs/bs_mesh_router_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_circuit_mesh` | Real OS loopback TCP L4 mesh router (`RoundRobin`/`Weighted`/`LeastInflight`/`EWMA`, circuit breaker, bulkhead, retry budget, active health prober & fallback tier) |
| `libs/bs_peg_file_live` | `[.Fs, .Clock]` | `bm_peg_parser` | Real on-disk PEG grammar/input parser, batch corpus processor & atomic JSON/JSONL AST/error exporter (`O_NOFOLLOW`, traversal/fuel/left-recursion guards) |
| `libs/bs_graph_dot_live` | `[.Fs, .Clock]` | `bm_graph_algos` | Real on-disk Graphviz DOT & edge-list loader/writer (`O_NOFOLLOW`, atomic write) running Tarjan SCC, Kahn topo, Dijkstra/Bellman-Ford, Kruskal MST & Dinic max-flow |
| `libs/bs_cron_daemon_live` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_cron_sched` | Real on-disk crontab loader/reloader (`O_NOFOLLOW`, atomic swap), real-clock tick/next-fire scheduler & loopback HTTP API (`/healthz`, `/v1/jobs`, `/v1/next`, `/v1/reload`, `/v1/snapshot`) |
| `libs/bs_schema_http_live` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_schema_valid` | Real on-disk JSON Schema loader/reloader (`O_NOFOLLOW`, atomic swap) & loopback HTTP validation gateway (`200`/`422`/`400`/`413`, RFC 6901 errors, JSONL audit) |
| `libs/bs_rf_iq_live` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_rf_dsp` | Real on-disk `.cf32`/`.cu8` IQ file I/O (`O_NOFOLLOW`, atomic write) & `BRFQ` v1 CRC32C UDP IQ streamer wired to NCO DDC, FIR decimation, Welch PSD & FM/AM/2-FSK demod |
| `libs/bs_fec_stream_live` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_fec_codec` | Real on-disk `BFEC` v1 container & loopback UDP FEC streamer recovering live 16-byte bursts (`RS(255,223)`), 1-bit flips (`SECDED`), and channel errors (`K=7` Viterbi) |
| `libs/bs_ble_scan_live` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_ble_gatt` | Real on-disk `BBLE`/`.pcap` (DLT 256) BLE capture I/O, UDP BLE-over-IP beacon tracker & TCP ATT/GATT proxy (`"framing_only":true` — no radio hardware or SMP crypto) |
| `libs/bs_can_log_live` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_can_bus` | Real on-disk SocketCAN `candump` classic & CAN-FD (`##1`) log I/O & `BCAN` v1 CRC32C UDP bridge with live DBC Intel/Motorola decoding, ISO-TP reassembly & bus-load receipts |
| `libs/bs_image_cv_live` | `[.Fs, .Clock]` | `bm_image_cv` | Real on-disk Netpbm PGM (`P2`/`P5`) & PPM (`P6`) image pipeline (`O_NOFOLLOW`, atomic write) running Canny, Otsu, morphology, connected components, FAST corners & annotated RGB overlays |
| `libs/bs_qr_code_live` | `[.Fs, .Clock]` | `bm_qr_barcode` | Real on-disk QR (V1–V4) & EAN-13/Code-128 Netpbm (`P1`/`P5`) + standalone SVG emitter/decoder (`O_NOFOLLOW`, atomic write) with BCH/RS disk error recovery & batch label sheets |
| `libs/bs_pdf_export_live` | `[.Fs, .Clock]` | `bm_pdf_mini` | Real on-disk `%PDF-1.4` report writer, exact `xref`/EOF structural verifier, text extractor & batch PDF directory auditor (`O_NOFOLLOW`, atomic write, JSON/JSONL receipts) |
| `libs/bs_color_lut_live` | `[.Fs, .Clock]` | `bm_color_profile` | Real on-disk Adobe `.cube` 3D LUT generator/parser/trilinear evaluator (P3/Rec.2020->sRGB OKLCH gamut map + HDR tone curves), PPM `P6` grading & WCAG/APCA/DeltaE2000 palette auditor |
| `libs/bs_stats_csv_live` | `[.Fs, .Clock]` | `bm_stats_prob` | Real on-disk CSV numeric table loader (`O_NOFOLLOW`, atomic write) computing descriptive summary, Pearson/Spearman, Welch t-test, Mann-Whitney U, KS 2-sample, OLS & bootstrap CIs + JSON/MD reports |
| `libs/bs_matrix_io_live` | `[.Fs, .Clock]` | `bm_linalg_dense` | Real on-disk Matrix Market (`.mtx` coordinate/array) & CSV dense matrix I/O (`O_NOFOLLOW`, atomic write) executing LU, Cholesky, QR lstsq, Jacobi eig, SVD, `pinv` & `cond2` |
| `libs/bs_opt_job_live` | `[.Fs, .Clock]` | `bm_opt_solver` | Real on-disk declarative `.optjob` LP & nonlinear job runner (`O_NOFOLLOW`, atomic write) solving 2-phase Simplex LP, BFGS, Nelder-Mead, PGD box, Brent & Golden-section + JSON/JSONL receipts |
| `libs/bs_ode_trace_live` | `[.Fs, .Clock]` | `bm_ode_sim` | Real on-disk `.odesim` config runner & CSV/JSONL trajectory recorder (`O_NOFOLLOW`, atomic write) with RK4, adaptive RK45, symplectic Velocity-Verlet, stiff implicit solvers & event detection |
| `libs/bs_reach_udp_live` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_reach_core`, `bm_reach_kit` | Real OS UDP/TCP Reach session carrier (`BRCH` v1 CRC32C) & atomic fail-closed paired-peer registry enforcing pre-payload `AcceptGate` (`4001..4009`) & live revocation (`"framing_only":true`) |
| `libs/bs_reach_dnssd_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_reach_client`, `bm_dns_wire` | Real OS UDP DNS-SD/mDNS `_reach._udp.local` PTR/SRV/TXT gateway advertiser & browser feeding untrusted fallback hints into `ConnectRace`/`RouteMemory` (redacted addresses) |
| `libs/bs_reach_relay_live` | `[.Net, .Clock]` (`needs std.sys.Poll`) | `bm_reach_core` | Real OS UDP/TCP Reach Door Relay & Hop Forwarder enforcing stand-alone attested `Door` grants, `hop:<label>` allowlists & 1200B datagram cap over opaque payloads (`"framing_only":true`) |
| `libs/bs_reach_media_live` | `[.Net, .Fs, .Clock]` (`needs std.sys.Poll`) | `bm_reach_media` | Real OS UDP AES67-style L24/L16 RTP audio (mod-65536 wrap, RFC 3550 jitter, ReceiverReport) & chunked video-frame streamer + atomic `.sdp` file I/O |

## Runnable CLI Examples

| Example | Blood Capabilities | Composed Adapters | Run Command |
| --- | --- | --- | --- |
| `examples/bs_probe_cli` | `[.Clock, .Env, .Stdio]` | `bs_audio_live`, `bs_camera_live`, `bs_midi_live`, `bs_serial_live`, `bs_sysinfo_live` | `blood run bs_probe_cli.main -- --human` (`--json`, `--section <name>`) |
| `examples/bs_live_hub` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_sysinfo_live`, `bs_db_live`, `bs_metrics_live`, `bs_http_server`, `bs_archive_live` | `blood run bs_live_hub.main -- --self-test` |
| `examples/bs_audio_bench` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_audio_live`, `bs_audio_play`, `bs_audio_vqe_live` | `blood run bs_audio_bench.main -- --self-test` (`--devices`) |
| `examples/bs_ws_bridge_cli` | `[.Net, .Process, .Clock, .Env, .Stdio]` | `bs_ws_server`, `bs_process_live` | `blood run bs_ws_bridge_cli.main -- --self-test` |
| `examples/bs_pcap_inspect_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_pcap_live`, `bs_dns_server` | `blood run bs_pcap_inspect_cli.main -- --self-test` (`--file <path> --filter <expr>`) |
| `examples/bs_search_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_fts_kv_live`, `bm_fulltext_index` | `blood run bs_search_cli.main -- --self-test` (`--db <path> --put/--get/--index/--search`) |
| `examples/bs_raft_cluster_cli` | `[.Net, .Clock, .Env, .Stdio]` | `bs_raft_udp`, `bm_raft_core` | `blood run bs_raft_cluster_cli.main -- --self-test` (`--human`) |
| `examples/bs_tls_inspect_cli` | `[.Net, .Clock, .Env, .Stdio]` | `bs_tls_probe`, `bm_tls_record` | `blood run bs_tls_inspect_cli.main -- --self-test` (`--human`; framing/inspection only, not crypto) |
| `examples/bs_rtp_stream_cli` | `[.Net, .Clock, .Env, .Stdio]` | `bs_rtp_rtcp_live`, `bm_sdp_rtp` | `blood run bs_rtp_stream_cli.main -- --self-test` (`--human`) |
| `examples/bs_ai_bench_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_tensor_file_live`, `bs_bpe_vocab_live` | `blood run bs_ai_bench_cli.main -- --self-test` (`--human`) |
| `examples/bs_vector_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_vector_store_live`, `bm_vector_ann` | `blood run bs_vector_cli.main -- --self-test` (`--human`) |
| `examples/bs_sandbox_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_sandbox_exec_live`, `bm_expr_vm` | `blood run bs_sandbox_cli.main -- --self-test` (`--human`) |
| `examples/bs_syslog_cli` | `[.Net, .Clock, .Env, .Stdio]` | `bs_syslog_live` | `blood run bs_syslog_cli.main -- --self-test` (`--human`) |
| `examples/bs_ctrl_cli` | `[.Net, .Clock, .Env, .Stdio]` | `bs_control_loop_live`, `bm_pid_mpc` | `blood run bs_ctrl_cli.main -- --self-test` (`--human`) |
| `examples/bs_nav_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_nav_planner_live`, `bm_astar_grid` | `blood run bs_nav_cli.main -- --self-test` (`--human`) |
| `examples/bs_arm_cli` | `[.Net, .Clock, .Env, .Stdio]` | `bs_arm_servo_live` | `blood run bs_arm_cli.main -- --self-test` (`--human`) |
| `examples/bs_slam_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_lidar_udp_live` | `blood run bs_slam_cli.main -- --self-test` (`--human`) |
| `examples/bs_spatial_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_spatial_audio_live` | `blood run bs_spatial_cli.main -- --self-test` (`--human`) |
| `examples/bs_master_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_master_chain_live`, `bm_dynamics_master` | `blood run bs_master_cli.main -- --self-test` (`--human`) |
| `examples/bs_pitch_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_pitch_shift_live` | `blood run bs_pitch_cli.main -- --self-test` (`--human`) |
| `examples/bs_granular_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_granular_render_live`, `bm_granular_synth`, `bm_audio_io` | `blood run bs_granular_cli.main -- --self-test` (`--human`) |
| `examples/bs_policy_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_policy_gate_live`, `bm_policy_eval` | `blood run bs_policy_cli.main -- --self-test` (`--human`) |
| `examples/bs_token_audit_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_token_audit_live`, `bm_token_claims` | `blood run bs_token_audit_cli.main -- --self-test` (`--human`; framing-only/redacted, not crypto) |
| `examples/bs_rate_cli` | `[.Net, .Clock, .Env, .Stdio]` | `bs_rate_proxy_live`, `bm_rate_governor` | `blood run bs_rate_cli.main -- --self-test` (`--human`) |
| `examples/bs_mesh_cli` | `[.Net, .Clock, .Env, .Stdio]` | `bs_mesh_router_live`, `bm_circuit_mesh` | `blood run bs_mesh_cli.main -- --self-test` (`--human`) |
| `examples/bs_peg_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_peg_file_live`, `bm_peg_parser` | `blood run bs_peg_cli.main -- --self-test` (`--human`) |
| `examples/bs_graph_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_graph_dot_live`, `bm_graph_algos` | `blood run bs_graph_cli.main -- --self-test` (`--human`) |
| `examples/bs_cron_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_cron_daemon_live`, `bm_cron_sched` | `blood run bs_cron_cli.main -- --self-test` (`--human`) |
| `examples/bs_schema_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_schema_http_live`, `bm_schema_valid` | `blood run bs_schema_cli.main -- --self-test` (`--human`) |
| `examples/bs_rf_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_rf_iq_live`, `bm_rf_dsp` | `blood run bs_rf_cli.main -- --self-test` (`--human`) |
| `examples/bs_fec_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_fec_stream_live`, `bm_fec_codec` | `blood run bs_fec_cli.main -- --self-test` (`--human`) |
| `examples/bs_ble_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_ble_scan_live`, `bm_ble_gatt` | `blood run bs_ble_cli.main -- --self-test` (`--human`; framing-only, no radio/crypto) |
| `examples/bs_can_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_can_log_live`, `bm_can_bus` | `blood run bs_can_cli.main -- --self-test` (`--human`) |
| `examples/bs_cv_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_image_cv_live`, `bm_image_cv` | `blood run bs_cv_cli.main -- --self-test` (`--human`) |
| `examples/bs_qr_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_qr_code_live`, `bm_qr_barcode` | `blood run bs_qr_cli.main -- --self-test` (`--human`) |
| `examples/bs_pdf_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_pdf_export_live`, `bm_pdf_mini` | `blood run bs_pdf_cli.main -- --self-test` (`--human`) |
| `examples/bs_color_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_color_lut_live`, `bm_color_profile` | `blood run bs_color_cli.main -- --self-test` (`--human`) |
| `examples/bs_stats_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_stats_csv_live`, `bm_stats_prob` | `blood run bs_stats_cli.main -- --self-test` (`--human`) |
| `examples/bs_matrix_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_matrix_io_live`, `bm_linalg_dense` | `blood run bs_matrix_cli.main -- --self-test` (`--human`) |
| `examples/bs_opt_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_opt_job_live`, `bm_opt_solver` | `blood run bs_opt_cli.main -- --self-test` (`--human`) |
| `examples/bs_ode_cli` | `[.Fs, .Clock, .Env, .Stdio]` | `bs_ode_trace_live`, `bm_ode_sim` | `blood run bs_ode_cli.main -- --self-test` (`--human`) |
| `examples/bs_reach_udp_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_reach_udp_live`, `bm_reach_core`, `bm_reach_kit` | `blood run bs_reach_udp_cli.main -- --self-test` (`--human`; framing-only, no transport crypto) |
| `examples/bs_reach_dnssd_cli` | `[.Net, .Clock, .Env, .Stdio]` | `bs_reach_dnssd_live`, `bm_reach_client` | `blood run bs_reach_dnssd_cli.main -- --self-test` (`--human`; redacted LAN discovery) |
| `examples/bs_reach_relay_cli` | `[.Net, .Clock, .Env, .Stdio]` | `bs_reach_relay_live`, `bm_reach_core`, `bm_reach_client` | `blood run bs_reach_relay_cli.main -- --self-test` (`--human`; framing-only opaque relay) |
| `examples/bs_reach_media_cli` | `[.Net, .Fs, .Clock, .Env, .Stdio]` | `bs_reach_media_live`, `bm_reach_media` | `blood run bs_reach_media_cli.main -- --self-test` (`--human`) |

## Requirements

- **Blood 0.0.19** (`blood` on `PATH`) and Clang 16+
- **`ffmpeg` and `ffprobe`** on `PATH` for `bs_video_live`
- **macOS 15+ arm64** for `bs_audio_live`'s CoreAudio/AudioToolbox shim (non-Apple builds compile clean fallback stubs)

## Quick Start

```sh
blood pkg lock
blood check
blood lint
BLOOD_NO_VERDICT_CACHE=1 blood test
```

## Notes

- Automated tests in `bs_net_live` and `bs_discovery_live` bind real OS loopback sockets (`127.0.0.1:0`) with no external internet dependency.
- Automated tests in `bs_video_live` generate a temporary synthetic MP4 via `ffmpeg`, probe it with `ffprobe`, decode real `BGRA`/`NV12` frames through `VideoPipe`, and delete the temp file.
- Automated tests in `bs_audio_live` perform read-only CoreAudio hardware enumeration and `AudioQueue` open/close lifecycle checks without calling `start()`, avoiding blocking macOS microphone TCC prompts in headless runs.
- Automated tests in `bs_db_live` and `bs_watch_live` use temporary files/directories under `/tmp/` cleaned up via `defer`; `bs_mqtt_live` and `bs_redis_live` bind real OS loopback sockets (`127.0.0.1:0`); `bs_audio_play` keeps output gain at `0.0` and never starts audible speaker playback.
- Automated tests in `bs_camera_live` perform read-only `AVCaptureDeviceDiscoverySession` enumeration without requesting camera permission; `bs_serial_live` exercises real kernel PTY pairs; `bs_process_live` spawns real `/bin/cat`, `/usr/bin/false`, and `python3` MCP stdio child processes.
- Automated tests in `bs_midi_live` perform read-only CoreMIDI enumeration + client create/dispose; `bs_sysinfo_live` samples live macOS host metrics; `bs_archive_live` packs/verifies/extracts/diffs real `/tmp/` directory trees; `bs_http_server` serves live `127.0.0.1:0` HTTP/SSE/static traffic with traversal tests.
- Automated tests in `bs_clipboard_live` use private `[NSPasteboard pasteboardWithUniqueName]` instances (never modifying the system clipboard); `bs_keychain_live` verifies `0600` file mode and tamper rejection under `/tmp/`; `bs_dns_server` records and re-decodes live loopback DNS `.pcap` captures; `bs_metrics_live` exercises real UDP StatsD + TCP `/metrics` sockets.
- Automated tests in `bs_audio_vqe_live` process real `/tmp/` WAV/AIFF files and verify ERLE/F0/receipts; `bs_hls_live` generates real `ffmpeg` HLS playlists & `.ts` segments served over loopback TCP; `bs_upnp_live` exercises 2-stage UDP SSDP + TCP HTTP XML with XXE/SSRF blocks; `bs_stun_live` verifies live UDP STUN bindings and HMAC-SHA256 integrity.
- Automated tests in `bs_rtsp_live` exercise real TCP RTSP 1.0 + SDP + UDP RTP v2 loopback; `bs_probe_cli`, `bs_live_hub`, and `bs_audio_bench` run real read-only hardware probes, SQLite/StatsD/Prometheus/`BLAR` self-tests, and audio VQE/loudness benchmarks with zero TCC prompts or audible playback.
- Automated tests in `bs_ws_server` and `bs_srt_live` bind real OS loopback sockets (`127.0.0.1:0`) with RFC 6455 masking/upgrade guards and deliberate UDP drop + `NAK` retransmit recovery; `bs_pcap_live` and `bs_fts_kv_live` verify on-disk `/tmp/` roundtrips and cold-start SQLite hydration cleaned up via `defer`.
- Automated tests in `bs_tcp_proxy_live`, `bs_ws_bridge_cli`, `bs_pcap_inspect_cli`, and `bs_search_cli` exercise real loopback L4 fault-injecting TCP relays, live WS<->MCP stdio child roundtrips, live DNS->`.pcap`/`.pcapng` BPF-lite flow inspection, and SQLite+FTS+KV persistence/hydration.
- Automated tests in `bs_raft_udp`, `bs_quic_udp`, `bs_tls_probe`, and `bs_rtp_rtcp_live` bind real OS loopback sockets (`127.0.0.1:0`) for 3/5-node Raft consensus, plaintext QUIC v1 framing/reassembly (non-encrypted loopback), TLS 1.3 wire-framing/downgrade-sentinel probes (non-cryptographic), and RTP/RTCP jitter/loss/SSRC checks.
- Automated tests in `bs_syslog_live`, `bs_raft_cluster_cli`, `bs_tls_inspect_cli`, and `bs_rtp_stream_cli` verify live UDP RFC 5424 syslog->BM25 search, 5-node UDP Raft partition/heal receipts, TLS 1.3 framing/HRR/downgrade/Alert inspection receipts (`framing_only:true`), and paired UDP RTP/RTCP rollover/jitter/SSRC receipts.
- Automated tests in `bs_tensor_file_live`, `bs_bpe_vocab_live`, `bs_vector_store_live`, and `bs_sandbox_exec_live` verify atomic on-disk `/tmp/` roundtrips, cold-start reloads, CRC32C tamper rejection, `O_NOFOLLOW` & path-traversal guards, cleaned up via `defer`.
- Automated tests in `bs_ai_bench_cli`, `bs_vector_cli`, `bs_sandbox_cli`, and `bs_syslog_cli` exercise end-to-end `BTNS`+`BPE`, `BANN` recall@5 & vacuum, `BXVM` fuel/host-call/CRC receipts, and live UDP RFC 5424 syslog->BM25 search receipts.
- Automated tests in `bs_control_loop_live`, `bs_nav_planner_live`, `bs_arm_servo_live`, and `bs_lidar_udp_live` verify real UDP closed-loop PID/Kalman/MPC, on-disk PGM (`P2`/`P5`) A*/LOS planning, UDP 6-DOF FK/IK/E-Stop servo safety, and UDP 2D SLAM loop-closure + atomic PGM export.
- Automated tests in `bs_ctrl_cli`, `bs_nav_cli`, `bs_arm_cli`, and `bs_slam_cli` exercise end-to-end UDP closed-loop control, PGM A*/Dijkstra/Theta* LOS planning receipts, UDP 6-DOF FK/IK/E-Stop telemetry, and UDP 2D SLAM drift relaxation + atomic PGM roundtrips.
- Automated tests in `bs_spatial_audio_live`, `bs_master_chain_live`, `bs_pitch_shift_live`, and `bs_granular_render_live` process real on-disk `/tmp/` WAV files (cleaned via `defer`) verifying HRTF ITD/ILD/FOA/IR, 4x true-peak ceilings, pitch-shift dominant frequencies, granular stereo width, `O_NOFOLLOW`, and atomic receipt writes.
- Automated tests in `bs_spatial_cli`, `bs_master_cli`, `bs_pitch_cli`, and `bs_granular_cli` exercise end-to-end binaural/FOA/IR WAV renders, 4x true-peak mastering receipts (`<= -1.0 dBTP`), `+12` st / `1.5x` PV & WSOLA renders, and granular cloud/shimmer stereo renders.
- Automated tests in `bs_policy_gate_live`, `bs_token_audit_live`, `bs_rate_proxy_live`, and `bs_mesh_router_live` bind real OS loopback sockets (`127.0.0.1:0`) and use `/tmp/` files cleaned up via `defer`; `bs_token_audit_live` performs non-cryptographic framing/claims inspection only and redacts raw tokens and signatures.
- Automated tests in `bs_policy_cli`, `bs_token_audit_cli`, `bs_rate_cli`, and `bs_mesh_cli` exercise end-to-end loopback HTTP policy gating + atomic reload, framing-only redacted JWS audit receipts (`"framing_only":true`), loopback rate limiting + AIMD shedding, and L4 mesh routing + circuit-breaker fallback.
- Automated tests in `bs_peg_file_live`, `bs_graph_dot_live`, `bs_cron_daemon_live`, and `bs_schema_http_live` use `/tmp/` files cleaned via `defer` and `127.0.0.1:0` loopback sockets verifying `O_NOFOLLOW`, traversal guards, atomic reloads preserving active state, left-recursion/fuel limits, DOT/JSON analysis exports, cron scheduling/HTTP control, and RFC 6901 HTTP schema validation (`200`/`422`/`400`/`413`).
- Automated tests in `bs_peg_cli`, `bs_graph_cli`, `bs_cron_cli`, and `bs_schema_cli` exercise end-to-end batch PEG parsing + JSON/JSONL export, DOT/edge-list graph analysis roundtrips, loopback HTTP cron scheduling + atomic reload, and loopback HTTP JSON Schema validation (`200`/`422`/`400`/`413`) + `$ref` cycle guards.
- Automated tests in `bs_rf_iq_live`, `bs_fec_stream_live`, `bs_ble_scan_live`, and `bs_can_log_live` use `/tmp/` files cleaned via `defer` and `127.0.0.1:0` loopback UDP/TCP sockets verifying `.cf32`/`.cu8` IQ + `BRFQ` PSD/demod, live `RS(255,223)`/`SECDED`/`Viterbi` corruption healing, framing-only `BBLE`/`.pcap` DLT 256 & ATT/GATT roundtrips (`"framing_only":true`), and `candump`/CAN-FD DBC + ISO-TP reassembly.
- Automated tests in `bs_rf_cli`, `bs_fec_cli`, `bs_ble_cli`, and `bs_can_cli` exercise end-to-end `.cf32`/`.cu8` + `BRFQ` UDP RF pipelines, disk & UDP `RS(255,223)`/`SECDED`/`Viterbi` healing, framing-only BLE capture + UDP/TCP ATT receipts (`"framing_only":true`), and `candump`/CAN-FD + ISO-TP SN-wrap reassembly.
- Automated tests in `bs_image_cv_live`, `bs_qr_code_live`, `bs_pdf_export_live`, and `bs_color_lut_live` use `/tmp/` files cleaned via `defer` verifying `O_NOFOLLOW`, traversal guards, Netpbm CV overlays, QR/barcode disk roundtrips & RS/BCH recovery, PDF `xref` verification/tamper rejection, `.cube` 3D LUT PPM grading, and WCAG/APCA/DeltaE2000 palette audits.
- Automated tests in `bs_cv_cli`, `bs_qr_cli`, `bs_pdf_cli`, and `bs_color_cli` exercise end-to-end PGM/PPM CV overlay pipelines, V3-M QR + RS/BCH recovery + EAN-13/Code-128B label sheets, multi-page `%PDF-1.4` generation + tampered `xref` directory audits, and `.cube` 3D LUT grading + PostIndustrial WCAG/APCA/DeltaE2000 audits.
- Automated tests in `bs_stats_csv_live`, `bs_matrix_io_live`, `bs_opt_job_live`, and `bs_ode_trace_live` use `/tmp/` files cleaned via `defer` verifying `O_NOFOLLOW`, traversal guards, CSV statistical inference, Matrix Market LU/Cholesky/QR/Eig/SVD solvers, `.optjob` LP/nonlinear batch runs, and `.odesim` RK45/Verlet/stiff CSV/JSONL trajectory reloads & invariant conservation.
- Automated tests in `bs_stats_cli`, `bs_matrix_cli`, `bs_opt_cli`, and `bs_ode_cli` exercise end-to-end CSV stats/OLS/bootstrap JSON+MD reports, `.mtx` LU/Cholesky/QR/Eig/SVD decompositions, `.optjob` LP/BFGS/PGD/Brent batch runs, and `.odesim` Kepler Velocity-Verlet/Lorenz Hermite/stiff Dahlquist/event traces.
- Automated tests in `bs_reach_udp_live`, `bs_reach_dnssd_live`, `bs_reach_relay_live`, and `bs_reach_media_live` bind real `127.0.0.1:0` UDP/TCP sockets and `/tmp/` files cleaned via `defer` verifying fail-closed `AcceptGate` (`4001..4009`, `"framing_only":true`), redacted DNS-SD `_reach._udp.local` discovery, stand-alone `Door`/`Hop` opaque relay, and AES67 L24/L16 RTP + chunked video + `.sdp` I/O.
- Automated tests in `bs_reach_udp_cli`, `bs_reach_dnssd_cli`, `bs_reach_relay_cli`, and `bs_reach_media_cli` exercise end-to-end Reach `AcceptGate` + kit conformance, redacted `_reach._udp.local` browse + `ConnectRace`/`RouteMemory`, stand-alone `DoorRelay`/`HopForwarder` opaque forwarding, and AES67 L24 wrap + out-of-order video + SDP receipts (`"framing_only":true`).

## License

MIT — see [LICENSE](LICENSE).
