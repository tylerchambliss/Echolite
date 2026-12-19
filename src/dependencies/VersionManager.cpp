#include "VersionManager.h"

#include "ArchiveHandler.h"
#include "EnvironmentUtils.h"
#include "ExternalProcess.h"
#include "FileUtils.h"
#include "Logger.h"
#include "NetworkRequest.h"
#include "Paths.h"
#include "StringUtils.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
    #include <windows.h>
    #include <shellapi.h>
#elif defined(__APPLE__)
    #include <cerrno>
    #include <cstring>
    #include <fcntl.h>
    #include <sys/sysctl.h>
    #include <sys/wait.h>
    #include <unistd.h>
#else
    #include <cerrno>
    #include <cstring>
    #include <fcntl.h>
    #include <unistd.h>
#endif

namespace
{
    std::string StripLeadingV(const std::string& version)
    {
        if (!version.empty() && (version[0] == 'v' || version[0] == 'V'))
            return version.substr(1);
        return version;
    }

    std::vector<int> ParseVersionParts(const std::string& rawVersion)
    {
        std::string v = StripLeadingV(rawVersion);
        // Drop any pre-release / build suffix (-beta, +build, etc.)
        size_t suffixPos = v.find_first_of("-+ ");
        if (suffixPos != std::string::npos)
            v = v.substr(0, suffixPos);

        std::vector<int> parts;
        std::stringstream ss(v);
        std::string segment;
        while (std::getline(ss, segment, '.')) {
            if (segment.empty()) {
                parts.push_back(0);
                continue;
            }
            int value = 0;
            bool hasDigit = false;
            for (char c : segment) {
                if (std::isdigit(static_cast<unsigned char>(c))) {
                    hasDigit = true;
                    value = value * 10 + (c - '0');
                } else {
                    break;
                }
            }
            parts.push_back(hasDigit ? value : 0);
        }
        return parts;
    }

    bool EqualsIgnoreCase(const std::string& a, const std::string& b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); i++) {
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        }
        return true;
    }

    std::string FormatProgressMessage(uint64_t downloaded, uint64_t total)
    {
        if (total > 0) {
            int percent = static_cast<int>((downloaded * 100ULL) / total);
            percent = std::clamp(percent, 0, 100);
            return "Downloading... " + std::to_string(percent) + "%";
        }
        double mb = static_cast<double>(downloaded) / (1024.0 * 1024.0);
        std::ostringstream oss;
        oss.precision(1);
        oss << std::fixed << "Downloading... " << mb << " MB";
        return oss.str();
    }

