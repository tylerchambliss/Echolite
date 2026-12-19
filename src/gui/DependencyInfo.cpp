#include "DependencyInfo.h"
#include "NetworkRequest.h"

#include <QPointer>

DependencyInfo::DependencyInfo(std::function<bool()> installedFunction, std::function<bool()> installedOnSystemFunction, std::function<std::string()> getVersionFunction, std::function<bool()> updateAvailableFunction, std::function<std::string(std::function<void(const std::string&)>)> updateFunction, std::function<std::string()> downloadFunction, std::function<QList<GUIReleaseInfo>(int, int)> getReleasesFunction, QObject* parent)
    : QObject(parent), _installedFunction(installedFunction), _installedOnSystemFunction(installedOnSystemFunction), _getVersionFunction(getVersionFunction), _updateAvailableFunction(updateAvailableFunction), _updateFunction(updateFunction), _downloadFunction(downloadFunction), _getReleasesFunction(getReleasesFunction)
{
    CheckInstalled();
    UpdateVersion();
}

void DependencyInfo::SetReleasesCacheSource(const std::string& source)
{
    _releasesCacheSource = source;
}

void DependencyInfo::SetStatusDetailThreadSafe(const std::string& status)
{
    QPointer<DependencyInfo> self(this);
    QString qStatus = QString::fromStdString(status);
    QMetaObject::invokeMethod(this, [self, qStatus]() {
        if (self)
            self->SetStatusDetail(qStatus);
    }, Qt::QueuedConnection);
}

QList<GUIReleaseInfo> DependencyInfo::GetReleases()
{
    return _releases;
}

