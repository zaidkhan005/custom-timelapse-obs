-- One-click Study Timelapse for OBS Studio (macOS-focused)
--
-- Workflow:
--   1) Start button records ONLY the configurable normal-speed introduction.
--   2) When the intro ends, OBS recording stops automatically.
--   3) OBS then takes periodic screenshots of the complete program output
--      (screen + webcam + timer overlay) until the user presses Stop or the
--      optional session-duration limit is reached.
--   4) On Stop, FFmpeg combines the intro and image sequence into ONE 9:16 MP4.
--
-- The study/timelapse phase is NOT continuously video-recorded.
-- Requires OBS 29+ (frontend screenshot event/API) and FFmpeg.
-- No third-party OBS plugin required.

obs = obslua

local DEFAULT_INTRO_SECONDS = 10
local DEFAULT_INTERVAL_MS = 2820
local DEFAULT_MAX_MINUTES = 0 -- 0 = no automatic duration limit
local DEFAULT_FPS = 30
local DEFAULT_KEEP_INTERMEDIATES = false

local intro_seconds = DEFAULT_INTRO_SECONDS
local interval_ms = DEFAULT_INTERVAL_MS
local max_session_minutes = DEFAULT_MAX_MINUTES
local output_fps = DEFAULT_FPS
local output_dir = ""
local ffmpeg_path = "ffmpeg"
local keep_intermediates = DEFAULT_KEEP_INTERMEDIATES

local state = "idle"
local session_dir = nil
local frames_dir = nil
local intro_path = nil
local intro_was_moved = false
local final_path = nil
local ffmpeg_log_path = nil
local ffmpeg_status_path = nil
local frame_count = 0
local frame_extension = nil
local capture_pending = false
local capture_pending_since_ns = 0
local next_capture_ns = 0
local session_started_ns = 0
local intro_started_ns = 0
local intro_transition_after_stop = false
local session_timer_running = false
local assembly_timer_running = false
local current_session_id = nil

local TICK_MS = 100
local SCREENSHOT_TIMEOUT_NS = 12 * 1000000000

local function log_info(message)
    obs.script_log(obs.LOG_INFO, "[Study Timelapse] " .. tostring(message))
end

local function log_warn(message)
    obs.script_log(obs.LOG_WARNING, "[Study Timelapse] " .. tostring(message))
end

local function log_error(message)
    obs.script_log(obs.LOG_ERROR, "[Study Timelapse] " .. tostring(message))
end

local function now_ns()
    return obs.os_gettime_ns()
end

local function shell_quote(value)
    local s = tostring(value or "")
    return "'" .. s:gsub("'", "'\\''") .. "'"
end

local function path_join(a, b)
    if a:sub(-1) == "/" then return a .. b end
    return a .. "/" .. b
end

local function detect_default_output_dir()
    local home = os.getenv("HOME") or "."
    return path_join(home, "Movies/StudyTimelapseSessions")
end

local function detect_ffmpeg()
    local candidates = {
        "/opt/homebrew/bin/ffmpeg", -- Apple Silicon Homebrew
        "/usr/local/bin/ffmpeg",    -- Intel Homebrew
        "/opt/local/bin/ffmpeg"     -- MacPorts
    }
    for _, candidate in ipairs(candidates) do
        if obs.os_file_exists(candidate) then return candidate end
    end
    return "ffmpeg"
end

local function command_succeeded(a, b, c)
    return a == true or a == 0 or c == 0
end

local function ffmpeg_is_available()
    if ffmpeg_path == nil or ffmpeg_path == "" then
        return false
    end
    local cmd = shell_quote(ffmpeg_path) .. " -version >/dev/null 2>&1"
    local a, b, c = os.execute(cmd)
    return command_succeeded(a, b, c)
end

local function ensure_directory(path)
    local result = obs.os_mkdirs(path)
    -- OBS os_mkdirs returns 0 on success and 1 if the directory already exists.
    if result == 0 or result == 1 then return true end
    -- Some builds may return a boolean. Check by writing a probe file as a fallback.
    local probe = path_join(path, ".study_timelapse_write_test")
    local f = io.open(probe, "wb")
    if f then
        f:write("ok")
        f:close()
        os.remove(probe)
        return true
    end
    return false
