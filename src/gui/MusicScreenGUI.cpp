#include "MusicScreenGUI.h"
#include "Logger.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QPointer>
#include <QUrl>

MusicScreenGUI::MusicScreenGUI(QObject* parent) : QObject(parent)
{
    connect(this, &MusicScreenGUI::TracksChanged, this, &MusicScreenGUI::TracksDownloadsCompletedChanged);
    connect(this, &MusicScreenGUI::TracksChanged, this, &MusicScreenGUI::DownloadErrorsChanged);
    connect(this, &MusicScreenGUI::DownloadButtonTextChanged, this, &MusicScreenGUI::DownloadButtonIconChanged);
    connect(this, &MusicScreenGUI::DownloadButtonTextChanged, this, &MusicScreenGUI::DownloadButtonEnabledChanged);
    connect(this, &MusicScreenGUI::DownloadButtonTextChanged, this, &MusicScreenGUI::DownloadButtonCancelsChanged);
    connect(this, &MusicScreenGUI::PlayPauseButtonTextChanged, this, &MusicScreenGUI::PlayPauseButtonIconChanged);

    _addTracksPopup = new AddTracksPopup(this);
    connect(_addTracksPopup, &AddTracksPopup::DownloadRequested, this, &MusicScreenGUI::OnDownloadRequested);

    // Update background image
    if (Config::RandomDefaultBackground) {
        int randomIndex = std::rand() % Config::RANDOM_DEFAULT_BACKGROUND_URLS.size();
        UpdateBackgroundImage(Config::RANDOM_DEFAULT_BACKGROUND_URLS[randomIndex]);
    } else {
        UpdateBackgroundImage();
    }

    // Frequently check download events
    QTimer* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &MusicScreenGUI::CheckDownloadEvents);

    timer->start(DOWNLOAD_EVENTS_POLL_INTERVAL_MS);
}

AddTracksPopup* MusicScreenGUI::GetAddTracksPopup() const
{
    return _addTracksPopup;
}

QList<QObject*> MusicScreenGUI::GetTracks() const
{
    return _tracks;
}

int MusicScreenGUI::GetDownloadsCompleted() const
{
    return _downloader.GetCompletedDownloads();
}

int MusicScreenGUI::GetDownloadErrors() const
{
    return _downloader.GetFailedDownloads();
}

double MusicScreenGUI::GetOverallProgress() const
{
    return _overallProgress;
}

bool MusicScreenGUI::IsDownloading() const
{
    return _downloader.IsDownloading();
}

QString MusicScreenGUI::GetProgressSummary() const
{
    return _progressSummary;
}

void MusicScreenGUI::OnDownloadRequested(const std::string& link, const std::string& destinationFolder)
{
    bool downloadDispatched = _downloader.RequestDownload(link, destinationFolder);
    if (!downloadDispatched) {
        _addTracksPopup->SetCheckingInputs(false);
        _addTracksPopup->SetError("Failed to dispatch download... (This should not happen)");
        return;
    }

    _addTracksPopup->SetCheckingInputs(true);

    if (Config::DefaultSaveLocation.empty()) {
        Config::DefaultSaveLocation = FileUtils::PathFromUtf8(destinationFolder);
    }
}

void MusicScreenGUI::Shutdown()
{
    _downloader.Stop();
}

void MusicScreenGUI::CopyToClipboard(const QString& text)
{
    if (QClipboard* clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);
}

void MusicScreenGUI::OpenLogsFolder()
{
    std::filesystem::path logsDir = Logger::GetLogsDir();
    if (!logsDir.empty())
        QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(FileUtils::PathToUtf8(logsDir))));
}

void MusicScreenGUI::DownloadButtonClicked()
{
    if (_downloader.IsStopping())
        return;
    
    // Cancel
    if (_downloader.IsDownloading()) {
        _downloader.Stop(); 
        emit DownloadButtonTextChanged();

        return;
    }

    // Start new download
    _addTracksPopup->SetLinkInputText("");
    _addTracksPopup->SetVisible(true);
}