void DependencyInfo::UpdateReleases(const int& resultsPerPage, const int& page, const bool& useCache)
{
    // TODO: Add view more button
    SetFailedToGetReleases(false);
    SetLoadingReleases(true);

    QPointer<DependencyInfo> self(this);
    std::string depName = _name.toStdString();
    auto getReleasesFn = _getReleasesFunction;
    std::thread([self, depName, getReleasesFn, resultsPerPage, page, useCache]() {
        if (!self || NetworkRequest::IsShuttingDown())
            return;

        QList<GUIReleaseInfo> releases;
        try {
            if (useCache && self) {
                releases = self->LoadReleasesCache();
                
                if (releases.size() == 0 && !NetworkRequest::IsShuttingDown())
                    releases = getReleasesFn(resultsPerPage, page);
            } else if (!NetworkRequest::IsShuttingDown()) {
                releases = getReleasesFn(resultsPerPage, page);
                if (releases.size() == 0 && self && !NetworkRequest::IsShuttingDown())
                    releases = self->LoadReleasesCache();
            }

            if (releases.size() != 0 && self && !NetworkRequest::IsShuttingDown())
                self->UpdateReleasesCache(releases);

            for (GUIReleaseInfo& release : releases) {
                std::string body = release.Body.toStdString();

                // Size down headers, they get too big in the gui otherwise
                body = StringUtils::ReplaceAll(body, "# ", "## ");
                body = StringUtils::ReplaceAll(body, "## ", "### ");

                // Angle brackets remove all following text, fix those
                body = StringUtils::ReplaceAll(body, "<", "&lt;");
                body = StringUtils::ReplaceAll(body, ">", "&gt;");

                release.Body = QString::fromStdString(body);
            }
        } catch (const std::exception& e) {
            Logger::Error("Exception while fetching releases for " + depName + ": " + std::string(e.what()));
            releases.clear();
        } catch (...) {
            Logger::Error("Unknown exception while fetching releases for " + depName);
            releases.clear();
        }

        if (!self || NetworkRequest::IsShuttingDown())
            return;

        // Call gui stuff on the main thread
        QMetaObject::invokeMethod(self, [self, releases]() {
            if (!self)
                return;

            self->SetLoadingReleases(false);

            if (releases.size() == 0) {
                self->SetFailedToGetReleases(true);
            } else {
                self->_releases = releases;
                emit self->ReleasesChanged();
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void DependencyInfo::UpdateReleasesCache(const QList<GUIReleaseInfo>& releases)
{
    std::filesystem::path filePath = GetReleasesCachePath();
    if (filePath.empty()) {
        Logger::Warning("Could not load releases cache for " + _name.toStdString() + ", the file path was not found");
        return;
    }

    nlohmann::json releasesJson = nlohmann::json::array();
    for (GUIReleaseInfo release : releases) {
        nlohmann::json releaseJson = {
            { "name", release.Name.toStdString() },
            { "body", release.Body.toStdString() }
        };

        releasesJson.push_back(releaseJson);
    };

    nlohmann::json json = {
        { "source", _releasesCacheSource },
        { "releases", std::move(releasesJson) }
    };

    std::ofstream file(filePath);
    std::string contents = json.dump(4);
    file << contents;
    file.close();
}

QList<GUIReleaseInfo> DependencyInfo::LoadReleasesCache()
{
    std::filesystem::path filePath = GetReleasesCachePath();
    if (filePath.empty()) {
        Logger::Warning("Could not load releases cache for " + _name.toStdString() + ", the file path was not found");
        return {};
    }

    std::ifstream file(filePath);
    if (!file.is_open()) {
        Logger::Warning("Could not open releases cache file at " + FileUtils::PathToUtf8(filePath));
        return {};
    }

    std::string contents = std::string((std::istreambuf_iterator<char>(file)), (std::istreambuf_iterator<char>()));
    file.close();

    if (contents.empty())
        return {};

    // Parse file
    nlohmann::json json;
    try {
        json = nlohmann::json::parse(contents);
    } catch (const std::exception& e) {
        Logger::Warning("Could not parse releases cache for " + _name.toStdString() + ": " + std::string(e.what()));
        return {};
    }

    // Require source-tagged cache format so stale caches from a different repo (e.g. upstream) are discarded
    if (!json.is_object() || !json.contains("source") || !json["source"].is_string() ||
        json["source"].get<std::string>() != _releasesCacheSource ||
        !json.contains("releases") || !json["releases"].is_array()) {
        Logger::Info("Discarding stale or mismatched releases cache for " + _name.toStdString() + " (expected source: " + _releasesCacheSource + ")");
        return {};
    }

    QList<GUIReleaseInfo> releases;
    for (const nlohmann::json& releaseJson : json["releases"]) {
        if (!releaseJson.is_object())
            continue;

        GUIReleaseInfo release;
        std::string name = (releaseJson.contains("name") && releaseJson["name"].is_string()) ? releaseJson["name"].get<std::string>() : "";
        std::string body = (releaseJson.contains("body") && releaseJson["body"].is_string()) ? releaseJson["body"].get<std::string>() : "";
        release.Name = QString::fromStdString(name);
        release.Body = QString::fromStdString(body);

        releases.push_back(release);
    }

    return releases;
}

std::filesystem::path DependencyInfo::GetReleasesCachePath()
{
    if (!_releasesFilePathCache.empty())
        return _releasesFilePathCache;

    std::filesystem::path cachePath = Paths::GetCacheDir();
    if (cachePath.empty())
        return "";

    _releasesFilePathCache = cachePath / (_name.toStdString() + "_Releases.json");
    return _releasesFilePathCache;
}

void DependencyInfo::CheckInstalled()
{
    SetInstalled(_installedFunction());
    SetInstalledOnSystem(_installedOnSystemFunction());
}

void DependencyInfo::CheckForUpdate(bool forceRefreshReleases)
{
    CheckInstalled();
    if (!_installed || _installedOnSystem) {
        UpdateReleases(30, 1, !forceRefreshReleases);
        return;
    }

    SetCheckingForUpdates(true);

    QPointer<DependencyInfo> self(this);
    std::string depName = _name.toStdString();
    auto updateAvailableFn = _updateAvailableFunction;
    std::thread([self, depName, updateAvailableFn, forceRefreshReleases]() {
        if (!self || NetworkRequest::IsShuttingDown())
            return;

        bool updateAvailable = false;
        try {
            updateAvailable = updateAvailableFn();
        } catch (const std::exception& e) {
            Logger::Error("Exception while checking updates for " + depName + ": " + std::string(e.what()));
        } catch (...) {
            Logger::Error("Unknown exception while checking updates for " + depName);
        }

        if (!self || NetworkRequest::IsShuttingDown())
            return;

        // Call gui stuff on the main thread
        QMetaObject::invokeMethod(self, [self, updateAvailable, forceRefreshReleases]() {
            if (!self)
                return;

            self->SetUpdateAvailable(updateAvailable);
            self->SetCheckingForUpdates(false);
            self->UpdateVersion();

            if (self->_updateAvailable || forceRefreshReleases)
                self->UpdateReleases(30, 1, false);
            else
                self->UpdateReleases();
        }, Qt::QueuedConnection);
    }).detach();
}   

void DependencyInfo::DownloadUpdate()
{
    CheckInstalled();
    if (!_installed || _installedOnSystem)
        return;

    SetStatusDetail("");
    SetUpdating(true);

    QPointer<DependencyInfo> self(this);
    std::string depName = _name.toStdString();
    auto updateFn = _updateFunction;
    std::thread([self, depName, updateFn]() {
        if (!self || NetworkRequest::IsShuttingDown())
            return;

        std::string updateErrorString;
        auto statusCb = [self](const std::string& status) {
            if (self)
                self->SetStatusDetailThreadSafe(status);
        };

        try {
            updateErrorString = updateFn(statusCb);
        } catch (const std::exception& e) {
            updateErrorString = "Unexpected error: " + std::string(e.what());
        } catch (...) {
            updateErrorString = "Unexpected error while updating " + depName;
        }

        if (!self || NetworkRequest::IsShuttingDown())
            return;

        // Call gui stuff on the main thread
        QMetaObject::invokeMethod(self, [self, depName, updateErrorString]() {
            if (!self)
                return;

            self->SetStatusDetail("");
            self->SetUpdating(false);

            if (updateErrorString.empty()) {
                Logger::Info("Successfully updated " + depName);
                self->SetUpdateAvailable(false);
                self->UpdateVersion();
            } else {
                Logger::Warning("Failed to update " + depName + ": " + updateErrorString);
                self->SetUpdateAvailable(true);

                emit self->updateError(QString::fromStdString(updateErrorString));
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void DependencyInfo::Download()
{
    CheckInstalled();
    if (_installed)
        return;

    SetDownloading(true);

    QPointer<DependencyInfo> self(this);
    std::string depName = _name.toStdString();
    auto downloadFn = _downloadFunction;
    std::thread([self, depName, downloadFn]() {
        if (!self || NetworkRequest::IsShuttingDown())
            return;

        std::string downloadErrorString;
        try {
            downloadErrorString = downloadFn();
        } catch (const std::exception& e) {
            downloadErrorString = "Unexpected error: " + std::string(e.what());
        } catch (...) {
            downloadErrorString = "Unexpected error while downloading";
        }

        if (!self || NetworkRequest::IsShuttingDown())
            return;

        // Call gui stuff on the main thread
        QMetaObject::invokeMethod(self, [self, depName, downloadErrorString]() {
            if (!self)
                return;

            self->SetDownloading(false);

            if (downloadErrorString.empty()) {
                Logger::Info("Successfully downloaded " + depName);
                self->CheckInstalled();
                self->UpdateVersion();
                self->SetUpdateAvailable(false);
            } else {
                Logger::Warning("Failed to download " + depName + ": " + downloadErrorString);

                emit self->downloadError(QString::fromStdString(downloadErrorString));
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void DependencyInfo::UpdateVersion()
{
    SetVersion(QString::fromStdString(_getVersionFunction()));
}