end

local function copy_file(source, destination)
    local input = io.open(source, "rb")
    if not input then return false, "Cannot open intro recording: " .. tostring(source) end
    local output = io.open(destination, "wb")
    if not output then
        input:close()
        return false, "Cannot create intro copy: " .. tostring(destination)
    end
    while true do
        local chunk = input:read(1024 * 1024)
        if not chunk then break end
        local ok, err = output:write(chunk)
        if not ok then
            input:close()
            output:close()
            os.remove(destination)
            return false, "Could not copy intro recording: " .. tostring(err)
        end
    end
    input:close()
    local ok, err = output:close()
    if not ok then
        os.remove(destination)
        return false, "Could not finish copying intro recording: " .. tostring(err)
    end
    return true
end

local function move_intro_into_session(source)
    if source == nil or source == "" or not obs.os_file_exists(source) then
        return nil, false
    end

    local ext = source:match("%.([%w]+)$") or "mkv"
    local destination = path_join(session_dir, "normal_intro." .. ext)

    local renamed = os.rename(source, destination)
    if renamed then
        return destination, true
    end

    local copied = copy_file(source, destination)
    if copied then
        os.remove(source)
        return destination, true
    end

    log_warn("Could not move/copy the intro into the session folder; using the original OBS recording path.")
    return source, false
end

local function write_session_info()
    local info_path = path_join(session_dir, "session-info.txt")
    local f = io.open(info_path, "w")
    if not f then return end
    f:write("OBS One-click Study Timelapse\n")
    f:write("Session ID: " .. tostring(current_session_id) .. "\n")
    f:write("Normal intro seconds: " .. tostring(intro_seconds) .. "\n")
    f:write("Screenshot interval milliseconds: " .. tostring(interval_ms) .. "\n")
    f:write("Maximum session minutes (0 = unlimited): " .. tostring(max_session_minutes) .. "\n")
    f:write("Output FPS: " .. tostring(output_fps) .. "\n")
    f:write("Canvas/export target: 1080x1920 (9:16)\n")
    f:close()
end

local function stop_session_timer()
    if session_timer_running then
        obs.timer_remove(session_tick)
        session_timer_running = false
    end
end

local function stop_assembly_timer()
    if assembly_timer_running then
        obs.timer_remove(assembly_poll)
        assembly_timer_running = false
    end
end

local function finish_idle(message)
    stop_session_timer()
    stop_assembly_timer()
    state = "idle"
    capture_pending = false
    intro_transition_after_stop = false
    if message then log_info(message) end
end

local function cleanup_intermediates()
    if keep_intermediates then
        log_info("Keeping the intro and captured frames as requested.")
        return
    end
    if frames_dir then
        -- The path is generated by this script inside the selected output folder.
        os.execute("rm -rf " .. shell_quote(frames_dir) .. " >/dev/null 2>&1")
    end
    if intro_path and intro_was_moved then
        os.remove(intro_path)
    end
end