void MusicScreenGUI::PlayPauseButtonClicked()
{
    if (!_downloader.IsDownloading())
        return;

    if (_downloader.IsPausing() || _downloader.IsPaused()) {
        if (_wasPaused) {
            auto now = std::chrono::steady_clock::now();
            _totalPausedDuration += std::chrono::duration_cast<std::chrono::milliseconds>(now - _pauseStartTime);
            _wasPaused = false;
        }
        _downloader.Resume();
        UpdateProgressSummary(true);
        emit progressAnnouncementRequested(_progressSummary);
    } else {
        _downloader.Pause();
    }

    emit PlayPauseButtonTextChanged();
}

void MusicScreenGUI::BackgroundApplyButtonClicked()
{
    UpdateBackgroundImage();
}

QString MusicScreenGUI::GetDownloadButtonText() const
{
    if (_downloader.IsStopping())
        return "Cancelling...";
    
    if (_downloader.IsDownloading())
        return "Cancel Download";

    return "Start New Download";
}

QString MusicScreenGUI::GetDownloadButtonIcon() const
{
    if (_downloader.IsDownloading())
        return "qrc:/icons/ui/Cross.svg";

    return "qrc:/icons/ui/Download.svg";
}

bool MusicScreenGUI::GetDownloadButtonEnabled() const
{
    return !_downloader.IsStopping();
}

bool MusicScreenGUI::GetDownloadButtonCancels() const
{
    return _downloader.IsDownloading();
}

QString MusicScreenGUI::GetPlayPauseButtonText() const
{
    if (!_downloader.IsDownloading())
        return "Pause";

    if (_downloader.IsPaused())
        return "Resume";
    
    if (_downloader.IsPausing())
        return "Pausing...";

    return "Pause";
}

QString MusicScreenGUI::GetPlayPauseButtonIcon() const
{
    if (_downloader.IsPaused() || _downloader.IsPausing())
        return "qrc:/icons/ui/Play.svg";

    return "qrc:/icons/ui/Pause.svg";
}

double MusicScreenGUI::GetActiveElapsedSeconds(std::chrono::steady_clock::time_point now) const
{
    auto pausedMs = _totalPausedDuration;
    if (_wasPaused)
        pausedMs += std::chrono::duration_cast<std::chrono::milliseconds>(now - _pauseStartTime);

    auto activeMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - _downloadStartTime) - pausedMs;
    return (std::max)(0.0, activeMs.count() / 1000.0);
}

