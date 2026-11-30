# One-Click Study Timelapse for OBS (macOS)

A small, plugin-free OBS Lua script that records **only the normal-speed introduction** and then captures periodic still screenshots for the timelapse. When you press Stop, it automatically assembles one final MP4. The study portion is **not recorded as continuous video**.

## What happens when you use it

1. Press **START STUDY TIMELAPSE** once in OBS's Scripts window.
2. OBS records the complete Program output (screen, webcam, and any visible timer overlay) at normal speed for the configured introduction duration.
3. The script automatically stops that short recording and switches to screenshots at your chosen interval.
4. Press **STOP & EXPORT FINAL MP4** once. The script waits for any pending screenshot and launches FFmpeg automatically.
5. One 1080 × 1920 (9:16) MP4 is saved inside a timestamped session folder.

There is no Timelapse Switch plugin and no manually managed recording batches. The intro file and still frames are intermediate assets created automatically. By default, the script removes those intermediates only after a successful export. If export fails, it preserves them and writes an FFmpeg log for recovery.

## Default settings

| Setting | Default | Description |
|---|---:|---|
| Normal-speed introduction | 10 seconds | Duration of the only video-recorded part |
| Screenshot interval | 2,820 ms | Time between still captures during the timelapse |
| Maximum total session duration | 0 (unlimited) | Minutes from Start, including the intro; 0 means Stop manually |
| Final video FPS | 30 | One captured still becomes one output frame |
| Output frame | 1080 × 1920 | Portrait 9:16 |
| Keep intermediate files | Off | Retain intro and images after successful export when enabled |

For a four-hour session, a 2.82-second screenshot interval at 30 FPS produces approximately 5,107 still frames and a timelapse segment around 2 minutes 50 seconds, plus the normal-speed introduction. Approximate formula:

`timelapse seconds ≈ (study seconds ÷ screenshot interval seconds) ÷ output FPS`

## Requirements

- OBS Studio 29 or newer. OBS added the screenshot-taken frontend event and last-screenshot API in version 29.
- FFmpeg installed on the Mac.
- macOS Screen Recording and Camera permissions granted to OBS (as applicable to your scene).
- Keep the Mac awake and connected to power for long sessions.

Install FFmpeg with Homebrew:

```bash
brew install ffmpeg
```

Typical Apple Silicon path: `/opt/homebrew/bin/ffmpeg`  
Typical Intel Homebrew path: `/usr/local/bin/ffmpeg`

## Installation

1. Download or clone this repository.
2. Open OBS → **Tools → Scripts**.
3. Click **+** and select `obs_one_click_study_timelapse.lua`.
4. In the script settings, confirm the FFmpeg executable path. On Apple Silicon it is usually `/opt/homebrew/bin/ffmpeg`.
5. Choose the session output folder or keep the default `~/Movies/StudyTimelapseSessions`.
6. Adjust the introduction seconds, screenshot interval, maximum session duration, FPS, and whether to keep intermediate files.
7. Click Apply. Open **Tools → Scripts** whenever you need the Start and Stop buttons.

## OBS scene setup (screen + webcam + optional timer)

- Create a scene containing your Display Capture or Window Capture, Video Capture Device, and optional browser-source timer.
- Arrange the sources on a portrait canvas. For a 1080 × 1920 file, set OBS's base canvas to 1080 × 1920 and configure the output resolution accordingly.
- The script captures the OBS **main/Program output**, not a separate webcam file. Everything visible in that output is included in the intro and the screenshots.
- Optional timer browser-source files are in [`timers/`](timers/). Add one as a Browser Source and size/position it in your scene. Configure its controls before starting; controls visible on the scene will be burned into the exported video unless you hide them in the timer page itself.

## Notes and limitations

- The screenshot phase is silent. The intro keeps its recorded audio; the timelapse section has no audio because it is made from still images.
- The screenshot interval is approximate. OBS scheduling and disk-write time can add small timing variation.
- The first screenshot is taken immediately after the intro ends. After that, captures are scheduled at the chosen interval.
- Do not manually take OBS screenshots during a timelapse session; the script relies on OBS's screenshot-completed event to collect its own captures.
- Do not unload the script or quit OBS during a session or export. Keep the Mac awake.
- The script makes a session folder for every run. If FFmpeg export fails, inspect `ffmpeg-assembly.log` in that folder; the intro and frames will be left intact.
- On your first run, test with a short session before relying on it for a long study block.

## Official API references

- [OBS Frontend API](https://docs.obsproject.com/reference-frontend-api) — recording controls, screenshot capture, screenshot completion event, and last-screenshot/recording paths.
- [OBS scripting documentation](https://docs.obsproject.com/scripting) — Lua scripting and timer callbacks.
- [OBS platform helpers](https://docs.obsproject.com/reference-libobs-util-platform) — timing and filesystem helpers used by the script.

## License

MIT. See [`LICENSE`](LICENSE). OBS Studio and FFmpeg are separate projects with their own licenses.