local function start_assembly()
    if state == "assembling" then return end
    stop_session_timer()

    if not intro_path or not obs.os_file_exists(intro_path) then
        state = "idle"
        log_error("The normal-speed intro file could not be found. No final video was assembled.")
        return
    end

    final_path = path_join(session_dir, "StudyTimelapse_" .. tostring(current_session_id) .. ".mp4")
    ffmpeg_log_path = path_join(session_dir, "ffmpeg-assembly.log")
    ffmpeg_status_path = path_join(session_dir, ".ffmpeg-exit-status")
    os.remove(ffmpeg_status_path)

    local width, height = 1080, 1920
    local fps = math.max(1, math.min(60, tonumber(output_fps) or 30))
    local vf_intro = string.format(
        "[0:v:0]fps=%d,scale=%d:%d:force_original_aspect_ratio=decrease,pad=%d:%d:(ow-iw)/2:(oh-ih)/2,setsar=1,format=yuv420p[v0]",
        fps, width, height, width, height)

    local args
    if frame_count > 0 and frame_extension then
        local sequence = path_join(frames_dir, "frame_%06d." .. frame_extension)
        local graph = vf_intro .. ";" .. string.format(
            "[1:v:0]fps=%d,scale=%d:%d:force_original_aspect_ratio=decrease,pad=%d:%d:(ow-iw)/2:(oh-ih)/2,setsar=1,format=yuv420p[v1];[v0][v1]concat=n=2:v=1:a=0[v]",
            fps, width, height, width, height)

        args = " -hide_banner -y -i " .. shell_quote(intro_path) ..
            " -framerate " .. tostring(fps) .. " -start_number 1 -i " .. shell_quote(sequence) ..
            " -filter_complex " .. shell_quote(graph) ..
            " -map " .. shell_quote("[v]") .. " -map " .. shell_quote("0:a?") ..
            " -c:v libx264 -preset veryfast -crf 20 -pix_fmt yuv420p" ..
            " -c:a aac -b:a 128k -movflags +faststart " .. shell_quote(final_path)
    else
        local graph = vf_intro:gsub("%[0:v:0%]", ""):gsub("%[v0%]$", "")
        args = " -hide_banner -y -i " .. shell_quote(intro_path) ..
            " -vf " .. shell_quote(graph) ..
            " -map 0:v:0 -map " .. shell_quote("0:a?") ..
            " -c:v libx264 -preset veryfast -crf 20 -pix_fmt yuv420p" ..
            " -c:a aac -b:a 128k -movflags +faststart " .. shell_quote(final_path)
    end

    local command = shell_quote(ffmpeg_path) .. args
    -- Run FFmpeg outside OBS's UI thread. The status marker is written only after FFmpeg exits.
    local wrapper = "( " .. command .. " > " .. shell_quote(ffmpeg_log_path) ..
        " 2>&1; rc=$?; printf '%s\\n' \"$rc\" > " .. shell_quote(ffmpeg_status_path) ..
        " ) </dev/null >/dev/null 2>&1 &"

    local a, b, c = os.execute(wrapper)
    if a == nil or (a ~= true and a ~= 0 and c ~= 0) then
        state = "idle"
        log_error("Could not launch FFmpeg. Check the FFmpeg path in script settings.")
        return
    end

    state = "assembling"
    obs.timer_add(assembly_poll, 1000)
    assembly_timer_running = true
    log_info("Assembling one final 1080x1920 MP4. This may take a little while; keep OBS open until export completes.")
end

function assembly_poll()
    if state ~= "assembling" then
        stop_assembly_timer()
        return
    end
    local f = io.open(ffmpeg_status_path, "r")
    if not f then return end
    local status = tonumber((f:read("*a") or ""):match("%d+"))
    f:close()
    stop_assembly_timer()

    if status == 0 and obs.os_file_exists(final_path) then
        log_info("Export complete: " .. final_path)
        cleanup_intermediates()
        finish_idle("Ready for the next study session.")
    else
        log_error("FFmpeg assembly failed. Your intro and frame files have been kept. See: " .. tostring(ffmpeg_log_path))
        finish_idle("Assembly failed; source files were preserved for recovery.")
    end
end

local function finalize_after_intro_stop()
    local recorded = obs.obs_frontend_get_last_recording()
    if recorded == nil or recorded == "" then
        log_error("OBS stopped the intro recording, but did not report its saved file path. Check OBS recording output and logs.")
        finish_idle("Session stopped without an intro file.")
        return
    end
    intro_path, intro_was_moved = move_intro_into_session(recorded)
    if not intro_path then
        log_error("Could not locate or move the intro recording: " .. tostring(recorded))
        finish_idle("Session stopped without an intro file.")
        return
    end

    if intro_transition_after_stop then
        state = "timelapse"
        capture_pending = false
        next_capture_ns = now_ns() -- take the first frame as soon as the intro ends
        if not session_timer_running then
            obs.timer_add(session_tick, TICK_MS)
            session_timer_running = true
        end
        log_info("Normal introduction complete. Timelapse screenshot capture has started.")
    else
        start_assembly()
    end