#ifdef _WIN32
    std::string EscapePowerShellSingleQuote(const std::string& value)
    {
        return StringUtils::ReplaceAll(value, "'", "''");
    }

    std::wstring NormalizeWindowsPath(const std::wstring& path)
    {
        std::wstring result = path;
        std::replace(result.begin(), result.end(), L'/', L'\\');
        while (result.size() > 3 && result.back() == L'\\')
            result.pop_back();
        std::transform(result.begin(), result.end(), result.begin(), [](wchar_t c) {
            return static_cast<wchar_t>(towlower(c));
        });
        return result;
    }

    bool ReadRegistryStringValue(HKEY root, const wchar_t* subKey, const wchar_t* valueName, std::wstring& out)
    {
        HKEY hKey = nullptr;
        LONG openRes = RegOpenKeyExW(root, subKey, 0, KEY_READ, &hKey);
        if (openRes != ERROR_SUCCESS)
            return false;

        DWORD type = 0;
        DWORD sizeBytes = 0;
        LONG queryRes = RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &sizeBytes);
        if (queryRes != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || sizeBytes == 0) {
            RegCloseKey(hKey);
            return false;
        }

        std::wstring buffer(sizeBytes / sizeof(wchar_t), L'\0');
        queryRes = RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buffer.data()), &sizeBytes);
        RegCloseKey(hKey);
        if (queryRes != ERROR_SUCCESS)
            return false;

        while (!buffer.empty() && buffer.back() == L'\0')
            buffer.pop_back();

        out = std::move(buffer);
        return !out.empty();
    }

    bool DetectWindowsInstaller(const std::filesystem::path& exeDir)
    {
        std::error_code ec;
        if (!exeDir.empty() && std::filesystem::exists(exeDir / "unins000.exe", ec))
            return true;

        ec.clear();
        if (!exeDir.empty() && std::filesystem::is_directory(exeDir, ec)) {
            for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(exeDir, ec)) {
                if (ec)
                    break;
                if (!entry.is_regular_file(ec))
                    continue;
                std::string fname = StringUtils::ToLower(FileUtils::PathToUtf8(entry.path().filename()));
                if (StringUtils::StartsWith(fname, "unins") && StringUtils::EndsWith(fname, ".exe")) {
                    std::filesystem::path datPath = entry.path();
                    datPath.replace_extension(".dat");
                    std::error_code datEc;
                    if (std::filesystem::exists(datPath, datEc))
                        return true;
                }
            }
        }

        if (exeDir.empty())
            return false;

        const std::wstring normalizedExeDir = NormalizeWindowsPath(exeDir.wstring());
        const wchar_t* uninstallKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{C5F6BC78-9EDE-4168-A0E9-1D22F8B8B6AC}_is1";
        const HKEY roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
        const wchar_t* valueNames[] = { L"InstallLocation", L"Inno Setup: App Path" };

        for (HKEY root : roots) {
            for (const wchar_t* valueName : valueNames) {
                std::wstring regPath;
                if (ReadRegistryStringValue(root, uninstallKey, valueName, regPath)) {
                    if (NormalizeWindowsPath(regPath) == normalizedExeDir)
                        return true;
                }
            }
        }

        return false;
    }

    bool IsWindowsDirWritable(const std::filesystem::path& dir)
    {
        std::filesystem::path probe = dir / (".echolite_update_probe_" + std::to_string(GetCurrentProcessId()));
        std::ofstream file(probe, std::ios::binary | std::ios::trunc);
        if (!file.is_open())
            return false;
        file << "ok";
        file.flush();
        bool ok = file.good();
        file.close();
        std::error_code ec;
        std::filesystem::remove(probe, ec);
        return ok;
    }

    bool WriteUtf8BomScript(const std::filesystem::path& scriptPath, const std::string& content, std::string& errorOut)
    {
        std::ofstream script(scriptPath, std::ios::binary | std::ios::trunc);
        if (!script.is_open()) {
            errorOut = "Could not create updater script at " + FileUtils::PathToUtf8(scriptPath);
            return false;
        }
        const unsigned char bom[] = { 0xEF, 0xBB, 0xBF };
        script.write(reinterpret_cast<const char*>(bom), sizeof(bom));
        script.write(content.data(), static_cast<std::streamsize>(content.size()));
        script.flush();
        if (!script.good()) {
            errorOut = "Failed writing updater script at " + FileUtils::PathToUtf8(scriptPath);
            return false;
        }
        return true;
    }

    bool LaunchDetachedPowerShell(const std::filesystem::path& scriptPath, bool elevate, std::string& errorOut)
    {
        std::wstring args = L"-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File \"" + scriptPath.wstring() + L"\"";
        const wchar_t* verb = elevate ? L"runas" : L"open";
        HINSTANCE result = ShellExecuteW(nullptr, verb, L"powershell.exe", args.c_str(), nullptr, SW_HIDE);
        INT_PTR code = reinterpret_cast<INT_PTR>(result);
        if (code <= 32) {
            errorOut = "Failed to launch PowerShell updater helper (ShellExecute error code " + std::to_string(code) + ")";
            return false;
        }
        return true;
    }
#else
    std::string EscapePosixSingleQuote(const std::string& value)
    {
        return StringUtils::ReplaceAll(value, "'", "'\\''");
    }

    bool WriteShellScript(const std::filesystem::path& scriptPath, const std::string& content, std::string& errorOut)
    {
        std::ofstream script(scriptPath, std::ios::binary | std::ios::trunc);
        if (!script.is_open()) {
            errorOut = "Could not create updater script at " + FileUtils::PathToUtf8(scriptPath);
            return false;
        }
        script.write(content.data(), static_cast<std::streamsize>(content.size()));
        script.flush();
        if (!script.good()) {
            errorOut = "Failed writing updater script at " + FileUtils::PathToUtf8(scriptPath);
            return false;
        }
        script.close();

        std::error_code permEc;
        std::filesystem::permissions(
            scriptPath,
            std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec,
            std::filesystem::perm_options::add,
            permEc
        );
        return true;
    }

    bool LaunchDetachedShellScript(const std::filesystem::path& scriptPath, std::string& errorOut)
    {
        std::string scriptStr = FileUtils::PathToUtf8(scriptPath);
        pid_t pid = fork();
        if (pid < 0) {
            errorOut = std::string("Failed to fork updater script: ") + strerror(errno);
            return false;
        }

        if (pid == 0) {
            setsid();
            int devNull = open("/dev/null", O_RDWR);
            if (devNull >= 0) {
                dup2(devNull, STDIN_FILENO);
                dup2(devNull, STDOUT_FILENO);
                dup2(devNull, STDERR_FILENO);
                if (devNull > STDERR_FILENO)
                    close(devNull);
            }
            char* argv[] = {
                const_cast<char*>("/bin/sh"),
                const_cast<char*>(scriptStr.c_str()),
                nullptr
            };
            execv("/bin/sh", argv);
            _exit(127);
        }

        return true;
    }
