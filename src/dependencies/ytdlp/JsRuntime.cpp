#include "JsRuntime.h"

std::string JsRuntime::DownloadExecutableImpl(std::filesystem::path path)
{
    // Get the download details
    std::string url = "https://bellard.org/quickjs/binary_releases/";
    std::string archiveName = "quickjs";
    std::string pathInArchive = "qjs";
    std::string latestVersion = GetLatestVersion();

    if (latestVersion.empty()) {
        return "Could not retrieve the latest version";
    }

#if defined(__APPLE__) || defined(IS_ARM_CPU)
    archiveName += "-cosmo-";
#elif _WIN32
    archiveName += "-win-x86_64-";
    pathInArchive += ".exe";
#else
    archiveName += "-linux-x86_64-";
#endif
    archiveName += latestVersion + ".zip";
    url += archiveName;

    // Download
    std::filesystem::path archivePath = Paths::GetTempDir() / archiveName;

    NetworkRequest request;
    request.Url = url;
    NetworkResponse response = request.DownloadToFile(archivePath);

    std::error_code ec;
    if (response.CurlCode != CURLE_OK || !std::filesystem::exists(archivePath, ec)) {
        std::string errSummary = response.GetErrorSummary();
        Logger::Warning("Failed to download QuickJS from " + url + ": " + errSummary);
        return "Failed to download QuickJS: " + errSummary;
    }

    if (!ArchiveHandler::ExtractFile(archivePath, pathInArchive, path)) {
        Logger::Warning("Failed to download QuickJS: Failed to extract " + pathInArchive + " from " + FileUtils::PathToUtf8(archivePath));

        std::filesystem::remove(archivePath, ec);

        return "Failed to extract " + pathInArchive + " from the QuickJS archive";
    }

#if defined(_WIN32) && !defined(IS_ARM_CPU)
    std::filesystem::path dllPath = path.parent_path() / REQUIRED_DLL_NAME;
    if (!ArchiveHandler::ExtractFile(archivePath, REQUIRED_DLL_NAME, dllPath)) {
        Logger::Warning("Failed to download QuickJS: Failed to extract " + std::string(REQUIRED_DLL_NAME));

        std::filesystem::remove(archivePath, ec);

        return "Failed to extract required dll (" + std::string(REQUIRED_DLL_NAME) + ") from the QuickJS archive";
    }
#endif

    std::filesystem::remove(archivePath, ec);
    ec.clear();
    if (!std::filesystem::exists(path, ec)) {
        return "QuickJS executable was missing after extraction at " + FileUtils::PathToUtf8(path) + (ec ? " (" + ec.message() + ")" : "");
    }

#ifndef _WIN32
    std::error_code permEc;
    std::filesystem::permissions(
        path,
        std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec,
        std::filesystem::perm_options::add,
        permEc
    );
#endif

    return "";
}

