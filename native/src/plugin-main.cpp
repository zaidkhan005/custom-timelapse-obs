/*
 * Study Timelapse — native OBS Studio dock plugin.
 * Records only the normal-speed intro; the rest of the session is screenshots.
 */

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <plugin-support.h>

#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>

namespace {
constexpr const char *kDockId = "study-timelapse-dock";
constexpr int kVideoWidth = 1080;
constexpr int kVideoHeight = 1920;

enum class State { Idle, StartingIntro, Intro, StoppingIntro, Timelapse,
                   StoppingTimelapse, Assembling };

class StudyTimelapseDock final : public QWidget {
public:
    StudyTimelapseDock()
    {
        buildUi();
        loadSettings();

        m_introTimer.setSingleShot(true);
        m_introWatchdog.setSingleShot(true);
        m_captureWatchdog.setSingleShot(true);
        m_sessionTimer.setInterval(250);

        connect(&m_introTimer, &QTimer::timeout, this, [this] { stopIntro(true); });
        connect(&m_introWatchdog, &QTimer::timeout, this, [this] {
            if (m_state == State::StartingIntro && !obs_frontend_recording_active())
                fail("OBS did not start the introduction recording. Check OBS permissions and recording settings.");
            else if (m_state == State::StoppingIntro && !obs_frontend_recording_active())
                finalizeIntro();
        });
        connect(&m_captureTimer, &QTimer::timeout, this, [this] { requestScreenshot(); });
        connect(&m_captureWatchdog, &QTimer::timeout, this, [this] {
            if (!m_capturePending) return;
            m_capturePending = false;
            status("Screenshot capture timed out. Continuing with completed frames.");
            if (m_state == State::StoppingTimelapse) assemble();
        });
        connect(&m_sessionTimer, &QTimer::timeout, this, [this] {
            updateElapsed();
            if (m_maxMinutes > 0 && m_state != State::Idle && m_state != State::Assembling &&
                m_sessionClock.elapsed() >= static_cast<qint64>(m_maxMinutes) * 60000) {
                status("Session duration limit reached. Stopping automatically…");
                stopSession();
            }
        });
        status("Ready. Set up your portrait OBS scene, then press Start.");
        updateUi();
    }

    void handleEvent(enum obs_frontend_event event)
    {
        if (event == OBS_FRONTEND_EVENT_RECORDING_STARTED) {
            if (m_state == State::StartingIntro) {
                m_state = State::Intro;
                m_continueAfterIntro = true;
                m_introWatchdog.stop();
                status(QString("Recording normal-speed introduction (%1 seconds).").arg(m_introSeconds));
                m_introTimer.start(m_introSeconds * 1000);
                updateUi();
            } else if (m_state == State::StoppingIntro) {
                // Stop was pressed while OBS was still starting the intro.
                obs_frontend_recording_stop();
                m_introWatchdog.start(15000);
            }
            return;
        }

        if (event == OBS_FRONTEND_EVENT_RECORDING_STOPPED) {
            if (m_state == State::Intro || m_state == State::StoppingIntro) {
                m_introTimer.stop();
                m_introWatchdog.stop();
                finalizeIntro();
            }
            return;
        }

        if (event == OBS_FRONTEND_EVENT_SCREENSHOT_TAKEN && m_capturePending &&
            (m_state == State::Timelapse || m_state == State::StoppingTimelapse)) {
            collectScreenshot();
        }
    }

    void prepareForUnload()
    {
        stopTimers();
        if (m_state == State::Intro || m_state == State::StartingIntro ||
            m_state == State::StoppingIntro) {
            if (obs_frontend_recording_active()) obs_frontend_recording_stop();
        }
        if (m_export) {
            m_export->terminate();
            if (!m_export->waitForFinished(2000)) m_export->kill();
            m_export->deleteLater();
            m_export = nullptr;
        }
    }

private:
    void buildUi()
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(14, 14, 14, 14);
        layout->setSpacing(9);

        auto *title = new QLabel("ONE-CLICK STUDY TIMELAPSE", this);
        QFont f = title->font(); f.setBold(true); f.setPointSize(11); title->setFont(f);
        layout->addWidget(title);

        auto *hint = new QLabel(
            "Only the introduction is video-recorded. The study phase uses screenshots, not continuous video.",
            this);
        hint->setWordWrap(true);
        layout->addWidget(hint);

