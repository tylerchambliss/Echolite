#include "UpdatesScreenGUI.h"

#include <QCoreApplication>
#include <QPointer>

UpdatesScreenGUI::UpdatesScreenGUI(QObject* parent) : QObject(parent)
{
    qmlRegisterUncreatableType<DependencyInfo>("Echolite.Info.Updates", 1, 0, "DependencyInfo", "Created in c++");

    DependencyInfo* echoliteInfo = CreateDependency(
        DependencyInfo::EDependency::Echolite,
        "Echolite",
        "qrc:/icons/Icon.svg",
        VersionManager::REPO_OWNER + "/" + VersionManager::REPO_NAME,
        []() -> bool {
            return true;
        },
        []() -> bool {
            return false;
        },
        []() -> std::string {
            return APP_VERSION;
        },
        []() -> bool {
            return VersionManager::IsUpdateAvailable(true);
        },
        [this](std::function<void(const std::string&)> statusCallback) -> std::string {
            VersionManager::AppUpdateResult result = VersionManager::DownloadAndInstallUpdate(statusCallback);
            if (!result.Success)
                return result.Message;

            if (result.ShouldQuitApp) {
                Logger::Info(result.Message);
                Logger::Flush();
                QMetaObject::invokeMethod(qApp, []() {
                    QCoreApplication::quit();
                }, Qt::QueuedConnection);
                return "";
            }

            QPointer<DependencyInfo> dep = _dependencies.value(DependencyInfo::EDependency::Echolite, nullptr);
            if (dep) {
                QString msg = QString::fromStdString(result.Message);
                QMetaObject::invokeMethod(dep, [dep, msg]() {
                    if (dep)
                        emit dep->updateInfo(msg);
                }, Qt::QueuedConnection);
            }
            return "";
        },
        []() -> std::string {
            return "";
        },
        [](int resultsPerPage, int page) -> QList<GUIReleaseInfo> {
            std::vector<GitHubRelease> releases = VersionManager::GetReleases(resultsPerPage, page);
            
            QList<GUIReleaseInfo> guiReleases;
            for (GitHubRelease release : releases) {
                GUIReleaseInfo guiRelease;
                guiRelease.Name = QString::fromStdString(release.Name);
                guiRelease.Body = QString::fromStdString(release.Body);

                guiReleases.push_back(guiRelease);
            }

            return guiReleases;
        }
    );
    (void)echoliteInfo;

    connect(echoliteInfo, &DependencyInfo::UpdateAvailableChanged, this, &UpdatesScreenGUI::LatestAppVersionChanged);
    connect(echoliteInfo, &DependencyInfo::CheckingForUpdatesChanged, this, [this, echoliteInfo]() {
        if (!echoliteInfo->GetCheckingForUpdates())
            emit LatestAppVersionChanged();
    });

    CreateDependency(
        DependencyInfo::EDependency::Ffmpeg,
        "FFmpeg",
        "qrc:/icons/dependencies/FFmpeg.png",
        "ffmpeg",
        []() -> bool {
            return Ffmpeg::IsInstalled();
        },
        []() -> bool {
            return !Ffmpeg::IsManaged();
        },
        []() -> std::string {
            return Ffmpeg::GetVersion();
        },
        []() -> bool {
            return Ffmpeg::IsUpdateAvailable(true);
        },
        [](std::function<void(const std::string&)> statusCallback) -> std::string {
            if (statusCallback) statusCallback("Updating FFmpeg...");
            return Ffmpeg::UpdateExecutable();
        },
        []() -> std::string {
            return Ffmpeg::DownloadExecutable();
        },
        [](int resultsPerPage, int page) -> QList<GUIReleaseInfo> {
            std::vector<GitHubRelease> releases = Ffmpeg::GetReleases(resultsPerPage, page);
            
            QList<GUIReleaseInfo> guiReleases;
            for (GitHubRelease release : releases) {
                GUIReleaseInfo guiRelease;
                guiRelease.Name = QString::fromStdString(release.Name);
                guiRelease.Body = QString::fromStdString(release.Body);

                guiReleases.push_back(guiRelease);
            }

            return guiReleases;
        }
    );

    CreateDependency(
        DependencyInfo::EDependency::Ytdlp,
        "yt-dlp",
        "qrc:/icons/dependencies/yt-dlp.png",
        "yt-dlp/yt-dlp",
        []() -> bool {
            return Ytdlp::IsInstalled();
        },
        []() -> bool {
            return !Ytdlp::IsManaged();
        },
        []() -> std::string {
            return Ytdlp::GetVersion();
        },
        []() -> bool {
            return Ytdlp::IsUpdateAvailable(true);
        },
        [](std::function<void(const std::string&)> statusCallback) -> std::string {
            if (statusCallback) statusCallback("Updating yt-dlp...");
            return Ytdlp::UpdateExecutable();
        },
        []() -> std::string {
            return Ytdlp::DownloadExecutable();
        },
        [](int resultsPerPage, int page) -> QList<GUIReleaseInfo> {
            std::vector<GitHubRelease> releases = Ytdlp::GetReleases(resultsPerPage, page);
            
            QList<GUIReleaseInfo> guiReleases;
            for (GitHubRelease release : releases) {
                GUIReleaseInfo guiRelease;
                guiRelease.Name = QString::fromStdString(release.Name);
                guiRelease.Body = QString::fromStdString(release.Body);

                guiReleases.push_back(guiRelease);
            }

            return guiReleases;
        }
    );

    CreateDependency(
        DependencyInfo::EDependency::Quickjs,
        "QuickJs",
        "qrc:/icons/dependencies/quickjs.png", // QuickJs has no icon, this is bellard's github icon
        "quickjs",
        []() -> bool {
            return JsRuntime::IsInstalled();
        },
        []() -> bool {
            return !JsRuntime::IsManaged();
        },
        []() -> std::string {
            return JsRuntime::GetVersion();
        },
        []() -> bool {
            return JsRuntime::IsUpdateAvailable(true);
        },
        [](std::function<void(const std::string&)> statusCallback) -> std::string {
            if (statusCallback) statusCallback("Updating QuickJS...");
            return JsRuntime::UpdateExecutable();
        },
        []() -> std::string {
            return JsRuntime::DownloadExecutable();
        },
        [](int resultsPerPage, int page) -> QList<GUIReleaseInfo> {
            std::vector<GitHubRelease> releases = JsRuntime::GetReleases(resultsPerPage, page);
            
            QList<GUIReleaseInfo> guiReleases;
            for (GitHubRelease release : releases) {
                GUIReleaseInfo guiRelease;
                guiRelease.Name = QString::fromStdString(release.Name);
                guiRelease.Body = QString::fromStdString(release.Body);

                guiReleases.push_back(guiRelease);
            }

            return guiReleases;
        }
    );

    CheckAllDependenciesInstalled();
    CheckAllDependenciesUpToDate();
    
    SelectDependency(DependencyInfo::EDependency::Echolite);
}