end

local function stop_intro_recording(continue_to_timelapse)
    if state == "stopping_intro" then return end
    intro_transition_after_stop = continue_to_timelapse
    state = "stopping_intro"
    stop_session_timer()
    if obs.obs_frontend_recording_active() then
        obs.obs_frontend_recording_stop()
    else
        -- Recording may still be starting. The frontend event will complete this transition.
        log_info("Waiting for OBS to finish starting/stopping the short introduction recording.")
    end
end

local function stop_timelapse_capture()
    if state ~= "timelapse" then return end
    state = "stopping_timelapse"
    if capture_pending then
        -- Keep the timer alive briefly so a delayed/missing screenshot event cannot
        -- leave the session stuck forever after the user presses Stop.
        log_info("Waiting for the current screenshot to finish before assembling.")
    else
        stop_session_timer()
        start_assembly()
    end
end

function session_tick()
    if state == "starting_intro" then
        -- The recording-started event changes the state to intro.
        if now_ns() - session_started_ns > 15000000000 and not obs.obs_frontend_recording_active() then
            finish_idle("OBS did not start recording. Check your recording settings and permissions.")
        end
        return
    end

    local now = now_ns()
    if max_session_minutes > 0 and (now - session_started_ns) >= max_session_minutes * 60 * 1000000000 then
        log_info("Maximum session duration reached.")
        if state == "intro" then
            stop_intro_recording(false)
        elseif state == "timelapse" then
            stop_timelapse_capture()
        end
        return
    end

    if state == "intro" then
        if (now - intro_started_ns) >= intro_seconds * 1000000000 then
            stop_intro_recording(true)
        end
        return
    end

    if state == "stopping_timelapse" then
        if capture_pending and (now - capture_pending_since_ns) > SCREENSHOT_TIMEOUT_NS then
            capture_pending = false
            log_warn("The final screenshot timed out; assembling with the frames already saved.")
        end
        if not capture_pending then
            stop_session_timer()
            start_assembly()
        end
        return
    end

    if state == "timelapse" then
        if capture_pending and (now - capture_pending_since_ns) > SCREENSHOT_TIMEOUT_NS then
            capture_pending = false
            log_warn("A screenshot event did not arrive in time. Capture will continue with the next interval.")
        end
        if not capture_pending and now >= next_capture_ns then
            capture_pending = true
            capture_pending_since_ns = now
            next_capture_ns = now + interval_ms * 1000000
            obs.obs_frontend_take_screenshot()
        end
    end
end

local function begin_session()
    if state ~= "idle" then
        log_warn("A session is already active or exporting. Current state: " .. tostring(state))
        return true
    end
    if obs.obs_frontend_recording_active() then
        log_error("OBS is already recording. Stop the existing recording before starting a study session.")
        return true
    end
    if max_session_minutes > 0 and max_session_minutes * 60 <= intro_seconds then
        log_error("Maximum session duration must be longer than the normal introduction, or set it to 0 for manual stop.")
        return true
    end
    if not ffmpeg_is_available() then
        log_error("FFmpeg was not found at '" .. tostring(ffmpeg_path) .. "'. Install it with Homebrew (brew install ffmpeg) and set its path in this script's settings.")
        return true
    end

    local root = output_dir
    if root == nil or root == "" then root = detect_default_output_dir() end
    if not ensure_directory(root) then
        log_error("Cannot create or write to the output folder: " .. tostring(root))
        return true
    end

    current_session_id = os.date("%Y%m%d_%H%M%S")
    session_dir = path_join(root, "Study_" .. current_session_id)
    frames_dir = path_join(session_dir, "frames")
    if not ensure_directory(session_dir) or not ensure_directory(frames_dir) then
        log_error("Could not create the session and frames folders inside: " .. tostring(root))
        return true
    end

    frame_count = 0
    frame_extension = nil
    capture_pending = false
    intro_path = nil
    intro_was_moved = false
    final_path = nil
    intro_transition_after_stop = false
    session_started_ns = now_ns()
    intro_started_ns = 0
    state = "starting_intro"
    write_session_info()

    obs.obs_frontend_recording_start()
    obs.timer_add(session_tick, TICK_MS)
    session_timer_running = true

    log_info(string.format(
        "Start pressed. Intro: %d sec; screenshot interval: %.2f sec; session limit: %s; output FPS: %d. Only the intro is video-recorded.",
        intro_seconds, interval_ms / 1000,
        max_session_minutes == 0 and "unlimited/manual stop" or (tostring(max_session_minutes) .. " min"),
        output_fps))
    log_info("Session folder: " .. session_dir)
    return true