double MusicScreenGUI::EstimateRemainingSeconds(double activeSec)
{
    int queuedCount = 0;
    std::vector<const TrackTimingState*> inFlightTracks;
    inFlightTracks.reserve(_concurrency);

    for (const auto& kv : _trackStates) {
        if (kv.second.State == ETrackState::Queued) {
            queuedCount++;
        } else if (kv.second.State == ETrackState::InFlight) {
            inFlightTracks.push_back(&kv.second);
        }
    }

    if (queuedCount == 0 && inFlightTracks.empty())
        return 0.0;

    // 1. Estimate typical duration of a single real successful track (T_ok)
    double successDurationEst = _ewmaSuccessDurationSec;
    if (successDurationEst < 0.0) {
        // Warm-up phase before the first real track completes:
        // extrapolate from active tracks that have passed cover-art setup (progress >= 0.15)
        double elapsedSum = 0.0;
        double progressSum = 0.0;
        for (const TrackTimingState* st : inFlightTracks) {
            if (!st->EnteredRealDownload)
                continue;
            double trackElapsed = (std::max)(0.0, activeSec - st->StartActiveSec);
            if (trackElapsed >= 3.0 && st->LastProgress >= 0.15) {
                elapsedSum += trackElapsed;
                progressSum += st->LastProgress;
            }
        }

        if (progressSum >= 0.2) {
            successDurationEst = std::clamp(elapsedSum / progressSum, 2.0, 3600.0);
        } else if (_realErrorCount > 0 && _ewmaErrorDurationSec > 0.0) {
            successDurationEst = _ewmaErrorDurationSec;
        } else {
            return -1.0; // Still calculating
        }
    }

    // 2. Expected duration for each queued track, factoring in real error rate & error duration
    double queuedDurationEst = successDurationEst;
    int totalRealFinished = _realSuccessCount + _realErrorCount;
    if (_realErrorCount > 0 && _ewmaErrorDurationSec > 0.0 && totalRealFinished > 0) {
        double errorFraction = static_cast<double>(_realErrorCount) / static_cast<double>(totalRealFinished);
        if (_realSuccessCount > 0)
            errorFraction = std::clamp(errorFraction, 0.0, 0.8);
        queuedDurationEst = (1.0 - errorFraction) * successDurationEst + errorFraction * _ewmaErrorDurationSec;
        queuedDurationEst = (std::max)(1.0, queuedDurationEst);
    }

    // 3. Simulate parallel worker slots (exact wave + tail critical-path scheduling)
    // Uses the user's configured per-download thread count (_concurrency).
    int workerSlots = (std::max)(1, _concurrency);
    std::priority_queue<double, std::vector<double>, std::greater<double>> slotFinishTimes;

    for (const TrackTimingState* st : inFlightTracks) {
        double trackElapsed = (std::max)(0.0, activeSec - st->StartActiveSec);
        double remByTime = (std::max)(1.0, successDurationEst - trackElapsed);
        double remByProg = (std::max)(1.0, successDurationEst * (1.0 - st->LastProgress));

        double trackRem = remByTime;
        if (st->EnteredRealDownload && st->LastProgress >= 0.15) {
            if (trackElapsed > successDurationEst * 0.9 && st->LastProgress < 0.9)
                trackRem = (std::max)(remByProg, 2.0);
            else
                trackRem = 0.5 * remByTime + 0.5 * remByProg;
        }

        slotFinishTimes.push((std::max)(1.0, trackRem));
    }

    // Pad any idle worker slots up to _concurrency (if queued tracks will immediately occupy them)
    while (static_cast<int>(slotFinishTimes.size()) < workerSlots && queuedCount > 0) {
        slotFinishTimes.push(0.0);
    }

    // Assign each queued track to whichever worker thread finishes earliest
    for (int i = 0; i < queuedCount; i++) {
        double earliestFree = slotFinishTimes.top();
        slotFinishTimes.pop();
        slotFinishTimes.push(earliestFree + queuedDurationEst);
    }

    // Playlist completes when the LAST busy worker finishes
    double rawEta = 0.0;
    while (!slotFinishTimes.empty()) {
        rawEta = (std::max)(rawEta, slotFinishTimes.top());
        slotFinishTimes.pop();
    }

    // 4. Time-aware exponential smoothing (4-second time constant, independent of poll rate)
    double dt = (std::max)(0.0, activeSec - _lastEtaUpdateActiveSec);
    _lastEtaUpdateActiveSec = activeSec;

    if (_smoothedEtaSeconds < 0.0) {
        _smoothedEtaSeconds = rawEta;
    } else if (dt > 0.0) {
        double alpha = 1.0 - std::exp(-dt / 4.0);
        _smoothedEtaSeconds = (1.0 - alpha) * _smoothedEtaSeconds + alpha * rawEta;
    }

    return (std::max)(0.0, _smoothedEtaSeconds);
}

