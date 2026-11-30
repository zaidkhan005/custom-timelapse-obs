# Study Timelapse for OBS Studio

A one-click OBS timelapse project for macOS. The primary version is now a **native OBS Studio plugin** with its own dock panel.

## Native OBS extension

Open **Docks → Study Timelapse** in OBS after installing the macOS plugin build.

- One Start button
- Customizable normal-speed introduction duration
- Automatic transition from intro recording to periodic screenshots
- Customizable screenshot interval and maximum session duration
- One Stop button that assembles one final MP4 automatically
- Portrait 1080 × 1920 (9:16) output
- No Timelapse Switch plugin
- The study phase is not recorded as continuous video

**Native plugin source and build files:** [native/](native/)

**Installation/build guide:** [native/README.md](native/README.md)

**Build workflow:** [.github/workflows/native-plugin-macos.yml](.github/workflows/native-plugin-macos.yml)

The workflow builds an Apple Silicon + Intel macOS plugin artifact. Download it from the latest successful run in the repository's **Actions** tab.

## Optional timer browser sources

The repository also includes OBS Browser Source timers in [timers/](timers/):

- [Pomodoro timer](timers/study_pomodoro_timer_obs.html)
- [Elapsed study timer](timers/study_elapsed_timer_obs.html)

Add the timer you prefer as a Browser Source and place it in the same Program scene as your screen and webcam captures.

The Pomodoro timer supports adjustable focus, short-break, and long-break durations; configurable long-break frequency; automatic or manual phase changes; Pause/Resume; Skip; and Reset Cycle. It saves its active phase and real-time deadline so it can recover after a Browser Source reload. Its controls sit below the 1080 × 1920 video canvas and are accessible through **Right-click Browser Source → Interact**.

**Pomodoro setup guide:** [timers/README.md](timers/README.md).

## Legacy Lua controller

The original plugin-free Lua controller remains at [obs_one_click_study_timelapse.lua](obs_one_click_study_timelapse.lua). The native dock plugin is now the recommended way to use the workflow.

## Default settings

| Setting | Default |
|---|---:|
| Normal intro | 10 seconds |
| Screenshot interval | 2.82 seconds |
| Maximum session duration | Unlimited (manual Stop) |
| Final frame rate | 30 FPS |
| Output | 1080 × 1920 portrait |
| Intermediate files | Deleted after successful export |

The intro video keeps its audio. The screenshot-based timelapse segment is silent.

## Requirements

- OBS Studio 30 or newer (the native build uses the OBS 31.1.1 development SDK)
- FFmpeg installed on macOS: `brew install ffmpeg`
- macOS screen recording and camera permissions granted to OBS as appropriate
- Keep OBS open and the Mac awake until final export completes

## License

See [LICENSE](LICENSE). OBS Studio and the upstream OBS plugin build environment are separate projects with their own licences.