end

local function stop_session()
    if state == "idle" then
        log_warn("No active study session.")
        return true
    end
    if state == "assembling" or state == "stopping_timelapse" or state == "stopping_intro" then
        log_warn("The session is already stopping or exporting. Please let it finish.")
        return true
    end
    if state == "starting_intro" then
        -- If Stop is pressed before OBS reports RECORDING_STARTED, the event handler
        -- will stop the intro as soon as the recording starts.
        intro_transition_after_stop = false
        state = "stop_requested_while_starting"
        log_info("Stop requested while OBS was starting the introduction.")
        return true
    end
    if state == "intro" then
        stop_intro_recording(false)
        return true
    end
    if state == "timelapse" then
        stop_timelapse_capture()
        return true
    end
    log_warn("Stop is not available in the current state: " .. tostring(state))
    return true
end

function start_button(props, property)
    return begin_session()
end

function stop_button(props, property)
    return stop_session()
end

function frontend_event(event, private_data)
    if event == obs.OBS_FRONTEND_EVENT_RECORDING_STARTED then
        if state == "starting_intro" then
            state = "intro"
            intro_started_ns = now_ns()
            log_info("Normal-speed introduction recording started.")
        elseif state == "stop_requested_while_starting" then
            state = "intro"
            intro_started_ns = now_ns()
            stop_intro_recording(false)
        end
        return
    end

    if event == obs.OBS_FRONTEND_EVENT_RECORDING_STOPPED then
        if state == "stopping_intro" then
            finalize_after_intro_stop()
        elseif state == "stop_requested_while_starting" then
            -- Defensive fallback if the recording stops before the started event is processed.
            state = "stopping_intro"
            intro_transition_after_stop = false
            finalize_after_intro_stop()
        end
        return
    end

    if event == obs.OBS_FRONTEND_EVENT_SCREENSHOT_TAKEN then
        if not capture_pending or (state ~= "timelapse" and state ~= "stopping_timelapse") then
            return
        end
        local old_path = obs.obs_frontend_get_last_screenshot()
        if old_path == nil or old_path == "" or not obs.os_file_exists(old_path) then
            capture_pending = false
            log_warn("OBS reported a screenshot event, but its screenshot file could not be located.")
        else
            local extension = old_path:match("%.([%w]+)$") or "png"
            extension = extension:lower()
            if not frame_extension then frame_extension = extension end
            if extension ~= frame_extension then
                log_warn("Screenshot extension changed during the session; expected " .. frame_extension .. " but received " .. extension .. ".")
                capture_pending = false
                return
            end
            local destination = path_join(frames_dir, string.format("frame_%06d.%s", frame_count + 1, frame_extension))
            local moved = os.rename(old_path, destination)
            if not moved then
                local copied = copy_file(old_path, destination)
                if copied then os.remove(old_path) end
                moved = copied
            end
            if moved then
                frame_count = frame_count + 1
                if frame_count == 1 or frame_count % 100 == 0 then
                    log_info(string.format("Captured %d timelapse frames.", frame_count))
                end
            else
                log_warn("Could not move screenshot into the session folder: " .. destination)
            end
            capture_pending = false
        end

        if state == "stopping_timelapse" and not capture_pending then
            start_assembly()
        end
    end