#endif

#ifdef __APPLE__
    std::string EscapeAppleScriptString(const std::string& value)
    {
        std::string escaped = StringUtils::ReplaceAll(value, "\\", "\\\\");
        escaped = StringUtils::ReplaceAll(escaped, "\"", "\\\"");
        return escaped;
    }

    std::filesystem::path FindEnclosingAppBundle(const std::filesystem::path& exePath)
    {
        std::error_code ec;
        std::filesystem::path current = std::filesystem::weakly_canonical(exePath, ec);
        if (ec)
            current = exePath;

        while (!current.empty() && current != current.parent_path()) {
            if (current.extension() == ".app")
                return current;
            current = current.parent_path();
        }
        return {};
    }

    bool IsRunningUnderRosetta()
    {
        int translated = 0;
        size_t size = sizeof(translated);
        if (sysctlbyname("sysctl.proc_translated", &translated, &size, nullptr, 0) == 0)
            return translated == 1;
        return false;
    }
#endif
}

VersionManager::RuntimePlatformInfo VersionManager::GetRuntimePlatformInfo()
{
    RuntimePlatformInfo info;

#ifdef _WIN32
    info.OsName = "Windows";
    #if defined(_M_ARM64) || defined(__aarch64__) || defined(IS_ARM_CPU)
        info.Arch = "arm64";
    #else
        info.Arch = "x64";
    #endif

    std::filesystem::path exePath = Paths::GetExecutablePath();
    std::filesystem::path exeDir = exePath.empty() ? std::filesystem::path() : exePath.parent_path();
    bool isInstaller = DetectWindowsInstaller(exeDir);
    if (isInstaller) {
        info.InstallType = EInstallType::WindowsInstaller;
        info.InstallTypeLabel = "Windows " + info.Arch + " (Installer)";
        info.ExpectedAssetName = "Echolite-Windows-" + info.Arch + "-Installer.exe";
    } else {
        info.InstallType = EInstallType::WindowsPortable;
        info.InstallTypeLabel = "Windows " + info.Arch + " (Portable)";
        info.ExpectedAssetName = "Echolite-Windows-" + info.Arch + ".zip";
    }
#elif defined(__APPLE__)
    info.OsName = "macOS";
    #if defined(__arm64__) || defined(__aarch64__) || defined(IS_ARM_CPU)
        info.Arch = "arm64";
    #else
        info.Arch = IsRunningUnderRosetta() ? "arm64" : "x86_64";
    #endif

    info.InstallType = EInstallType::MacOSBundle;
    info.InstallTypeLabel = (info.Arch == "arm64") ? "macOS (Apple Silicon)" : "macOS (Intel x86_64)";
    info.ExpectedAssetName = "Echolite-MacOS-" + info.Arch + ".dmg";
#else
    info.OsName = "Linux";
    #if defined(__aarch64__) || defined(__arm64__) || defined(IS_ARM_CPU)
        info.Arch = "aarch64";
    #else
        info.Arch = "x86_64";
    #endif

    EnvironmentVariable<std::string> appImageEnv = EnvironmentUtils::GetVariable("APPIMAGE");
    if (appImageEnv.Exists && !appImageEnv.Value.empty()) {
        info.InstallType = EInstallType::LinuxAppImage;
        info.InstallTypeLabel = "Linux " + info.Arch + " (AppImage)";
        info.ExpectedAssetName = "Echolite-Linux-" + info.Arch + ".AppImage";
    } else {
        info.InstallType = EInstallType::LinuxTarball;
        info.InstallTypeLabel = "Linux " + info.Arch + " (Tarball)";
        info.ExpectedAssetName = "Echolite-Linux-" + info.Arch + ".tar.gz";
    }
#endif

    return info;
}

int VersionManager::CompareVersions(const std::string& a, const std::string& b)
{
    std::vector<int> partsA = ParseVersionParts(a);
    std::vector<int> partsB = ParseVersionParts(b);
    size_t maxLen = std::max(partsA.size(), partsB.size());

    for (size_t i = 0; i < maxLen; i++) {
        int valA = i < partsA.size() ? partsA[i] : 0;
        int valB = i < partsB.size() ? partsB[i] : 0;
        if (valA < valB) return -1;
        if (valA > valB) return 1;
    }

    return 0;
}

std::optional<GitHubRelease> VersionManager::GetLatestRelease(bool ignoreCache, std::string* errorOut)
{
    if (!ignoreCache && _latestReleaseCache.has_value())
        return _latestReleaseCache;

    std::optional<GitHubRelease> release = GitHubAPI::GetLatestRelease(REPO_OWNER, REPO_NAME, errorOut);
    if (release.has_value()) {
        _latestReleaseCache = release;
        if (!release->TagName.empty())
            _latestVersionCache = StripLeadingV(release->TagName);
    }

    return release;
}