        auto *form = new QFormLayout();
        m_intro = new QSpinBox(this); m_intro->setRange(0, 3600); m_intro->setSuffix(" sec");
        m_intro->setToolTip("Set to 0 to skip the normal-speed introduction.");
        form->addRow("Normal-speed intro", m_intro);

        m_interval = new QDoubleSpinBox(this); m_interval->setRange(0.5, 60.0);
        m_interval->setDecimals(2); m_interval->setSingleStep(0.25); m_interval->setSuffix(" sec");
        form->addRow("Screenshot interval", m_interval);

        m_maxDuration = new QSpinBox(this); m_maxDuration->setRange(0, 10080);
        m_maxDuration->setSpecialValueText("Unlimited"); m_maxDuration->setSuffix(" min");
        form->addRow("Session duration limit", m_maxDuration);

        m_fps = new QSpinBox(this); m_fps->setRange(24, 60); m_fps->setSuffix(" FPS");
        form->addRow("Final video frame rate", m_fps);

        auto *outRow = new QWidget(this);
        auto *outLayout = new QHBoxLayout(outRow); outLayout->setContentsMargins(0,0,0,0);
        m_outputDir = new QLineEdit(outRow);
        auto *outBrowse = new QPushButton("Browse", outRow);
        outLayout->addWidget(m_outputDir, 1); outLayout->addWidget(outBrowse);
        form->addRow("Session output folder", outRow);

        auto *ffRow = new QWidget(this);
        auto *ffLayout = new QHBoxLayout(ffRow); ffLayout->setContentsMargins(0,0,0,0);
        m_ffmpegPath = new QLineEdit(ffRow);
        auto *ffBrowse = new QPushButton("Browse", ffRow);
        ffLayout->addWidget(m_ffmpegPath, 1); ffLayout->addWidget(ffBrowse);
        form->addRow("FFmpeg executable", ffRow);

        m_keepFiles = new QCheckBox("Keep intro and screenshots after successful export", this);
        form->addRow("", m_keepFiles);
        layout->addLayout(form);

        connect(outBrowse, &QPushButton::clicked, this, [this] {
            const QString p = QFileDialog::getExistingDirectory(this, "Choose output folder", m_outputDir->text());
            if (!p.isEmpty()) m_outputDir->setText(p);
            saveSettings();
        });
        connect(ffBrowse, &QPushButton::clicked, this, [this] {
            const QString p = QFileDialog::getOpenFileName(this, "Choose FFmpeg executable", m_ffmpegPath->text());
            if (!p.isEmpty()) m_ffmpegPath->setText(p);
            saveSettings();
        });
        connect(m_intro, qOverload<int>(&QSpinBox::valueChanged), this, [this] { saveSettings(); });
        connect(m_interval, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this] { saveSettings(); });
        connect(m_maxDuration, qOverload<int>(&QSpinBox::valueChanged), this, [this] { saveSettings(); });
        connect(m_fps, qOverload<int>(&QSpinBox::valueChanged), this, [this] { saveSettings(); });
        connect(m_keepFiles, &QCheckBox::toggled, this, [this] { saveSettings(); });
        connect(m_outputDir, &QLineEdit::editingFinished, this, [this] { saveSettings(); });
        connect(m_ffmpegPath, &QLineEdit::editingFinished, this, [this] { saveSettings(); });

        auto *buttons = new QHBoxLayout();
        m_start = new QPushButton("Start Study Timelapse", this);
        m_stop = new QPushButton("Stop & Export MP4", this);
        m_start->setMinimumHeight(38); m_stop->setMinimumHeight(38);
        buttons->addWidget(m_start, 1); buttons->addWidget(m_stop, 1);
        layout->addLayout(buttons);

        m_status = new QLabel(this); m_status->setWordWrap(true); layout->addWidget(m_status);
        m_elapsed = new QLabel("Elapsed: 00:00:00", this); layout->addWidget(m_elapsed);
        m_frames = new QLabel("Timelapse screenshots: 0", this); layout->addWidget(m_frames);
        auto *footer = new QLabel("Final video: portrait 1080 × 1920 (9:16). Screenshot section is silent.", this);
        footer->setWordWrap(true); layout->addWidget(footer);