void MusicScreenGUI::SelectCurrentTrack()
{
    if (_tracks.isEmpty()) {
        _currentTrackId.clear();
        _currentTrackIndex = 0;
        return;
    }

    // Keep the currently tracked song if it is still actively downloading so the status stays stable
    if (!_currentTrackId.empty()) {
        auto it = _tracksFromId.find(_currentTrackId);
        if (it != _tracksFromId.end() && it->second != nullptr) {
            float p = it->second->GetProgress();
            if (p > 0.0f && p < 1.0f)
                return;
        }
    }

    // Prefer the earliest track in playlist order that is actively in progress
    for (int i = 0; i < _tracks.size(); i++) {
        TrackUI* track = qobject_cast<TrackUI*>(_tracks[i]);
        if (track == nullptr)
            continue;

        float p = track->GetProgress();
        QString status = track->GetStatus();
        bool isActive = (p > 0.0f && p < 1.0f) ||
            (p < 1.0f && status != "Queued For Download..." && status != "Download Succeeded!" && !status.startsWith("Failed:"));
        if (isActive) {
            _currentTrackIndex = i + 1;
            _currentTrackId.clear();
            for (const auto& kv : _tracksFromId) {
                if (kv.second == track) {
                    _currentTrackId = kv.first;
                    break;
                }
            }
            return;
        }
    }

    // Fallback to the earliest incomplete track
    for (int i = 0; i < _tracks.size(); i++) {
        TrackUI* track = qobject_cast<TrackUI*>(_tracks[i]);
        if (track != nullptr && track->GetProgress() < 1.0f) {
            _currentTrackIndex = i + 1;
            _currentTrackId.clear();
            for (const auto& kv : _tracksFromId) {
                if (kv.second == track) {
                    _currentTrackId = kv.first;
                    break;
                }
            }
            return;
        }
    }

    // All tracks finished: keep the last track
    _currentTrackIndex = static_cast<int>(_tracks.size());
    TrackUI* lastTrack = qobject_cast<TrackUI*>(_tracks.last());
    _currentTrackId.clear();
    for (const auto& kv : _tracksFromId) {
        if (kv.second == lastTrack) {
            _currentTrackId = kv.first;
            break;
        }
    }
}

std::string MusicScreenGUI::FormatDurationForSpeech(int totalSeconds)
{
    if (totalSeconds < 0)
        return "Calculating...";

    if (totalSeconds < 60) {
        return std::to_string(totalSeconds) + (totalSeconds == 1 ? " second" : " seconds");
    }

    int hours = totalSeconds / 3600;
    int minutes = (totalSeconds % 3600) / 60;
    int seconds = totalSeconds % 60;

    std::ostringstream ss;
    if (hours > 0) {
        ss << hours << (hours == 1 ? " hour" : " hours");
        if (minutes > 0)
            ss << " " << minutes << (minutes == 1 ? " minute" : " minutes");
    } else {
        ss << minutes << (minutes == 1 ? " minute" : " minutes");
        if (seconds > 0)
            ss << " " << seconds << (seconds == 1 ? " second" : " seconds");
    }

    return ss.str();
}

void MusicScreenGUI::UpdateProgressSummary(bool force)
{
    auto now = std::chrono::steady_clock::now();
    if (!force && (now - _lastSummaryUpdateTime) < std::chrono::milliseconds(250))
        return;
    _lastSummaryUpdateTime = now;

    int totalTracks = static_cast<int>(_tracks.size());
    if (totalTracks == 0) {
        if (_overallProgress != 0.0) {
            _overallProgress = 0.0;
            emit OverallProgressChanged();
        }
        QString idleSummary = "No active download.";
        if (_progressSummary != idleSummary) {
            _progressSummary = idleSummary;
            emit ProgressSummaryChanged();
        }
        return;
    }

    // Compute smooth overall playlist progress across all tracks
    double progressSum = 0.0;
    for (QObject* obj : _tracks) {
        TrackUI* track = qobject_cast<TrackUI*>(obj);
        if (track != nullptr) {
            double p = std::clamp(static_cast<double>(track->GetProgress()), 0.0, 1.0);
            progressSum += p;
        }
    }

    double newOverallProgress = std::clamp(progressSum / static_cast<double>(totalTracks), 0.0, 1.0);
    if (std::abs(newOverallProgress - _overallProgress) > 0.0005) {
        _overallProgress = newOverallProgress;
        emit OverallProgressChanged();
    }

    int completed = GetDownloadsCompleted();
    int remaining = (std::max)(0, totalTracks - completed);
    int errors = GetDownloadErrors();
    int playlistPercent = std::clamp(static_cast<int>(std::lround(_overallProgress * 100.0)), 0, 100);

    std::ostringstream ss;

    if (_hasFinished) {
        if (_wasCancelled) {
            ss << "Download cancelled: " << completed << " of " << totalTracks
               << " tracks completed (" << playlistPercent << "% of playlist), "
               << remaining << " remaining";
        } else {
            ss << "Download complete: " << completed << " of " << totalTracks
               << " tracks (100% of playlist), 0 remaining";
        }

        if (errors > 0)
            ss << ", " << errors << (errors == 1 ? " error" : " errors");
        ss << ".";
    } else {
        SelectCurrentTrack();

        TrackUI* currentTrack = nullptr;
        if (_currentTrackIndex >= 1 && _currentTrackIndex <= totalTracks)
            currentTrack = qobject_cast<TrackUI*>(_tracks[_currentTrackIndex - 1]);

        std::string songLabel = "Unknown track";
        int songPercent = 0;
        if (currentTrack != nullptr) {
            std::string name = currentTrack->GetName().toStdString();
            std::string artists = currentTrack->GetArtistNames().toStdString();
            if (!artists.empty() && !name.empty())
                songLabel = artists + " - " + name;
            else if (!name.empty())
                songLabel = name;

            songPercent = std::clamp(static_cast<int>(std::lround(currentTrack->GetProgress() * 100.0)), 0, 100);
        }

        if (_downloader.IsPaused() || _downloader.IsPausing()) {
            ss << "Paused on track " << _currentTrackIndex << " of " << totalTracks
               << " (" << remaining << " to go): " << songLabel
               << ". " << songPercent << "% of song, "
               << playlistPercent << "% of playlist";
        } else {
            double activeSec = GetActiveElapsedSeconds(now);
            double etaSeconds = EstimateRemainingSeconds(activeSec);
            std::string etaText = (etaSeconds < 0.0)
                ? "Calculating..."
                : FormatDurationForSpeech(static_cast<int>(std::lround(etaSeconds)));

            ss << "Downloading track " << _currentTrackIndex << " of " << totalTracks
               << " (" << remaining << " to go): " << songLabel
               << ". " << songPercent << "% of song, "
               << playlistPercent << "% of playlist, ETA: " << etaText;
        }

        if (errors > 0)
            ss << ", " << errors << (errors == 1 ? " error" : " errors");
    }

    QString newSummary = QString::fromStdString(ss.str());
    if (newSummary != _progressSummary) {
        _progressSummary = newSummary;
        emit ProgressSummaryChanged();
    }
}