QString UpdatesScreenGUI::GetPlatformInfo() const
{
    return QString::fromStdString(VersionManager::GetRuntimePlatformInfo().InstallTypeLabel);
}

QString UpdatesScreenGUI::GetLatestAppVersion() const
{
    return QString::fromStdString(VersionManager::GetLatestVersion(false));
}

void UpdatesScreenGUI::SelectDependency(const DependencyInfo::EDependency& dependency)
{
    _selectedDependencyType = dependency;
    emit SelectedDependencyChanged();
}

DependencyInfo* UpdatesScreenGUI::GetDependency(const DependencyInfo::EDependency& dependency) const
{
    return _dependencies.value(dependency, nullptr);
}

DependencyInfo* UpdatesScreenGUI::GetSelectedDependency() const
{
    return GetDependency(_selectedDependencyType);
}

DependencyInfo* UpdatesScreenGUI::CreateDependency(const DependencyInfo::EDependency& type, const QString& name, const QString& iconSource, const std::string& cacheSource, std::function<bool()> installedFunction, std::function<bool()> installedOnSystemFunction, std::function<std::string()> getVersionFunction, std::function<bool()> updateAvailableFunction, std::function<std::string(std::function<void(const std::string&)>)> updateFunction, std::function<std::string()> downloadFunction, std::function<QList<GUIReleaseInfo>(int, int)> getReleasesFunction)
{
    DependencyInfo* dependencyInfo = new DependencyInfo(installedFunction, installedOnSystemFunction, getVersionFunction, updateAvailableFunction, updateFunction, downloadFunction, getReleasesFunction, this);
    dependencyInfo->SetType(type);
    dependencyInfo->SetName(name);
    dependencyInfo->SetIconSource(iconSource);
    dependencyInfo->SetReleasesCacheSource(cacheSource);
    _dependencies.insert(type, dependencyInfo);

    connect(dependencyInfo, &DependencyInfo::InstalledChanged, this, &UpdatesScreenGUI::CheckAllDependenciesInstalled);
    connect(dependencyInfo, &DependencyInfo::InstalledChanged, this, &UpdatesScreenGUI::CheckAllDependenciesUpToDate);
    connect(dependencyInfo, &DependencyInfo::InstalledOnSystemChanged, this, &UpdatesScreenGUI::CheckAllDependenciesUpToDate);
    connect(dependencyInfo, &DependencyInfo::UpdateAvailableChanged, this, &UpdatesScreenGUI::CheckAllDependenciesUpToDate);

    // Start update check after name and cache source are initialized to avoid racing the worker thread
    if (Config::AutoCheckForUpdates)
        dependencyInfo->CheckForUpdate();

    return dependencyInfo;
}