std::string VersionManager::GetLatestVersion(bool ignoreCache)
{
    if (!ignoreCache && !_latestVersionCache.empty())
        return _latestVersionCache;

    std::optional<GitHubRelease> latestRelease = GetLatestRelease(ignoreCache, nullptr);
    if (latestRelease.has_value() && !latestRelease->TagName.empty()) {
        _latestVersionCache = StripLeadingV(latestRelease->TagName);
        return _latestVersionCache;
    }

    std::string latestTag = GitHubAPI::GetLatestTag(REPO_OWNER, REPO_NAME);
    if (latestTag.empty())
        return "";

    _latestVersionCache = StripLeadingV(latestTag);
    return _latestVersionCache;
}

bool VersionManager::IsUpdateAvailable(bool ignoreCache)
{
    std::string latestVersion = GetLatestVersion(ignoreCache);
    if (latestVersion.empty())
        return false;

    return CompareVersions(latestVersion, APP_VERSION) > 0;
}

std::vector<GitHubRelease> VersionManager::GetReleases(const int& resultsPerPage, const int& page)
{
    return GitHubAPI::GetReleases(REPO_OWNER, REPO_NAME, resultsPerPage, page);
}

VersionManager::AppUpdateResult VersionManager::DownloadAndInstallUpdate(std::function<void(const std::string&)> statusCallback)
{
    auto reportStatus = [&](const std::string& msg) {
        if (statusCallback)
            statusCallback(msg);
    };

    RuntimePlatformInfo info = GetRuntimePlatformInfo();
    Logger::Info("Starting self-update for " + info.InstallTypeLabel + " (expected asset: " + info.ExpectedAssetName + ")");

    reportStatus("Checking release...");
    std::string apiError;
    std::optional<GitHubRelease> releaseOpt = GetLatestRelease(true, &apiError);
    if (!releaseOpt.has_value()) {
        return {
            false,
            false,
            "Could not fetch the latest release from " + REPO_OWNER + "/" + REPO_NAME + ".\n\n" +
            (apiError.empty() ? "No error details returned." : apiError)
        };
    }

    const GitHubRelease& release = *releaseOpt;
    const GitHubAsset* matchedAsset = nullptr;
    for (const GitHubAsset& asset : release.Assets) {
        if (EqualsIgnoreCase(asset.Name, info.ExpectedAssetName)) {
            matchedAsset = &asset;
            break;
        }
    }

    if (matchedAsset == nullptr) {
        std::ostringstream oss;
        oss << "No matching update package was found for your system.\n\n";
        oss << "Detected: " << info.InstallTypeLabel << "\n";
        oss << "Expected file: " << info.ExpectedAssetName << "\n";
        oss << "Release: " << release.TagName << "\n\n";
        if (release.Assets.empty()) {
            oss << "Available files: (none)";
        } else {
            oss << "Available files:\n";
            for (const GitHubAsset& asset : release.Assets)
                oss << "  - " << asset.Name << "\n";
        }
        return { false, false, oss.str() };
    }

    std::error_code ec;
    std::filesystem::path stagingDir = Paths::GetTempDir() / "Updates";
    if (std::filesystem::exists(stagingDir, ec)) {
        std::filesystem::remove_all(stagingDir, ec);
        ec.clear();
    }
    std::filesystem::create_directories(stagingDir, ec);
    if (ec) {
        return {
            false,
            false,
            "Could not create update staging folder (" + FileUtils::PathToUtf8(stagingDir) + "): " + ec.message()
        };
    }

    std::filesystem::path downloadPath = stagingDir / FileUtils::PathFromUtf8(matchedAsset->Name);
    Logger::Info("Downloading update asset " + matchedAsset->Name + " from " + matchedAsset->DownloadUrl);

    int lastPercent = -1;
    auto lastUpdate = std::chrono::steady_clock::now();
    reportStatus("Downloading... 0%");

    NetworkRequest request;
    request.Url = matchedAsset->DownloadUrl;
    request.SetHeader("User-Agent", REPO_OWNER + "/" + REPO_NAME);
    NetworkResponse response = request.DownloadToFile(downloadPath, [&](uint64_t downloaded, uint64_t total) {
        if (!statusCallback)
            return;
        auto now = std::chrono::steady_clock::now();
        int percent = total > 0 ? static_cast<int>((downloaded * 100ULL) / total) : -1;
        bool shouldReport = (percent >= 0 && percent >= lastPercent + 2) ||
                            (percent == 100 && lastPercent != 100) ||
                            (now - lastUpdate >= std::chrono::milliseconds(250));
        if (shouldReport) {
            lastPercent = percent;
            lastUpdate = now;
            statusCallback(FormatProgressMessage(downloaded, total));
        }
    });

    if (response.CurlCode != CURLE_OK || response.HTTPCode < 200 || response.HTTPCode >= 300) {
        return {
            false,
            false,
            "Failed to download " + matchedAsset->Name + ":\n" + response.GetErrorSummary()
        };
    }

    ec.clear();
    if (!std::filesystem::exists(downloadPath, ec)) {
        return {
            false,
            false,
            "Downloaded file is missing at " + FileUtils::PathToUtf8(downloadPath) +
            (ec ? " (" + ec.message() + ")" : "")
        };
    }

    ec.clear();
    uint64_t actualSize = std::filesystem::file_size(downloadPath, ec);
    if (ec || (matchedAsset->Size > 0 && actualSize != matchedAsset->Size)) {
        std::error_code rmEc;
        std::filesystem::remove(downloadPath, rmEc);
        std::ostringstream oss;
        oss << "Downloaded update package failed size verification for " << matchedAsset->Name << ".";
        if (ec) {
            oss << " (" << ec.message() << ")";
        } else {
            oss << " Expected " << matchedAsset->Size << " bytes, got " << actualSize << " bytes.";
        }
        return { false, false, oss.str() };
    }

    reportStatus("Preparing installation...");

    std::filesystem::path exePath = Paths::GetExecutablePath();
    std::filesystem::path exeDir = exePath.empty() ? std::filesystem::path() : exePath.parent_path();

#ifdef _WIN32
    DWORD pid = GetCurrentProcessId();
    std::filesystem::path scriptPath = stagingDir / "apply_update.ps1";

    if (info.InstallType == EInstallType::WindowsInstaller) {
        std::string installerEsc = EscapePowerShellSingleQuote(FileUtils::PathToUtf8(downloadPath));
        std::string exeEsc = EscapePowerShellSingleQuote(FileUtils::PathToUtf8(exePath));
        std::string stagingEsc = EscapePowerShellSingleQuote(FileUtils::PathToUtf8(stagingDir));

        std::ostringstream ps;
        ps << "$ErrorActionPreference = 'SilentlyContinue'\n";
        ps << "$targetPid = " << pid << "\n";
        ps << "for ($i = 0; $i -lt 150; $i++) {\n";
        ps << "    if (-not (Get-Process -Id $targetPid -ErrorAction SilentlyContinue)) { break }\n";
        ps << "    Start-Sleep -Milliseconds 200\n";
        ps << "}\n";
        ps << "Start-Process -FilePath '" << installerEsc << "' -ArgumentList '/SILENT','/SP-','/CLOSEAPPLICATIONS' -Wait\n";
        ps << "$launchPath = '" << exeEsc << "'\n";
        ps << "if (-not (Test-Path $launchPath)) {\n";
        ps << "    foreach ($regPath in @('HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{C5F6BC78-9EDE-4168-A0E9-1D22F8B8B6AC}_is1','HKLM:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{C5F6BC78-9EDE-4168-A0E9-1D22F8B8B6AC}_is1')) {\n";
        ps << "        $loc = (Get-ItemProperty -Path $regPath -Name 'InstallLocation' -ErrorAction SilentlyContinue).InstallLocation\n";
        ps << "        if ($loc) {\n";
        ps << "            $candidate = Join-Path $loc 'Echolite.exe'\n";
        ps << "            if (Test-Path $candidate) { $launchPath = $candidate; break }\n";
        ps << "        }\n";
        ps << "    }\n";
        ps << "}\n";
        ps << "if (Test-Path $launchPath) { Start-Process -FilePath $launchPath }\n";
        ps << "Start-Sleep -Seconds 2\n";
        ps << "Remove-Item -LiteralPath '" << installerEsc << "' -Force -ErrorAction SilentlyContinue\n";
        ps << "Remove-Item -LiteralPath '" << stagingEsc << "' -Recurse -Force -ErrorAction SilentlyContinue\n";

        std::string scriptErr;
        if (!WriteUtf8BomScript(scriptPath, ps.str(), scriptErr))
            return { false, false, scriptErr };
        if (!LaunchDetachedPowerShell(scriptPath, false, scriptErr))
            return { false, false, scriptErr };

        return { true, true, "Update downloaded. Installing and restarting Echolite..." };
    }

    if (info.InstallType == EInstallType::WindowsPortable) {
        if (exeDir.empty())
            return { false, false, "Could not determine Echolite executable directory for portable update." };

        reportStatus("Extracting update...");
        std::filesystem::path extractDir = stagingDir / "extracted";
        std::filesystem::create_directories(extractDir, ec);
        if (ec) {
            return { false, false, "Could not create extraction folder: " + ec.message() };
        }

        if (!ArchiveHandler::Extract(downloadPath, extractDir)) {
            return {
                false,
                false,
                "Failed to extract update archive " + FileUtils::PathToUtf8(downloadPath) + ". Check the logs for details."
            };
        }

        ec.clear();
        if (!std::filesystem::exists(extractDir / "Echolite.exe", ec)) {
            return {
                false,
                false,
                "Extracted portable archive is missing Echolite.exe."
            };
        }

        bool writable = IsWindowsDirWritable(exeDir);
        std::string extractEsc = EscapePowerShellSingleQuote(FileUtils::PathToUtf8(extractDir));
        std::string destEsc = EscapePowerShellSingleQuote(FileUtils::PathToUtf8(exeDir));
        std::string exeEsc = EscapePowerShellSingleQuote(FileUtils::PathToUtf8(exeDir / "Echolite.exe"));
        std::string stagingEsc = EscapePowerShellSingleQuote(FileUtils::PathToUtf8(stagingDir));

        std::ostringstream ps;
        ps << "$ErrorActionPreference = 'Continue'\n";
        ps << "$targetPid = " << pid << "\n";
        ps << "for ($i = 0; $i -lt 150; $i++) {\n";
        ps << "    if (-not (Get-Process -Id $targetPid -ErrorAction SilentlyContinue)) { break }\n";
        ps << "    Start-Sleep -Milliseconds 200\n";
        ps << "}\n";
        ps << "Start-Sleep -Milliseconds 500\n";
        ps << "$copied = $false\n";
        ps << "for ($attempt = 1; $attempt -le 5; $attempt++) {\n";
        ps << "    try {\n";
        ps << "        Copy-Item -Path '" << extractEsc << "\\*' -Destination '" << destEsc << "' -Recurse -Force -ErrorAction Stop\n";
        ps << "        $copied = $true\n";
        ps << "        break\n";
        ps << "    } catch {\n";
        ps << "        Start-Sleep -Seconds 1\n";
        ps << "    }\n";
        ps << "}\n";
        ps << "if (Test-Path '" << exeEsc << "') { Start-Process -FilePath '" << exeEsc << "' }\n";
        ps << "Start-Sleep -Seconds 2\n";
        ps << "Remove-Item -LiteralPath '" << stagingEsc << "' -Recurse -Force -ErrorAction SilentlyContinue\n";

        std::string scriptErr;
        if (!WriteUtf8BomScript(scriptPath, ps.str(), scriptErr))
            return { false, false, scriptErr };
        if (!LaunchDetachedPowerShell(scriptPath, !writable, scriptErr))
            return { false, false, scriptErr };

        return { true, true, "Update downloaded. Applying portable update and restarting Echolite..." };
    }
#elif defined(__APPLE__)
    std::filesystem::path appBundle = FindEnclosingAppBundle(exePath);
    if (appBundle.empty()) {
        ExternalProcess openProc("/usr/bin/open");
        openProc.AddArgument(FileUtils::PathToUtf8(downloadPath));
        ExternalProcessResult openRes = openProc.Execute(15000);
        if (!openRes.Started || openRes.ExitCode != 0) {
            return {
                false,
                false,
                "Downloaded " + FileUtils::PathToUtf8(downloadPath) + " but failed to open it: " + openRes.GetStatusSummary() +
                (openRes.Output.empty() ? "" : "\n" + openRes.Output)
            };
        }
        return {
            true,
            false,
            "Downloaded update to:\n" + FileUtils::PathToUtf8(downloadPath) + "\n\nThe disk image has been opened (not running from a .app bundle)."
        };
    }

    reportStatus("Mounting disk image...");
    std::filesystem::path mountDir = stagingDir / "dmg_mount";
    std::filesystem::create_directories(mountDir, ec);
    if (ec)
        return { false, false, "Could not create DMG mount directory: " + ec.message() };

    ExternalProcess attachProc("/usr/bin/hdiutil");
    attachProc.AddArgument("attach");
    attachProc.AddArgument("-nobrowse");
    attachProc.AddArgument("-noautoopen");
    attachProc.AddArgument("-mountpoint", FileUtils::PathToUtf8(mountDir));
    attachProc.AddArgument(FileUtils::PathToUtf8(downloadPath));
    ExternalProcessResult attachRes = attachProc.Execute(120000);
    if (!attachRes.Started || attachRes.ExitCode != 0) {
        return {
            false,
            false,
            "Failed to mount update disk image (" + attachRes.GetStatusSummary() + "):\n" + attachRes.Output
        };
    }

    auto detachDmg = [&]() {
        ExternalProcess detachProc("/usr/bin/hdiutil");
        detachProc.AddArgument("detach");
        detachProc.AddArgument(FileUtils::PathToUtf8(mountDir));
        detachProc.AddArgument("-force");
        detachProc.Execute(30000);
    };

    std::filesystem::path mountedApp = mountDir / "Echolite.app";
    ec.clear();
    if (!std::filesystem::exists(mountedApp, ec)) {
        detachDmg();
        return {
            false,
            false,
            "Update disk image did not contain Echolite.app at " + FileUtils::PathToUtf8(mountedApp)
        };
    }

    reportStatus("Staging new version...");
    std::filesystem::path stagedApp = stagingDir / "Echolite.app";
    ExternalProcess dittoProc("/usr/bin/ditto");
    dittoProc.AddArgument(FileUtils::PathToUtf8(mountedApp));
    dittoProc.AddArgument(FileUtils::PathToUtf8(stagedApp));
    ExternalProcessResult dittoRes = dittoProc.Execute(120000);
    detachDmg();

    if (!dittoRes.Started || dittoRes.ExitCode != 0) {
        return {
            false,
            false,
            "Failed to copy updated Echolite.app (" + dittoRes.GetStatusSummary() + "):\n" + dittoRes.Output
        };
    }

    ExternalProcess xattrProc("/usr/bin/xattr");
    xattrProc.AddArgument("-cr");
    xattrProc.AddArgument(FileUtils::PathToUtf8(stagedApp));
    xattrProc.Execute(30000);

    bool parentWritable = (access(appBundle.parent_path().c_str(), W_OK) == 0);
    pid_t pid = getpid();
    std::filesystem::path scriptPath = stagingDir / "apply_update.sh";
    std::string stagedEsc = EscapePosixSingleQuote(FileUtils::PathToUtf8(stagedApp));
    std::string targetEsc = EscapePosixSingleQuote(FileUtils::PathToUtf8(appBundle));
    std::string backupEsc = EscapePosixSingleQuote(FileUtils::PathToUtf8(appBundle) + ".old");
    std::string stagingEsc = EscapePosixSingleQuote(FileUtils::PathToUtf8(stagingDir));

    std::string swapCmd =
        "rm -rf '" + backupEsc + "' && "
        "mv '" + targetEsc + "' '" + backupEsc + "' && "
        "(mv '" + stagedEsc + "' '" + targetEsc + "' || (mv '" + backupEsc + "' '" + targetEsc + "' && exit 1)) && "
        "rm -rf '" + backupEsc + "' && "
        "/usr/bin/xattr -cr '" + targetEsc + "' || true";

    std::ostringstream sh;
    sh << "#!/bin/sh\n";
    sh << "PID=" << pid << "\n";
    sh << "i=0\n";
    sh << "while kill -0 $PID 2>/dev/null && [ $i -lt 150 ]; do\n";
    sh << "  sleep 0.2\n";
    sh << "  i=$((i+1))\n";
    sh << "done\n";
    if (parentWritable) {
        sh << swapCmd << "\n";
    } else {
        std::string appleScript = "do shell script \"" + EscapeAppleScriptString(swapCmd) + "\" with administrator privileges";
        sh << "/usr/bin/osascript -e '" << EscapePosixSingleQuote(appleScript) << "'\n";
    }
    sh << "/usr/bin/open -n '" << targetEsc << "'\n";
    sh << "rm -rf '" << stagingEsc << "'\n";

    std::string scriptErr;
    if (!WriteShellScript(scriptPath, sh.str(), scriptErr))
        return { false, false, scriptErr };
    if (!LaunchDetachedShellScript(scriptPath, scriptErr))
        return { false, false, scriptErr };

    return { true, true, "Update downloaded. Replacing Echolite.app and restarting..." };
#else
    pid_t pid = getpid();
    std::filesystem::path scriptPath = stagingDir / "apply_update.sh";
    std::string stagingEsc = EscapePosixSingleQuote(FileUtils::PathToUtf8(stagingDir));

    if (info.InstallType == EInstallType::LinuxAppImage) {
        EnvironmentVariable<std::string> appImageEnv = EnvironmentUtils::GetVariable("APPIMAGE");
        std::filesystem::path appImagePath = FileUtils::PathFromUtf8(appImageEnv.Value);
        if (appImagePath.empty())
            return { false, false, "Could not determine AppImage path from APPIMAGE environment variable." };

        if (access(appImagePath.parent_path().c_str(), W_OK) != 0) {
            return {
                false,
                false,
                "Folder is not writable (" + FileUtils::PathToUtf8(appImagePath.parent_path()) + ").\n\n"
                "The new AppImage was downloaded to:\n" + FileUtils::PathToUtf8(downloadPath) + "\n"
                "Please move it into place manually."
            };
        }

        std::error_code permEc;
        std::filesystem::permissions(
            downloadPath,
            std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec,
            std::filesystem::perm_options::add,
            permEc
        );

        std::string dlEsc = EscapePosixSingleQuote(FileUtils::PathToUtf8(downloadPath));
        std::string targetEsc = EscapePosixSingleQuote(FileUtils::PathToUtf8(appImagePath));
        std::string newEsc = EscapePosixSingleQuote(FileUtils::PathToUtf8(appImagePath) + ".new");

        std::ostringstream sh;
        sh << "#!/bin/sh\n";
        sh << "PID=" << pid << "\n";
        sh << "i=0\n";
        sh << "while kill -0 $PID 2>/dev/null && [ $i -lt 150 ]; do\n";
        sh << "  sleep 0.2\n";
        sh << "  i=$((i+1))\n";
        sh << "done\n";
        sh << "cp -f '" << dlEsc << "' '" << newEsc << "' && chmod +x '" << newEsc << "' && mv -f '" << newEsc << "' '" << targetEsc << "'\n";
        sh << "nohup '" << targetEsc << "' >/dev/null 2>&1 &\n";
        sh << "rm -rf '" << stagingEsc << "'\n";

        std::string scriptErr;
        if (!WriteShellScript(scriptPath, sh.str(), scriptErr))
            return { false, false, scriptErr };
        if (!LaunchDetachedShellScript(scriptPath, scriptErr))
            return { false, false, scriptErr };

        return { true, true, "Update downloaded. Replacing AppImage and restarting..." };
    }

    if (info.InstallType == EInstallType::LinuxTarball) {
        std::filesystem::path installRoot = exeDir;
        if (exeDir.filename() == "bin" && exeDir.parent_path().filename() == "usr")
            installRoot = exeDir.parent_path().parent_path();

        if (installRoot.empty() || access(installRoot.c_str(), W_OK) != 0) {
            return {
                false,
                false,
                "Install folder is not writable (" + FileUtils::PathToUtf8(installRoot) + ").\n\n"
                "The new release archive was downloaded to:\n" + FileUtils::PathToUtf8(downloadPath) + "\n"
                "Please extract it into place manually."
            };
        }

        reportStatus("Extracting update...");
        std::filesystem::path extractDir = stagingDir / "extracted";
        std::filesystem::create_directories(extractDir, ec);
        if (ec)
            return { false, false, "Could not create extraction folder: " + ec.message() };

        // Use system tar so ./ entries, Qt .so symlinks, and executable permissions are preserved identically
        ExternalProcess tarProc("/usr/bin/env");
        tarProc.AddArgument("tar");
        tarProc.AddArgument("-xzf");
        tarProc.AddArgument(FileUtils::PathToUtf8(downloadPath));
        tarProc.AddArgument("-C");
        tarProc.AddArgument(FileUtils::PathToUtf8(extractDir));
        ExternalProcessResult tarRes = tarProc.Execute(120000);
        if (!tarRes.Started || tarRes.ExitCode != 0) {
            return {
                false,
                false,
                "Failed to extract update archive " + FileUtils::PathToUtf8(downloadPath) +
                " (" + tarRes.GetStatusSummary() + ")" +
                (tarRes.Output.empty() ? "" : ":\n" + tarRes.Output)
            };
        }

        std::filesystem::path relExe = std::filesystem::relative(exePath, installRoot, ec);
        if (ec || relExe.empty() || !std::filesystem::exists(extractDir / relExe, ec)) {
            return {
                false,
                false,
                "Extracted archive is missing expected executable at " + FileUtils::PathToUtf8(extractDir / relExe)
            };
        }

        std::string extractEsc = EscapePosixSingleQuote(FileUtils::PathToUtf8(extractDir));
        std::string rootEsc = EscapePosixSingleQuote(FileUtils::PathToUtf8(installRoot));
        std::string exeEsc = EscapePosixSingleQuote(FileUtils::PathToUtf8(exePath));

        std::ostringstream sh;
        sh << "#!/bin/sh\n";
        sh << "PID=" << pid << "\n";
        sh << "i=0\n";
        sh << "while kill -0 $PID 2>/dev/null && [ $i -lt 150 ]; do\n";
        sh << "  sleep 0.2\n";
        sh << "  i=$((i+1))\n";
        sh << "done\n";
        sh << "cp -a '" << extractEsc << "/.' '" << rootEsc << "/'\n";
        sh << "nohup '" << exeEsc << "' >/dev/null 2>&1 &\n";
        sh << "rm -rf '" << stagingEsc << "'\n";

        std::string scriptErr;
        if (!WriteShellScript(scriptPath, sh.str(), scriptErr))
            return { false, false, scriptErr };
        if (!LaunchDetachedShellScript(scriptPath, scriptErr))
            return { false, false, scriptErr };

        return { true, true, "Update downloaded. Applying update and restarting..." };
    }
#endif

    return {
        false,
        false,
        "Automatic update installation is not supported for " + info.InstallTypeLabel +
        ".\nDownloaded file: " + FileUtils::PathToUtf8(downloadPath)
    };
}