void MusicScreenGUI::CheckDownloadEvents()
{
    bool receivedProgress = false;
    bool forceSummaryUpdate = false;
    auto now = std::chrono::steady_clock::now();

    DownloadEventsQueue& downloadEvents = _downloader.GetEvents();
    while (std::optional<DownloadEvent> event = downloadEvents.TryGetEvent()) {
        std::visit(Overloaded {
            [&](const TrackProgressEvent& e) {
                auto it = _tracksFromId.find(e.TrackUniqueId);
                if (it != _tracksFromId.end() && it->second != nullptr) {
                    it->second->SetProgress(e.Progress);
                    it->second->SetStatus(e.Message);
                    receivedProgress = true;
                }

                auto stIt = _trackStates.find(e.TrackUniqueId);
                if (stIt != _trackStates.end()) {
                    TrackTimingState& st = stIt->second;
                    if (st.State == ETrackState::Queued) {
                        st.State = ETrackState::InFlight;
                        st.StartActiveSec = GetActiveElapsedSeconds(now);
                    }
                    if (e.Progress > 0.0f && e.Progress < 1.0f)
                        st.EnteredRealDownload = true;
                    st.LastProgress = std::clamp(static_cast<double>(e.Progress), 0.0, 0.99);
                }
            },
            [&](const TrackCoverArtDownloadedEvent& e) {
                auto it = _tracksFromId.find(e.TrackUniqueId);
                if (it != _tracksFromId.end() && it->second != nullptr)
                    it->second->SetCoverArtUrl(e.FilePath);
            },
            [&](const TrackSourceFoundEvent& e) {
                if (e.Link.empty())
                    return;

                auto it = _tracksFromId.find(e.TrackUniqueId);
                if (it != _tracksFromId.end() && it->second != nullptr)
                    it->second->AddSource(e.Platform, e.Link);
            },
            [&](const TrackSucceededEvent& e) {
                auto it = _tracksFromId.find(e.TrackUniqueId);
                if (it != _tracksFromId.end() && it->second != nullptr) {
                    it->second->SetProgress(1.0);
                    it->second->SetStatus("Download Succeeded!");
                }

                auto stIt = _trackStates.find(e.TrackUniqueId);
                if (stIt != _trackStates.end()) {
                    TrackTimingState& st = stIt->second;
                    if (!st.EnteredRealDownload) {
                        // Already existed and was skipped instantaneously
                        st.State = ETrackState::Skipped;
                    } else {
                        double duration = (std::max)(0.5, GetActiveElapsedSeconds(now) - st.StartActiveSec);
                        st.State = ETrackState::Succeeded;
                        _realSuccessCount++;
                        double alpha = (std::max)(0.25, 1.0 / static_cast<double>(_realSuccessCount));
                        if (_ewmaSuccessDurationSec < 0.0)
                            _ewmaSuccessDurationSec = duration;
                        else
                            _ewmaSuccessDurationSec = (1.0 - alpha) * _ewmaSuccessDurationSec + alpha * duration;
                    }
                }

                forceSummaryUpdate = true;
                emit TracksDownloadsCompletedChanged();
            },
            [&](const TrackFailedEvent& e) {
                auto it = _tracksFromId.find(e.TrackUniqueId);
                if (it != _tracksFromId.end() && it->second != nullptr) {
                    it->second->SetProgress(1.0);
                    it->second->SetStatus("Failed: " + e.Reason);
                    it->second->SetError(e.Reason);
                }

                auto stIt = _trackStates.find(e.TrackUniqueId);
                if (stIt != _trackStates.end()) {
                    TrackTimingState& st = stIt->second;
                    double duration = (st.State == ETrackState::InFlight)
                        ? (std::max)(0.0, GetActiveElapsedSeconds(now) - st.StartActiveSec)
                        : 0.0;
                    st.State = ETrackState::Failed;

                    if (st.EnteredRealDownload || duration >= 0.5) {
                        _realErrorCount++;
                        double alpha = (std::max)(0.25, 1.0 / static_cast<double>(_realErrorCount));
                        if (_ewmaErrorDurationSec < 0.0)
                            _ewmaErrorDurationSec = duration;
                        else
                            _ewmaErrorDurationSec = (1.0 - alpha) * _ewmaErrorDurationSec + alpha * duration;
                    }
                }

                forceSummaryUpdate = true;
                emit TracksDownloadsCompletedChanged();
                emit DownloadErrorsChanged();
            },
            [&](const DownloadStartedEvent& e) {
                // Remove old tracks
                for (QObject* oldTrack : _tracks)
                    oldTrack->deleteLater();
                    
                _tracks.clear();
                _tracksFromId.clear();
                _trackIndexFromId.clear();
                _trackStates.clear();

                // Add new tracks
                int index = 1;
                for (const TrackData& trackData : e.Tracks) {
                    TrackUI* trackUI = new TrackUI(trackData, this);
                    _tracks.push_back(trackUI);
                    std::string uid = trackData.GetUniqueId();
                    _tracksFromId.insert({uid, trackUI});
                    _trackIndexFromId.insert({uid, index});
                    _trackStates.insert({uid, TrackTimingState{}});
                    index++;
                }

                // Match the exact worker thread pool size spawned by DownloadManager
                int totalCount = static_cast<int>(_tracks.size());
                _concurrency = (std::max)(1, (std::min)(totalCount, Config::PerDownloadThreads));
                _realSuccessCount = 0;
                _realErrorCount = 0;
                _ewmaSuccessDurationSec = -1.0;
                _ewmaErrorDurationSec = -1.0;

                _currentTrackId.clear();
                _currentTrackIndex = _tracks.isEmpty() ? 0 : 1;
                _downloadStartTime = std::chrono::steady_clock::now();
                _totalPausedDuration = std::chrono::milliseconds(0);
                _lastEtaUpdateActiveSec = 0.0;
                _wasPaused = false;
                _hasFinished = false;
                _wasCancelled = false;
                _smoothedEtaSeconds = -1.0;

                emit TracksChanged();
                emit IsDownloadingChanged();
                
                _addTracksPopup->SetCheckingInputs(false);
                _addTracksPopup->SetVisible(false);

                UpdateBackgroundImage(_downloader.GetPlaylistData());
                emit DownloadButtonTextChanged();
                emit RequestNotification("Starting the download!");

                UpdateProgressSummary(true);
                emit progressAnnouncementRequested(_progressSummary);
            },
            [&](const DownloadFailedToStartEvent& e) {
                _addTracksPopup->SetCheckingInputs(false);
                _addTracksPopup->SetError("Error: " + e.Reason);
                emit IsDownloadingChanged();
            },
            [&](const DownloadsFinishedEvent& e) {
                _hasFinished = true;
                _wasCancelled = false;
                _wasPaused = false;

                if (e.SuccessfulDownloads > 0 && Config::AutoOpenDownloadFolder)
                    QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(e.OutputFolder)));
                
                std::string notificationMessage = std::to_string(e.SuccessfulDownloads) + " Downloads complete ";
                if (e.FailedDownloads > 0)
                    notificationMessage += "with " + std::to_string(e.FailedDownloads) + " errors..."; 
                else
                    notificationMessage += "with no errors!";

                emit DownloadButtonTextChanged();
                emit PlayPauseButtonTextChanged();
                emit IsDownloadingChanged();
                emit RequestNotification(notificationMessage);

                UpdateProgressSummary(true);
                emit progressAnnouncementRequested(_progressSummary);
            },
            [&](const DownloadsCancelledEvent& e) {
                _hasFinished = true;
                _wasCancelled = true;
                _wasPaused = false;
                _addTracksPopup->SetCheckingInputs(false);

                if (e.SuccessfulDownloads > 0 && Config::AutoOpenDownloadFolder)
                    QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(e.OutputFolder)));

                std::string notificationMessage = "Download cancelled with " + std::to_string(e.SuccessfulDownloads) + " downloads complete ";
                if (e.FailedDownloads > 0)
                    notificationMessage += "with " + std::to_string(e.FailedDownloads) + " errors..."; 
                else
                    notificationMessage += "with no errors!";

                emit DownloadButtonTextChanged();
                emit PlayPauseButtonTextChanged();
                emit IsDownloadingChanged();
                emit RequestNotification(notificationMessage);

                UpdateProgressSummary(true);
                emit progressAnnouncementRequested(_progressSummary);
            },
            [&](const DownloadsPausedEvent& e) {
                if (!_wasPaused) {
                    _pauseStartTime = std::chrono::steady_clock::now();
                    _wasPaused = true;
                }

                emit PlayPauseButtonTextChanged();
                emit RequestNotification("Downloads paused...");

                UpdateProgressSummary(true);
                emit progressAnnouncementRequested(_progressSummary);
            }
        }, event.value());
    }

    if (forceSummaryUpdate) {
        UpdateProgressSummary(true);
    } else if (receivedProgress) {
        UpdateProgressSummary(false);
    } else if (_downloader.IsDownloading() && !_hasFinished) {
        auto current = std::chrono::steady_clock::now();
        if ((current - _lastSummaryUpdateTime) >= std::chrono::seconds(1))
            UpdateProgressSummary(true);
    }
}

