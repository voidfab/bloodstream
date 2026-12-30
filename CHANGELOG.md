# Changelog

## Unreleased

### Loudness measurement

Loudness is now measured with `bm_audio_meter` from BloodMagic (commit 7c1bb011, after 4.0.0) in place of `bm_audio_lufs`. BloodMagic checks that
meter against the EBU test signals (Tech 3341 and Tech 3342). Some figures move slightly. The differences below are
from twelve test files at 44.1, 48 and 96 kHz.

| Figure | What changed | Largest difference seen |
| --- | --- | --- |
| Integrated loudness, 48 kHz | nothing | 0.0000 LU |
| Integrated loudness, other rates | the level now matches 48 kHz; it drifted with the rate before | 0.0216 LU at 96 kHz, 0.0038 LU at 44.1 kHz |
| Highest momentary loudness | read every 10 ms, not every 100 ms | 0.0838 LU |
| Highest short-term loudness | read every 10 ms, not every 100 ms | 0.0244 LU |
| Loudness range | nearest value, not between two values | 0.0457 LU |
| True peak | a longer filter | 0.1122 dB higher |
| True peak in the last few samples of a file | now counted | 0.7524 dB higher |

A file whose true peak was just under the ceiling can now fail. A file at another rate than 48 kHz that sat within about
0.02 LU of a loudness limit can change its result either way. `lufs normalize` aims for the same targets and can apply
slightly less gain where the true peak limits it.

`bs_audio_play` and `bs_audio_live` already used `bm_audio_meter` and move to the same version. Their figures for whole
files change by the same amounts, except that their momentary and short-term loudness are the last reading of the file,
which moved by up to 0.1610 LU and 0.1181 LU. Their EBU R 128 limits are below.

### EBU R 128 tolerance

- Finished files are still held to 0.5 LU. This is our own limit: EBU R 128 (2023) sets none for them.
- `lufs measure` and `lufs audit-dir` accept `--live`, which allows 1.0 LU. EBU R 128 permits that only where the target
  is not achievable practically, for example live programmes.
- They also accept `--strict`, which allows 0.2 LU, the allowance EBU R 128 gives for measurement errors, for example in
  quality control.
- `bs_audio_play` now holds EBU R 128 files to 0.5 LU, not 1.0 LU. A file between 0.5 and 1.0 LU from the target passed
  before and now fails.
- `bs_audio_live` keeps 1.0 LU, because it measures live audio. That includes `analyze_wav_bytes`; check finished files
  with `bs_audio_play`.
- JSON output names the tolerance only when one of these options is used. Everything else keeps its layout.
