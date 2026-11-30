# Native OBS Study Timelapse plugin

This is the native C++/Qt OBS Studio extension. It adds a dock panel at **Docks → Study Timelapse**.

## What it does

1. Press **Start Study Timelapse** once.
2. OBS records only the configurable normal-speed introduction.
3. OBS stops that short recording automatically and switches to periodic screenshots of the main Program output.
4. Press **Stop & Export MP4** once. The plugin waits for any in-flight screenshot and runs FFmpeg.
5. One 1080 × 1920 (9:16) MP4 is saved in the session folder.

The study/timelapse phase is not recorded as continuous video. There is no Timelapse Switch dependency and no manual recording batches.

## Settings in the dock

- Normal-speed introduction: 0–3,600 seconds (0 skips the intro)
- Screenshot interval: 0.50–60 seconds
- Maximum total session duration: 0–10,080 minutes (0 means manual Stop; the limit includes the intro)
- Final output frame rate: 24–60 FPS
- Session output folder
- FFmpeg executable path
- Keep or delete intermediate intro/screenshots after successful export

Defaults are 10 seconds, 2.82 seconds, unlimited duration, and 30 FPS.

## macOS installation

The GitHub Actions workflow builds a universal macOS plugin bundle (Apple Silicon and Intel) using the official OBS plugin build environment.

1. Open the repository's **Actions** tab.
2. Open the latest successful **Build native OBS plugin (macOS)** run.
3. Download the `study-timelapse-obs-macos-universal` artifact and unzip it.
4. Copy the `study-timelapse-obs.plugin` bundle into:

   `~/Library/Application Support/obs-studio/plugins/`

5. Install FFmpeg if necessary:

   ```bash
   brew install ffmpeg
   ```

6. Restart OBS Studio. Open **Docks → Study Timelapse**.

If macOS blocks the plugin because it is unsigned, use a locally built copy or inspect the quarantine/signing status before allowing it. Do not disable Gatekeeper globally.

## OBS scene setup

- Set the OBS base canvas and output to **1080 × 1920** for a portrait result.
- Put your display/window capture, webcam, and any visible timer overlay in the same Program scene.
- The plugin captures the main OBS Program output, so anything visible there appears in both the intro and the screenshots.
- Configure the OBS recording path/format normally. The plugin moves the completed intro recording into that session's folder after OBS reports that recording has stopped.

## Important behavior and limitations

- The intro retains its OBS-recorded audio. The screenshot timelapse part is silent.
- Screenshots capture the OBS main/Program output, not the OBS dock UI.
- The first screenshot is requested immediately after the intro; later captures follow the configured interval.
- Keep OBS open and the Mac awake until FFmpeg finishes.
- Use a short test session before relying on it for a long study block.
- If export fails, the source intro and screenshots are retained, and the session folder contains `ffmpeg-assembly.log`.
- The macOS build is produced by GitHub Actions. A source commit alone is not an installer; download the build artifact after the workflow succeeds.

## Build configuration

The native project is in `native/`. The workflow checks out the upstream `obsproject/obs-plugintemplate` build environment, injects this plugin's CMake/buildspec/source files, and builds a universal .plugin bundle.

The earlier Lua script and standalone timer browser sources remain in the repository as legacy/optional assets. The native plugin is the intended OBS UI.