void MusicScreenGUI::UpdateBackgroundImage(const PlaylistData& playlistData)
{
    SetLoadingBackgroundImage(true);

    QPointer<MusicScreenGUI> self(this);
    std::thread([self, playlistData]() {
        auto disableSafely = [&]() {
            if (!self || NetworkRequest::IsShuttingDown())
                return;
            QMetaObject::invokeMethod(self, [self]() {
                if (self)
                    self->SetLoadingBackgroundImage(false);
            }, Qt::QueuedConnection);
        };

        try {
            if (!self || NetworkRequest::IsShuttingDown())
                return;

            std::filesystem::path tempImagesFolder = Paths::GetImagesDir();
            std::string fileName = playlistData.GetUniqueId();
            fileName = FileUtils::ValidateFileName(fileName);

            // Check if it exists
            std::filesystem::path imageFilePathNoExtension = tempImagesFolder / fileName;
            std::filesystem::path imageFilePath = FileUtils::FindPathWithAnyExtension(imageFilePathNoExtension.parent_path(), imageFilePathNoExtension.filename());
            if (imageFilePath.empty()) {
                // Download
                Image image = ImageHandler::DownloadImage(playlistData.ImageUrl);
                if (!self || NetworkRequest::IsShuttingDown())
                    return;
                if (image.Data == nullptr) {
                    disableSafely();
                    return;
                }

                imageFilePath = ImageHandler::SaveImage(imageFilePathNoExtension, image);
                if (imageFilePath.empty()) {
                    disableSafely();
                    return;
                }
            }

            if (!self || NetworkRequest::IsShuttingDown())
                return;

            QString pathString = QString::fromStdString(FileUtils::PathToUtf8(imageFilePath));
            pathString = QUrl::fromLocalFile(pathString).toString();
            QMetaObject::invokeMethod(self, [self, pathString]() {
                if (!self)
                    return;
                self->SetBackgroundImagePath(pathString);
                self->SetLoadingBackgroundImage(false);
            }, Qt::QueuedConnection);
        } catch (const std::exception& e) {
            Logger::Error("Exception while updating background image: " + std::string(e.what()));
            disableSafely();
        } catch (...) {
            Logger::Error("Unknown exception while updating background image");
            disableSafely();
        }
    }).detach();
}