std::string JsRuntime::UpdateExecutableImpl()
{
    std::filesystem::path path = GetPath();
    if (path.empty()) {
        Logger::Warning("Failed to update QuickJS: Could not get the executable path");
        return "Could not get the executable path";
    }

    std::filesystem::path tempPath = Paths::GetTempDir() / "qjs-temp";
    std::string downloadError = DownloadExecutableImpl(tempPath);
    if (!downloadError.empty()) {
        Logger::Warning("Failed to update QuickJs: Download error (" + downloadError + ")");
        return "Failed to download: " + downloadError;
    }

    // Replace the current executable with the updated one
    std::filesystem::path targetPath = Paths::GetDependencyPath(GetExecutableName());
    std::error_code ec;
    if (std::filesystem::exists(targetPath, ec)) {
        std::filesystem::remove(targetPath, ec);
        if (ec) {
            Logger::Warning("Failed to update QuickJS: Could not remove (" + FileUtils::PathToUtf8(targetPath) + "): " + ec.message());
            std::error_code cleanupEc;
            std::filesystem::remove(tempPath, cleanupEc);
            return "Could not replace existing QuickJS (" + ec.message() + "). Check folder permissions or run with elevated privileges.";
        }
    }

    bool fileMoved = FileUtils::MoveFile(tempPath, targetPath);
    if (!fileMoved) {
        Logger::Warning("Failed to update QuickJS: Could not move from (" + FileUtils::PathToUtf8(tempPath) + ") to (" + FileUtils::PathToUtf8(targetPath) + ")");
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return "Failed to move the executable to the target path. Check folder permissions or run with elevated privileges.";
    }

#if defined(_WIN32) && !defined(IS_ARM_CPU)
    // Replace the dll
    std::filesystem::path dllTempPath = tempPath.parent_path() / REQUIRED_DLL_NAME;
    std::filesystem::path dllTargetPath = targetPath.parent_path() / REQUIRED_DLL_NAME;
    ec.clear();
    if (std::filesystem::exists(dllTargetPath, ec)) {
        std::filesystem::remove(dllTargetPath, ec);
        if (ec) {
            Logger::Warning("Failed to update QuickJS: Could not remove dll (" + FileUtils::PathToUtf8(dllTargetPath) + "): " + ec.message());
            std::error_code cleanupEc;
            std::filesystem::remove(dllTempPath, cleanupEc);
            return "Could not replace existing QuickJS dll (" + ec.message() + "). Check folder permissions or run with elevated privileges.";
        }
    }

    bool dllMoved = FileUtils::MoveFile(dllTempPath, dllTargetPath);
    if (!dllMoved) {
        Logger::Warning("Failed to update QuickJS: Could not move dll from (" + FileUtils::PathToUtf8(dllTempPath) + ") to (" + FileUtils::PathToUtf8(dllTargetPath) + ")");
        std::error_code cleanupEc;
        std::filesystem::remove(dllTempPath, cleanupEc);
        return "Failed to move the dll to the target path. Check folder permissions or run with elevated privileges.";
    }
#endif

    return "";
}

std::string JsRuntime::GetVersionImpl()
{
    std::filesystem::path path = GetPath();
    if (path.empty())
        return "";

    ExternalProcess process(path);
    process.AddArgument("-h");

    std::string output = process.Execute().Output;

    std::smatch matches;
    if (!std::regex_search(output, matches, std::regex(R"(version\s(\d+-\d+-\d+)\s)")))
        return "";

    return matches[1];
}

std::string JsRuntime::GetLatestVersionImpl()
{
    NetworkRequest request;
	request.Url = "https://bellard.org/quickjs/binary_releases/LATEST.json";
    NetworkResponse response = request.Get();

    if (response.CurlCode != CURLE_OK) {
        Logger::Warning("Failed to get the latest version for QuickJs: " + std::string(curl_easy_strerror(response.CurlCode)));
        return "";
    }

    try {
        nlohmann::json json = nlohmann::json::parse(response.Body);
        if (json.empty() || !json.contains("version") || !json["version"].is_string()) {
            Logger::Warning("Failed to get the latest version for QuickJs: Json failed to parse (" + response.Body + ")");
            return "";
        }

        return json["version"];
    } catch (const std::exception& e) {
        Logger::Warning("Failed to parse latest QuickJs version: " + std::string(e.what()));
        return "";
    }
}

std::string JsRuntime::GetFileNameImpl()
{
    return "qjs";
}

std::vector<GitHubRelease> JsRuntime::GetReleasesImpl(const int& resultsPerPage, const int& page)
{
    NetworkRequest request;
    request.Url = "https://bellard.org/quickjs/Changelog";
    NetworkResponse response = request.Get();
    if (response.CurlCode != CURLE_OK) {
        Logger::Warning("Failed to get QuickJs release notes: " + std::string(curl_easy_strerror(response.CurlCode)));
        return {};
    }

    std::regex regex(R"((\S+?):\n\n([\S\s]+?)\n(?=\n\d|(?![\S\s])))");
    std::vector<GitHubRelease> releases;

    for (std::sregex_iterator i = std::sregex_iterator(response.Body.begin(), response.Body.end(), regex); i != std::sregex_iterator(); i++) {
        std::smatch matches = *i;
        
        GitHubRelease release;
        release.Name = matches[1];
        release.Body = matches[2];

        releases.push_back(release);
    }

    return releases;
}