        connect(m_start, &QPushButton::clicked, this, [this] { startSession(); });
        connect(m_stop, &QPushButton::clicked, this, [this] { stopSession(); });
    }

    void loadSettings()
    {
        QSettings s("StudyTimelapse", "StudyTimelapseOBS");
        m_intro->setValue(s.value("introSeconds", 10).toInt());
        m_interval->setValue(s.value("intervalSeconds", 2.82).toDouble());
        m_maxDuration->setValue(s.value("maxMinutes", 0).toInt());
        m_fps->setValue(s.value("fps", 30).toInt());
        m_keepFiles->setChecked(s.value("keepFiles", false).toBool());

        QString movies = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
        if (movies.isEmpty()) movies = QDir::homePath();
        m_outputDir->setText(s.value("outputDir", QDir(movies).filePath("StudyTimelapseSessions")).toString());

        QString ff = s.value("ffmpeg", QString()).toString();
        if (ff.isEmpty()) ff = QStandardPaths::findExecutable("ffmpeg");
        if (ff.isEmpty() && QFileInfo::exists("/opt/homebrew/bin/ffmpeg")) ff = "/opt/homebrew/bin/ffmpeg";
        if (ff.isEmpty() && QFileInfo::exists("/usr/local/bin/ffmpeg")) ff = "/usr/local/bin/ffmpeg";
        if (ff.isEmpty()) ff = "ffmpeg";
        m_ffmpegPath->setText(ff);
    }

    void saveSettings()
    {
        QSettings s("StudyTimelapse", "StudyTimelapseOBS");
        s.setValue("introSeconds", m_intro->value());
        s.setValue("intervalSeconds", m_interval->value());
        s.setValue("maxMinutes", m_maxDuration->value());
        s.setValue("fps", m_fps->value());
        s.setValue("keepFiles", m_keepFiles->isChecked());
        s.setValue("outputDir", m_outputDir->text());
        s.setValue("ffmpeg", m_ffmpegPath->text());
    }

    QString ffmpegExecutable() const
    {
        const QString configured = m_ffmpegPath->text().trimmed();
        if (configured.isEmpty()) return QStandardPaths::findExecutable("ffmpeg");
        return configured.contains('/') ? (QFileInfo::exists(configured) ? configured : QString())
                                        : QStandardPaths::findExecutable(configured);
    }

    bool makeSessionFolders()
    {
        const QString root = m_outputDir->text().trimmed();
        if (root.isEmpty()) { status("Choose a session output folder."); return false; }
        QDir rootDir(root);
        if (!rootDir.mkpath(".") || !QFileInfo(root).isWritable()) {
            status("Cannot create or write to the session output folder."); return false;
        }

        const QString base = "Study_" + QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss");
        QString name = base;
        int n = 2;
        while (QFileInfo::exists(rootDir.filePath(name))) name = base + "_" + QString::number(n++);
        m_sessionDir = rootDir.filePath(name);
        m_framesDir = QDir(m_sessionDir).filePath("frames");
        if (!QDir().mkpath(m_framesDir)) { status("Cannot create the screenshot folder."); return false; }

        QFile info(QDir(m_sessionDir).filePath("session-info.txt"));
        if (info.open(QIODevice::WriteOnly | QIODevice::Text)) {
            const QString record = QString("Started: %1\nIntro seconds: %2\nInterval seconds: %3\nMax minutes: %4\nFPS: %5\nOutput: 1080x1920\n")
                .arg(QDateTime::currentDateTime().toString(Qt::ISODate)).arg(m_introSeconds)
                .arg(m_intervalSeconds).arg(m_maxMinutes).arg(m_outputFps);
            info.write(record.toUtf8());
        }
        return true;
    }

    void startSession()
    {
        if (m_state != State::Idle) return;
        if (obs_frontend_recording_active()) {
            status("OBS is already recording. Stop the existing recording before starting this session.");
            return;
        }

        m_introSeconds = m_intro->value();
        m_intervalSeconds = m_interval->value();
        m_maxMinutes = m_maxDuration->value();
        m_outputFps = m_fps->value();
        saveSettings();

        m_ffmpeg = ffmpegExecutable();
        if (m_ffmpeg.isEmpty()) {
            status("FFmpeg not found. Install it with brew install ffmpeg or choose its executable path.");
            return;
        }
        if (!makeSessionFolders()) return;

        m_frameCount = 0;
        m_introPath.clear();
        m_finalPath.clear();
        m_capturePending = false;
        m_continueAfterIntro = false;
        m_sessionClock.start();
        m_sessionTimer.start();

        if (m_introSeconds == 0) {
            status("Intro skipped. Beginning screenshot capture.");
            startTimelapse();
        } else {
            m_state = State::StartingIntro;
            status("Starting the normal-speed introduction…");
            updateUi();
            obs_frontend_recording_start();
            m_introWatchdog.start(15000);
        }
    }

    void stopSession()
    {
        switch (m_state) {
        case State::Idle: status("No active study session."); break;
        case State::StartingIntro:
        case State::Intro: stopIntro(false); break;
        case State::StoppingIntro: status("Waiting for the intro recording to stop…"); break;
        case State::Timelapse: stopTimelapse(); break;
        case State::StoppingTimelapse:
        case State::Assembling: status("Already stopping or exporting."); break;
        }
    }

    void stopIntro(bool continueToTimelapse)
    {
        if (m_state == State::StoppingIntro) return;
        m_continueAfterIntro = continueToTimelapse;
        m_introTimer.stop();
        m_state = State::StoppingIntro;
        m_introWatchdog.start(15000);
        status("Finishing the introduction recording…");
        updateUi();
        if (obs_frontend_recording_active()) obs_frontend_recording_stop();
        // If OBS is still starting, RECORDING_STARTED will stop it.
    }

    void finalizeIntro()
    {
        if (m_state != State::Intro && m_state != State::StoppingIntro) return;

        char *rawPath = obs_frontend_get_last_recording();
        const QString source = rawPath ? QString::fromUtf8(rawPath) : QString();
        if (rawPath) bfree(rawPath);
        if (source.isEmpty() || !QFileInfo::exists(source)) {
            fail("OBS stopped the intro but did not report its saved recording path. Check the OBS log and recording settings.");
            return;
        }

        QString ext = QFileInfo(source).suffix();
        if (ext.isEmpty()) ext = "mkv";
        const QString destination = QDir(m_sessionDir).filePath("normal_intro." + ext);
        bool moved = QFile::rename(source, destination);
        if (!moved) {
            moved = QFile::copy(source, destination);
            if (moved) QFile::remove(source);
        }
        if (!moved) {
            fail("Could not move the intro recording into the session folder. The original recording was left untouched.");
            return;
        }

        m_introPath = destination;
        if (m_continueAfterIntro) startTimelapse();
        else assemble();
    }

    void startTimelapse()
    {
        m_state = State::Timelapse;
        status("Timelapse active. Capturing screenshots — no continuous study video is being recorded.");
        updateUi();
        requestScreenshot();
        m_captureTimer.start(std::max(500, static_cast<int>(m_intervalSeconds * 1000.0)));
    }

    void requestScreenshot()
    {
        if (m_state != State::Timelapse || m_capturePending) return;
        m_capturePending = true;
        m_captureWatchdog.start(15000);
        obs_frontend_take_screenshot();
    }

    void collectScreenshot()
    {
        char *rawPath = obs_frontend_get_last_screenshot();
        const QString source = rawPath ? QString::fromUtf8(rawPath) : QString();
        if (rawPath) bfree(rawPath);

        bool ok = false;
        if (!source.isEmpty() && QFileInfo::exists(source)) {
            const QImage image(source);
            if (!image.isNull()) {
                const QString target = QDir(m_framesDir).filePath(
                    QString("frame_%1.png").arg(m_frameCount + 1, 6, 10, QChar('0')));
                ok = image.save(target, "PNG");
                if (ok) {
                    ++m_frameCount;
                    QFile::remove(source);
                }
            }
        }

        m_capturePending = false;
        m_captureWatchdog.stop();
        if (ok) {
            m_frames->setText(QString("Timelapse screenshots: %1").arg(m_frameCount));
            if (m_frameCount == 1 || m_frameCount % 100 == 0)
                status(QString("Captured %1 timelapse screenshots.").arg(m_frameCount));
        } else {
            status("Screenshot event arrived, but the image could not be saved. Check OBS screenshot settings.");
        }
        if (m_state == State::StoppingTimelapse) assemble();
    }

    void stopTimelapse()
    {
        if (m_state != State::Timelapse) return;
        m_state = State::StoppingTimelapse;
        m_captureTimer.stop();
        updateUi();
        if (m_capturePending) {
            status("Waiting for the final screenshot before export…");
            m_captureWatchdog.start(15000);
        } else {
            assemble();
        }
    }

    QString videoFilter() const
    {
        return QString("fps=%1,scale=1080:1920:force_original_aspect_ratio=decrease,"
                       "pad=1080:1920:(ow-iw)/2:(oh-ih)/2,setsar=1,format=yuv420p").arg(m_outputFps);
    }

    void assemble()
    {
        if (m_state == State::Assembling) return;
        m_sessionTimer.stop();
        m_captureTimer.stop();
        m_captureWatchdog.stop();

        const bool haveIntro = !m_introPath.isEmpty() && QFileInfo::exists(m_introPath);
        const bool haveFrames = m_frameCount > 0;
        if (!haveIntro && !haveFrames) {
            fail("No intro or screenshots were captured. Nothing to export.");
            return;
        }

        m_finalPath = QDir(m_sessionDir).filePath(
            "StudyTimelapse_" + QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss") + ".mp4");
        const QString scale = videoFilter();
        QStringList args{"-hide_banner", "-y"};

        if (haveIntro && haveFrames) {
            args << "-i" << m_introPath
                 << "-framerate" << QString::number(m_outputFps)
                 << "-start_number" << "1"
                 << "-i" << QDir(m_framesDir).filePath("frame_%06d.png");
            const QString graph = QString("[0:v:0]%1[v0];[1:v:0]%1[v1];[v0][v1]concat=n=2:v=1:a=0[v]").arg(scale);
            args << "-filter_complex" << graph << "-map" << "[v]" << "-map" << "0:a?";
        } else if (haveIntro) {
            args << "-i" << m_introPath << "-vf" << scale
                 << "-map" << "0:v:0" << "-map" << "0:a?";
        } else {
            args << "-framerate" << QString::number(m_outputFps)
                 << "-start_number" << "1"
                 << "-i" << QDir(m_framesDir).filePath("frame_%06d.png")
                 << "-vf" << scale << "-map" << "0:v:0";
        }

        args << "-c:v" << "libx264" << "-preset" << "veryfast" << "-crf" << "20"
             << "-pix_fmt" << "yuv420p" << "-c:a" << "aac" << "-b:a" << "128k"
             << "-movflags" << "+faststart" << m_finalPath;

        m_state = State::Assembling;
        status("Assembling one final MP4. Keep OBS open until export finishes…");
        updateUi();

        m_export = new QProcess(this);
        m_exportLog.clear();
        connect(m_export, &QProcess::readyReadStandardError, this, [this] {
            if (!m_export) return;
            m_exportLog += QString::fromLocal8Bit(m_export->readAllStandardError());
            if (m_exportLog.size() > 100000) m_exportLog = m_exportLog.right(100000);
        });
        connect(m_export, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int code, QProcess::ExitStatus exitStatus) {
            if (!m_export) return;
            m_exportLog += QString::fromLocal8Bit(m_export->readAllStandardError());
            const bool success = exitStatus == QProcess::NormalExit && code == 0 &&
                                 QFileInfo::exists(m_finalPath) && QFileInfo(m_finalPath).size() > 0;
            QFile logFile(QDir(m_sessionDir).filePath("ffmpeg-assembly.log"));
            if (logFile.open(QIODevice::WriteOnly | QIODevice::Text)) logFile.write(m_exportLog.toUtf8());

            if (success && !m_keepFiles->isChecked()) {
                QDir(m_framesDir).removeRecursively();
                if (!m_introPath.isEmpty()) QFile::remove(m_introPath);
            }
            const QString message = success
                ? "Export complete: " + m_finalPath
                : "FFmpeg export failed. Your intro and screenshots were preserved. See ffmpeg-assembly.log.";
            m_export->deleteLater();
            m_export = nullptr;
            finishIdle(message);
        });

        m_export->start(m_ffmpeg, args);
        if (!m_export->waitForStarted(5000)) {
            const QString error = m_export->errorString();
            m_export->deleteLater();
            m_export = nullptr;
            finishIdle("Could not start FFmpeg: " + error);
        }
    }

    void updateElapsed()
    {
        if (m_state == State::Idle) return;
        const qint64 s = std::max<qint64>(0, m_sessionClock.elapsed() / 1000);
        m_elapsed->setText(QString("Elapsed: %1:%2:%3")
            .arg(s / 3600, 2, 10, QChar('0'))
            .arg((s / 60) % 60, 2, 10, QChar('0'))
            .arg(s % 60, 2, 10, QChar('0')));
    }

    void status(const QString &message) { m_status->setText(message); }

    void updateUi()
    {
        const bool idle = m_state == State::Idle;
        m_start->setEnabled(idle);
        m_stop->setEnabled(!idle && m_state != State::Assembling &&
                           m_state != State::StoppingIntro && m_state != State::StoppingTimelapse);
        m_intro->setEnabled(idle);
        m_interval->setEnabled(idle);
        m_maxDuration->setEnabled(idle);
        m_fps->setEnabled(idle);
        m_outputDir->setEnabled(idle);
        m_ffmpegPath->setEnabled(idle);
        m_keepFiles->setEnabled(idle);
        m_frames->setText(QString("Timelapse screenshots: %1").arg(m_frameCount));
        if (idle) m_elapsed->setText("Elapsed: 00:00:00");
    }

    void stopTimers()
    {
        m_sessionTimer.stop();
        m_introTimer.stop();
        m_introWatchdog.stop();
        m_captureTimer.stop();
        m_captureWatchdog.stop();
    }

    void finishIdle(const QString &message)
    {
        stopTimers();
        m_capturePending = false;
        m_state = State::Idle;
        status(message);
        updateUi();
    }

    void fail(const QString &message)
    {
        finishIdle(message);
        blog(LOG_ERROR, "[Study Timelapse] %s", message.toUtf8().constData());
    }

    State m_state = State::Idle;
    QSpinBox *m_intro = nullptr;
    QDoubleSpinBox *m_interval = nullptr;
    QSpinBox *m_maxDuration = nullptr;
    QSpinBox *m_fps = nullptr;
    QLineEdit *m_outputDir = nullptr;
    QLineEdit *m_ffmpegPath = nullptr;
    QCheckBox *m_keepFiles = nullptr;
    QPushButton *m_start = nullptr;
    QPushButton *m_stop = nullptr;
    QLabel *m_status = nullptr;
    QLabel *m_elapsed = nullptr;
    QLabel *m_frames = nullptr;

    QTimer m_sessionTimer;
    QTimer m_introTimer;
    QTimer m_introWatchdog;
    QTimer m_captureTimer;
    QTimer m_captureWatchdog;
    QElapsedTimer m_sessionClock;
    QProcess *m_export = nullptr;

    int m_introSeconds = 10;
    double m_intervalSeconds = 2.82;
    int m_maxMinutes = 0;
    int m_outputFps = 30;
    int m_frameCount = 0;
    bool m_capturePending = false;
    bool m_continueAfterIntro = false;
    QString m_sessionDir, m_framesDir, m_introPath, m_finalPath, m_ffmpeg, m_exportLog;
};