void UpdatesScreenGUI::CheckAllDependenciesInstalled()
{
    for (DependencyInfo* info : _dependencies) {
        if (!info->GetInstalled()) {
            SetAllInstalled(false);
            return;
        }
    }

    SetAllInstalled(true);
}

void UpdatesScreenGUI::CheckAllDependenciesUpToDate()
{
    bool anyUpdate = false;
    bool anyDepUpdate = false;

    for (auto it = _dependencies.constBegin(); it != _dependencies.constEnd(); ++it) {
        DependencyInfo* info = it.value();
        if (info->GetUpdateAvailable()) {
            anyUpdate = true;
            if (it.key() != DependencyInfo::EDependency::Echolite &&
                info->GetInstalled() &&
                !info->GetInstalledOnSystem()) {
                anyDepUpdate = true;
            }
        }
    }

    SetAnyUpdateAvailable(anyUpdate);
    SetAnyDependencyUpdateAvailable(anyDepUpdate);
}

void UpdatesScreenGUI::CheckForUpdatesButtonClicked()
{
    DependencyInfo* info = _dependencies[_selectedDependencyType];

    if (!info->GetInstalled())
        info->Download();
    else if (info->GetUpdateAvailable())
        info->DownloadUpdate();
    else
        info->CheckForUpdate(true);
}

void UpdatesScreenGUI::SourceButtonClicked()
{
    switch (_selectedDependencyType) {
        case DependencyInfo::EDependency::Echolite:
            QDesktopServices::openUrl(QUrl(QString::fromStdString(VersionManager::REPO_URL)));
            break;
        case DependencyInfo::EDependency::Ffmpeg:
            QDesktopServices::openUrl(QUrl("https://ffmpeg.org"));
            break;
        case DependencyInfo::EDependency::Ytdlp:
            QDesktopServices::openUrl(QUrl("https://github.com/yt-dlp/yt-dlp"));
            break;
        case DependencyInfo::EDependency::Quickjs:
            QDesktopServices::openUrl(QUrl("https://bellard.org/quickjs"));
            break;
    }
}