end

function script_description()
    return "One-click study timelapse. Records only a customizable normal-speed intro, then captures periodic screenshots of the full OBS program output. Press Stop once to automatically assemble one 9:16 MP4. No Timelapse Switch plugin; requires OBS 29+ and FFmpeg. The screenshot phase is silent."
end

function script_defaults(settings)
    obs.obs_data_set_default_int(settings, "intro_seconds", DEFAULT_INTRO_SECONDS)
    obs.obs_data_set_default_int(settings, "interval_ms", DEFAULT_INTERVAL_MS)
    obs.obs_data_set_default_int(settings, "max_session_minutes", DEFAULT_MAX_MINUTES)
    obs.obs_data_set_default_int(settings, "output_fps", DEFAULT_FPS)
    obs.obs_data_set_default_string(settings, "output_dir", detect_default_output_dir())
    obs.obs_data_set_default_string(settings, "ffmpeg_path", detect_ffmpeg())
    obs.obs_data_set_default_bool(settings, "keep_intermediates", DEFAULT_KEEP_INTERMEDIATES)
end

function script_properties()
    local props = obs.obs_properties_create()
    obs.obs_properties_add_int(props, "intro_seconds", "Normal-speed introduction (seconds)", 0, 3600, 1)
    obs.obs_properties_add_int(props, "interval_ms", "Timelapse screenshot interval (milliseconds)", 500, 60000, 10)
    obs.obs_properties_add_int(props, "max_session_minutes", "Maximum total session duration (minutes; 0 = unlimited)", 0, 10080, 1)
    obs.obs_properties_add_int(props, "output_fps", "Final video FPS", 24, 60, 1)
    obs.obs_properties_add_path(props, "output_dir", "Session output folder", obs.OBS_PATH_DIRECTORY, nil, nil)
    obs.obs_properties_add_text(props, "ffmpeg_path", "FFmpeg executable path", obs.OBS_TEXT_DEFAULT)
    obs.obs_properties_add_bool(props, "keep_intermediates", "Keep intro and screenshot frames after successful export")
    obs.obs_properties_add_button(props, "start_session", "START STUDY TIMELAPSE", start_button)
    obs.obs_properties_add_button(props, "stop_session", "STOP & EXPORT FINAL MP4", stop_button)
    return props
end

function script_update(settings)
    intro_seconds = math.max(0, obs.obs_data_get_int(settings, "intro_seconds"))
    interval_ms = math.max(500, obs.obs_data_get_int(settings, "interval_ms"))
    max_session_minutes = math.max(0, obs.obs_data_get_int(settings, "max_session_minutes"))
    output_fps = math.max(24, math.min(60, obs.obs_data_get_int(settings, "output_fps")))
    output_dir = obs.obs_data_get_string(settings, "output_dir")
    ffmpeg_path = obs.obs_data_get_string(settings, "ffmpeg_path")
    keep_intermediates = obs.obs_data_get_bool(settings, "keep_intermediates")
    if ffmpeg_path == nil or ffmpeg_path == "" then ffmpeg_path = detect_ffmpeg() end
end

function script_load(settings)
    obs.obs_frontend_add_event_callback(frontend_event)
end

function script_unload()
    -- Do not silently keep an active capture running if the script is removed.
    if state == "intro" or state == "starting_intro" or state == "stop_requested_while_starting" then
        if obs.obs_frontend_recording_active() then
            obs.obs_frontend_recording_stop()
        end
        log_warn("Script unloaded during the intro. The intro may be saved, but automatic assembly will not complete. Avoid removing the script or quitting OBS during a session.")
    elseif state == "timelapse" or state == "stopping_timelapse" then
        log_warn("Script unloaded during screenshot capture. Captured frames were left in the session folder; automatic assembly will not complete.")
    end
    stop_session_timer()
    stop_assembly_timer()
    obs.obs_frontend_remove_event_callback(frontend_event)
end