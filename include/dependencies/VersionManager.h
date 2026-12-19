#ifndef SELFUPDATER_H
#define SELFUPDATER_H

#include "GitHubAPI.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

class VersionManager
{
    public:
        static inline const std::string REPO_OWNER = "tylerchambliss";
        static inline const std::string REPO_NAME = "Echolite";
        static inline const std::string REPO_URL = "https://github.com/tylerchambliss/Echolite";
        static inline const std::string RELEASES_LATEST_URL = "https://github.com/tylerchambliss/Echolite/releases/latest";

        enum class EInstallType
        {
            WindowsInstaller,
            WindowsPortable,
            MacOSBundle,
            LinuxAppImage,
            LinuxTarball,
            Unknown
        };

        struct RuntimePlatformInfo
        {
            std::string OsName = "";
            std::string Arch = "";
            EInstallType InstallType = EInstallType::Unknown;
            std::string InstallTypeLabel = "";
            std::string ExpectedAssetName = "";
        };

        struct AppUpdateResult
        {
            bool Success = false;
            bool ShouldQuitApp = false;
            std::string Message = "";
        };

        static RuntimePlatformInfo GetRuntimePlatformInfo();
        static std::optional<GitHubRelease> GetLatestRelease(bool ignoreCache = false, std::string* errorOut = nullptr);
        static std::string GetLatestVersion(bool ignoreCache = false);
        static bool IsUpdateAvailable(bool ignoreCache = false);
        static int CompareVersions(const std::string& a, const std::string& b);
        static std::vector<GitHubRelease> GetReleases(const int& resultsPerPage, const int& page);
        static AppUpdateResult DownloadAndInstallUpdate(std::function<void(const std::string&)> statusCallback = nullptr);
    private:
        static inline std::string _latestVersionCache = "";
        static inline std::optional<GitHubRelease> _latestReleaseCache = std::nullopt;
};

#endif