QPointer<StudyTimelapseDock> g_dock;

void frontendEventCallback(enum obs_frontend_event event, void *privateData)
{
    auto *dock = static_cast<StudyTimelapseDock *>(privateData);
    if (!dock) return;
    QPointer<StudyTimelapseDock> guarded(dock);
    QMetaObject::invokeMethod(dock, [guarded, event] {
        if (guarded) guarded->handleEvent(event);
    }, Qt::QueuedConnection);
}
} // namespace

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

bool obs_module_load(void)
{
    auto *dock = new StudyTimelapseDock();
    if (!obs_frontend_add_dock_by_id(kDockId, "Study Timelapse", dock)) {
        delete dock;
        blog(LOG_ERROR, "[Study Timelapse] Could not register dock (id already in use?).");
        return false;
    }
    g_dock = dock;
    obs_frontend_add_event_callback(frontendEventCallback, dock);
    blog(LOG_INFO, "[Study Timelapse] Loaded. Open Docks > Study Timelapse.");
    return true;
}

void obs_module_unload(void)
{
    if (!g_dock) return;
    obs_frontend_remove_event_callback(frontendEventCallback, g_dock.data());
    g_dock->prepareForUnload();
    obs_frontend_remove_dock(kDockId);
    g_dock = nullptr;
    blog(LOG_INFO, "[Study Timelapse] Unloaded.");
}
