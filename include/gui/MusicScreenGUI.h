#ifndef MUSICSCREENGUI_H
#define MUSICSCREENGUI_H

#include "EasyQProperties.h"
#include "VariantUtils.h"
#include "DownloadManager.h"
#include "DownloadEvents.h"
#include "AddTracksPopup.h"
#include "TrackUI.h"
#include "Paths.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <queue>
#include <sstream>
#include <thread>
#include <random>
#include <vector>

#include <QObject>
#include <QList>

class MusicScreenGUI : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject* addTracksPopup READ GetAddTracksPopup CONSTANT)
    Q_PROPERTY(QList<QObject*> tracks READ GetTracks NOTIFY TracksChanged)
    Q_PROPERTY(int downloadsCompleted READ GetDownloadsCompleted NOTIFY TracksDownloadsCompletedChanged)
    Q_PROPERTY(int downloadErrors READ GetDownloadErrors NOTIFY DownloadErrorsChanged)
    Q_PROPERTY(double overallProgress READ GetOverallProgress NOTIFY OverallProgressChanged)
    Q_PROPERTY(bool isDownloading READ IsDownloading NOTIFY IsDownloadingChanged)
    Q_PROPERTY(QString progressSummary READ GetProgressSummary NOTIFY ProgressSummaryChanged)
    Q_PROPERTY(QString downloadButtonText READ GetDownloadButtonText NOTIFY DownloadButtonTextChanged);
    Q_PROPERTY(QString downloadButtonIcon READ GetDownloadButtonIcon NOTIFY DownloadButtonIconChanged);
    Q_PROPERTY(bool downloadButtonEnabled READ GetDownloadButtonEnabled NOTIFY DownloadButtonEnabledChanged);
    Q_PROPERTY(bool downloadButtonCancels READ GetDownloadButtonCancels NOTIFY DownloadButtonCancelsChanged);
    Q_PROPERTY(QString playPauseButtonText READ GetPlayPauseButtonText NOTIFY PlayPauseButtonTextChanged);
    Q_PROPERTY(QString playPauseButtonIcon READ GetPlayPauseButtonIcon NOTIFY PlayPauseButtonIconChanged);
    SIMPLE_QPROPERTY(QString, backgroundImagePath, BackgroundImagePath, _backgroundImagePath)
    SIMPLE_QPROPERTY(bool, loadingBackgroundImage, LoadingBackgroundImage, _loadingBackgroundImage)

    public:
        explicit MusicScreenGUI(QObject* parent = 0);

        AddTracksPopup* GetAddTracksPopup() const;
        QList<QObject*> GetTracks() const;
        int GetDownloadsCompleted() const;
        int GetDownloadErrors() const;
        double GetOverallProgress() const;
        bool IsDownloading() const;
        QString GetProgressSummary() const;

        QString GetDownloadButtonText() const;
        QString GetDownloadButtonIcon() const;
        bool GetDownloadButtonEnabled() const;
        bool GetDownloadButtonCancels() const;
        QString GetPlayPauseButtonText() const;
        QString GetPlayPauseButtonIcon() const;

        void Shutdown();

        Q_INVOKABLE void CopyToClipboard(const QString& text);
        Q_INVOKABLE void OpenLogsFolder();
    public slots:
        void DownloadButtonClicked();
        void PlayPauseButtonClicked();
        void BackgroundApplyButtonClicked();
    private:
        enum class ETrackState
        {
            Queued,
            InFlight,
            Succeeded,
            Failed,
            Skipped
        };

        struct TrackTimingState
        {
            ETrackState State = ETrackState::Queued;
            double StartActiveSec = 0.0;
            double LastProgress = 0.0;
            bool EnteredRealDownload = false;
        };

        void OnDownloadRequested(const std::string& link, const std::string& destinationFolder);
        void CheckDownloadEvents();

        double GetActiveElapsedSeconds(std::chrono::steady_clock::time_point now) const;
        double EstimateRemainingSeconds(double activeSec);
        void SelectCurrentTrack();
        void UpdateProgressSummary(bool force = false);
        static std::string FormatDurationForSpeech(int totalSeconds);

        void UpdateBackgroundImage(const PlaylistData& playlistData);
        void UpdateBackgroundImage(const std::string& url);
        void UpdateBackgroundImage();

        void DisableBackgroundImageLoadingSafely();
    private:
        inline static const int DOWNLOAD_EVENTS_POLL_INTERVAL_MS = 100;

        AddTracksPopup* _addTracksPopup;

        DownloadManager _downloader;

        QList<QObject*> _tracks;
        std::map<std::string, TrackUI*> _tracksFromId;
        std::map<std::string, int> _trackIndexFromId;
        std::map<std::string, TrackTimingState> _trackStates;

        int _concurrency = 1;
        int _realSuccessCount = 0;
        int _realErrorCount = 0;
        double _ewmaSuccessDurationSec = -1.0;
        double _ewmaErrorDurationSec = -1.0;

        std::string _currentTrackId = "";
        int _currentTrackIndex = 0;

        std::chrono::steady_clock::time_point _downloadStartTime;
        std::chrono::steady_clock::time_point _pauseStartTime;
        std::chrono::steady_clock::time_point _lastSummaryUpdateTime;
        std::chrono::milliseconds _totalPausedDuration{0};
        double _lastEtaUpdateActiveSec = 0.0;
        bool _wasPaused = false;
        bool _hasFinished = false;
        bool _wasCancelled = false;

        double _overallProgress = 0.0;
        double _smoothedEtaSeconds = -1.0;
        QString _progressSummary = "No active download.";

        QString _backgroundImagePath;
        bool _loadingBackgroundImage = false;
    signals:
        void TracksChanged();
        void TracksDownloadsCompletedChanged();
        void DownloadErrorsChanged();
        void OverallProgressChanged();
        void IsDownloadingChanged();
        void ProgressSummaryChanged();
        void DownloadButtonTextChanged();
        void DownloadButtonIconChanged();
        void DownloadButtonEnabledChanged();
        void DownloadButtonCancelsChanged();
        void PlayPauseButtonTextChanged();
        void PlayPauseButtonIconChanged();
        void RequestNotification(const std::string& message);
        void progressAnnouncementRequested(const QString& message);
};

#endif
