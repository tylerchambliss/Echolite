#ifndef DEPENDENCYINFO_H
#define DEPENDENCYINFO_H

#include "Logger.h"
#include "EasyQProperties.h"
#include "GUIReleaseInfo.h"
#include "Paths.h"
#include "Config.h"

#include <functional>
#include <thread>

#include <QObject>
#include <QList>
#include <QMetaObject>

class DependencyInfo : public QObject
{
    Q_OBJECT

    public:
        enum class EDependency
        {
            Unknown,
            Echolite,
            Ffmpeg,
            Ytdlp,
            Quickjs
        };
        Q_ENUM(EDependency)

    SIMPLE_QPROPERTY(EDependency, type, Type, _type)
    SIMPLE_QPROPERTY(QString, name, Name, _name)
    SIMPLE_QPROPERTY(QString, version, Version, _version)
    SIMPLE_QPROPERTY(QString, iconSource, IconSource, _iconSource)
    Q_PROPERTY(QList<GUIReleaseInfo> releases READ GetReleases NOTIFY ReleasesChanged)

    SIMPLE_QPROPERTY(bool, installed, Installed, _installed)
    SIMPLE_QPROPERTY(bool, installedOnSystem, InstalledOnSystem, _installedOnSystem)
    SIMPLE_QPROPERTY(bool, updateAvailable, UpdateAvailable, _updateAvailable)
    SIMPLE_QPROPERTY(bool, checkingForUpdates, CheckingForUpdates, _checkingForUpdates)
    SIMPLE_QPROPERTY(bool, updating, Updating, _updating)
    SIMPLE_QPROPERTY(bool, downloading, Downloading, _downloading)
    SIMPLE_QPROPERTY(bool, loadingReleases, LoadingReleases, _loadingReleases)
    SIMPLE_QPROPERTY(bool, failedToGetReleases, FailedToGetReleases, _failedToGetReleases)
    SIMPLE_QPROPERTY(QString, statusDetail, StatusDetail, _statusDetail)

    public:
        explicit DependencyInfo(std::function<bool()> installedFunction, std::function<bool()> installedOnSystemFunction, std::function<std::string()> getVersionFunction, std::function<bool()> updateAvailableFunction, std::function<std::string(std::function<void(const std::string&)>)> updateFunction, std::function<std::string()> downloadFunction, std::function<QList<GUIReleaseInfo>(int, int)> getReleasesFunction, QObject* parent);

        void SetReleasesCacheSource(const std::string& source);
        void SetStatusDetailThreadSafe(const std::string& status);

        QList<GUIReleaseInfo> GetReleases();

        void CheckInstalled();
        void CheckForUpdate(bool forceRefreshReleases = false);
        void DownloadUpdate();
        Q_INVOKABLE void Download();
    private:
        void UpdateReleases(const int& resultsPerPage = 30, const int& page = 1, const bool& useCache = true);
        void UpdateVersion();

        void UpdateReleasesCache(const QList<GUIReleaseInfo>& releases);
        QList<GUIReleaseInfo> LoadReleasesCache();
        std::filesystem::path GetReleasesCachePath();
    private:
        std::function<bool()> _installedFunction;
        std::function<bool()> _installedOnSystemFunction;
        std::function<std::string()> _getVersionFunction;
        std::function<bool()> _updateAvailableFunction;
        std::function<std::string(std::function<void(const std::string&)>)> _updateFunction;
        std::function<std::string()> _downloadFunction;

        // params: resultsPerPage, page
        std::function<QList<GUIReleaseInfo>(int, int)> _getReleasesFunction;

        EDependency _type = EDependency::Unknown;
        QString _name = "";
        QString _version = "";
        QString _iconSource = "";
        QString _statusDetail = "";

        QList<GUIReleaseInfo> _releases;
        std::filesystem::path _releasesFilePathCache = "";
        std::string _releasesCacheSource = "";

        bool _installed = true;
        bool _installedOnSystem = true;
        bool _updateAvailable = false;
        bool _checkingForUpdates = false;
        bool _updating = false;
        bool _downloading = false;
        bool _loadingReleases = false;
        bool _failedToGetReleases = false;
    signals:
        void ReleasesChanged();

        // For qml
        void updateError(const QString& error);
        void updateInfo(const QString& message);
        void downloadError(const QString& error);
};

#endif