void MusicScreenGUI::UpdateBackgroundImage(const std::string& url)
{
    SetLoadingBackgroundImage(true);

    QPointer<MusicScreenGUI> self(this);
    std::thread([self, url]() {
        auto disableSafely = [&]() {
            if (!self || NetworkRequest::IsShuttingDown())
                return;
            QMetaObject::invokeMethod(self, [self]() {
                if (self)
                    self->SetLoadingBackgroundImage(false);
            }, Qt::QueuedConnection);
        };

        try {
            if (!self || NetworkRequest::IsShuttingDown())
                return;

            EPlatform platform = PlatformDetector::GetPlatformFromUrl(url);
            if (platform == EPlatform::Unknown) {
                disableSafely();
                return;
            }

            std::unique_ptr<IPlatformDownloader> platformDownloader = PlatformFactory::CreateDownloader(platform);
            if (platformDownloader == nullptr) {
                disableSafely();
                return;
            }

            ELinkType linkType = platformDownloader->GetLinkType(url);
            if (linkType == ELinkType::Unknown) {
                disableSafely();
                return;
            }

            PlaylistData playlistData(platform);
            bool hasPlaylistData = false;
            switch (linkType) {
                case ELinkType::Track: {
                    TrackData track = platformDownloader->GetTrack(url);
                    playlistData.Id = track.Id;
                    playlistData.ImageUrl = track.Album.ImageUrl;
                    hasPlaylistData = !playlistData.ImageUrl.empty();
                    break;
                } case ELinkType::Playlist: {
                    PlaylistTracks playlist = platformDownloader->GetPlaylist(url);
                    playlistData = playlist.Data;
                    hasPlaylistData = !playlistData.ImageUrl.empty();
                    break;
                } case ELinkType::Album: {
                    AlbumTracks album = platformDownloader->GetAlbum(url);
                    playlistData.Id = album.Data.Id;
                    playlistData.ImageUrl = album.Data.ImageUrl;
                    hasPlaylistData = !playlistData.ImageUrl.empty();
                    break;
                }
            }

            if (!self || NetworkRequest::IsShuttingDown())
                return;

            if (hasPlaylistData) {
                QMetaObject::invokeMethod(self, [self, playlistData]() {
                    if (self)
                        self->UpdateBackgroundImage(playlistData);
                }, Qt::QueuedConnection);
            } else {
                disableSafely();
            }
        } catch (const std::exception& e) {
            Logger::Error("Exception while updating background image from url: " + std::string(e.what()));
            disableSafely();
        } catch (...) {
            Logger::Error("Unknown exception while updating background image from url");
            disableSafely();
        }
    }).detach();
}

void MusicScreenGUI::UpdateBackgroundImage()
{
    if (Config::DefaultBackgroundUrl.empty())
        return;

    UpdateBackgroundImage(Config::DefaultBackgroundUrl);
}

void MusicScreenGUI::DisableBackgroundImageLoadingSafely()
{
    // Just does it on the gui thread
    QMetaObject::invokeMethod(this, [this]() {
        SetLoadingBackgroundImage(false);
    }, Qt::QueuedConnection);
}
