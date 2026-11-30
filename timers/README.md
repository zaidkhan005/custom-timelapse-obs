# Pomodoro timer for OBS Browser Source

This timer is designed to sit in the same portrait OBS scene as your screen and webcam. Its timer card appears in the video; its settings and buttons are positioned below the 9:16 canvas so they are not burned into the exported video.

## OBS Browser Source setup

1. Add a **Browser Source** to your study scene.
2. Set its width to **1080** and height to **2360**.
3. Set the local file to `study_pomodoro_timer_obs.html` from this folder.
4. Position the Browser Source at the top-left of the 1080 × 1920 scene canvas (X = 0, Y = 0; do not fit or stretch it to the canvas).
5. Keep your OBS base canvas and output at **1080 × 1920**.
6. Right-click the Browser Source and choose **Interact** to use its controls. The control panel is below the video area in the Interact page.

The timer display card is within the top 1920 pixels. The controls begin below that area, at about Y = 1942. They are available in Interact but outside the 1080 × 1920 Program canvas, so they are not included in the exported video.

## Controls

- **Focus**: 1–180 minutes (default 25)
- **Short break**: 1–60 minutes (default 5)
- **Long break**: 1–90 minutes (default 15)
- **Long break after**: 2–8 completed focus blocks (default 4)
- **Automatically start the next phase**: enabled by default
- **Apply settings**: applies validated values. When a phase is running, it preserves the same percentage of progress using the new duration.
- **Start / Pause / Resume**: one button toggles the timer.
- **Reset cycle**: resets to the first focus block and clears the completed-session count.
- **Skip phase**: goes to the next phase. Skipping a focus block counts it as completed for long-break scheduling.

Keyboard shortcuts when the Interact window is focused:
- Space: Start / Pause / Resume
- R: Reset cycle
- N: Skip phase

## Reload recovery

The timer saves its settings, current phase, completed focus count, and running deadline in browser local storage. If OBS reloads the Browser Source while a timer is running, the countdown is restored against the real clock instead of restarting from the beginning.

If browser storage is disabled or cleared, the timer still works during the current page session, but it cannot restore a previous cycle after a reload.

## Display and audio

The video overlay shows the current phase, focus-session count, countdown, and progress bar. Focus and break phases use different accent colors. The timer does not play audible alerts; use the on-screen countdown and phase label.

## Test before a long study session

Open Interact, set short test values (for example 1 minute focus, 1 minute short break, 2 minutes long break after 2 focus blocks), Apply settings, and test Pause/Resume, Skip phase, Reset cycle, automatic transitions, and a Browser Source refresh.
