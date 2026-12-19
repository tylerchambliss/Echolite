#include "Ytdlp.h"

#include <cstring>
#include <fstream>

namespace
{
    std::string StripAnsi(const std::string& input)
    {
        std::string cleaned = std::regex_replace(input, std::regex(R"(\x1B\[[0-9;]*[A-Za-z])"), "");
        while (!cleaned.empty() && (cleaned.back() == '\r' || cleaned.back() == '\n' || cleaned.back() == ' '))
            cleaned.pop_back();
        size_t start = 0;
        while (start < cleaned.size() && (cleaned[start] == ' ' || cleaned[start] == '\t'))
            start++;
        return start > 0 ? cleaned.substr(start) : cleaned;
    }

    std::string FormatSignalHint(int sig)
    {
        std::string name;
        switch (sig) {
            case 6: name = "SIGABRT"; break;
            case 9: name = "SIGKILL"; break;
            case 11: name = "SIGSEGV"; break;
            case 15: name = "SIGTERM"; break;
            default: name = "signal " + std::to_string(sig); break;
        }
        std::string msg = "killed by " + name + " (" + std::to_string(sig) + ")";
#ifdef __APPLE__
        if (sig == 9) {
            msg += " — macOS may have blocked execution (Gatekeeper/quarantine/code signing). Try running: xattr -cr /Applications/Echolite.app";
        }
#endif
        return msg;
    }

#ifndef _WIN32
    std::string EscapePosixSingleQuote(const std::string& value)
    {
        return StringUtils::ReplaceAll(value, "'", "'\\''");
    }

    // macOS (and some Linux kernels without binfmt_misc) cannot execve() Cosmopolitan APE binaries directly.
    // yt-dlp invokes --js-runtimes via Python's subprocess, which does not fall back to /bin/sh on ENOEXEC.
    // Detect APE magic headers and wrap execution in a tiny /bin/sh shim script.
    std::filesystem::path ResolveJsRuntimeForYtdlp(const std::filesystem::path& quickJsPath)
    {
        std::ifstream file(quickJsPath, std::ios::binary);
        if (!file.is_open())
            return quickJsPath;

        char magic[6] = { 0 };
        file.read(magic, sizeof(magic));
        std::streamsize bytesRead = file.gcount();
        file.close();

        bool isApeBinary = (bytesRead == 6) &&
                           (std::memcmp(magic, "MZqFpD", 6) == 0 || std::memcmp(magic, "jartsr", 6) == 0);
        if (!isApeBinary)
            return quickJsPath;

        std::error_code ec;
        std::filesystem::path dataDir = Paths::GetDataDir();
        if (dataDir.empty())
            return quickJsPath;

        std::filesystem::create_directories(dataDir, ec);
        std::filesystem::path wrapperPath = dataDir / "qjs-wrapper.sh";
        std::string scriptContent =
            "#!/bin/sh\n"
            "exec /bin/sh '" + EscapePosixSingleQuote(FileUtils::PathToUtf8(quickJsPath)) + "' \"$@\"\n";

        bool needsWrite = true;
        ec.clear();
        if (std::filesystem::exists(wrapperPath, ec)) {
            std::ifstream existing(wrapperPath, std::ios::binary);
            if (existing.is_open()) {
                std::string existingContent((std::istreambuf_iterator<char>(existing)), std::istreambuf_iterator<char>());
                if (existingContent == scriptContent)
                    needsWrite = false;
            }
        }

        if (needsWrite) {
            std::ofstream wrapper(wrapperPath, std::ios::binary | std::ios::trunc);
            if (!wrapper.is_open()) {
                Logger::Warning("Failed to create QuickJS wrapper script at " + FileUtils::PathToUtf8(wrapperPath));
                return quickJsPath;
            }
            wrapper << scriptContent;
            wrapper.flush();
            if (!wrapper.good()) {
                Logger::Warning("Failed to write QuickJS wrapper script at " + FileUtils::PathToUtf8(wrapperPath));
                return quickJsPath;
            }
            wrapper.close();
        }

        std::error_code permEc;
        std::filesystem::permissions(
            wrapperPath,
            std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec,
            std::filesystem::perm_options::add,
            permEc
        );

        return wrapperPath;
    }
#endif
}

std::string Ytdlp::DownloadExecutableImpl(std::filesystem::path path)
{
    // Get the download details
    std::string url = "https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp";

#ifdef _WIN32
    #ifdef IS_ARM_CPU
        url += "_arm64.exe";
    #else
        url += ".exe";
    #endif
#elif __APPLE__
    url += "_macos";
#else
    #ifdef IS_ARM_CPU
        url += "_aarch64_linux";
    #else
        url += "_linux";
    #endif
#endif

    NetworkRequest request;
    request.Url = url;
    NetworkResponse response = request.DownloadToFile(path);

    std::error_code existsEc;
    if (response.CurlCode != CURLE_OK || !std::filesystem::exists(path, existsEc)) {
        std::string errSummary = response.GetErrorSummary();
        Logger::Warning("Failed to download yt-dlp from " + url + ": " + errSummary);
        return "Failed to download yt-dlp: " + errSummary;
    }

#ifndef _WIN32
    // Make it executable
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

std::string Ytdlp::UpdateExecutableImpl()
{
    std::filesystem::path path = GetPath();
    if (path.empty()) {
        Logger::Warning("Failed to update yt-dlp: Could not get the executable path");
        return "Could not get the executable path";
    }

    // If running from a read-only bundled binary (e.g. macOS .app or Linux AppImage),
    // download the updated copy into the writable user dependency directory instead of running -U in place.
    std::filesystem::path writablePath = Paths::GetDependencyPath(GetExecutableName());
    std::error_code ec;
    if (path != writablePath && !std::filesystem::exists(writablePath, ec)) {
        if (!writablePath.parent_path().empty())
            std::filesystem::create_directories(writablePath.parent_path(), ec);
        return DownloadExecutableImpl(writablePath);
    }

    ExternalProcess process(path);
    process.AddArgument("-U");

    ExternalProcessResult res = process.Execute();
    std::string output = StripAnsi(res.Output);
    if (!res.Started) {
        std::string msg = "Failed to launch yt-dlp updater (" + FileUtils::PathToUtf8(path) + "): " + res.LaunchError;
        Logger::Warning(msg);
        return msg;
    }
    if (res.TermSignal != 0) {
        std::string msg = "yt-dlp update " + FormatSignalHint(res.TermSignal);
        Logger::Warning(msg);
        return msg;
    }
    if (res.ExitCode != 0 || StringUtils::Contains(output, "ERROR:")) {
        std::string msg = "Failed to update yt-dlp (" + res.GetStatusSummary() + ")" + (output.empty() ? "" : ": " + output);
        Logger::Warning(msg);
        return msg;
    }

    return "";
}

std::string Ytdlp::GetVersionImpl()
{
    std::filesystem::path path = GetPath();
    if (path.empty())
        return "";

    ExternalProcess process(path);
    process.AddArgument("--version");

    std::string output = process.Execute().Output;
    output = StringUtils::RemoveChar(output, ' ');
    output = StringUtils::RemoveChar(output, '\n');

    return output;
}

std::string Ytdlp::GetLatestVersionImpl()
{
    return GitHubAPI::GetLatestTag("yt-dlp", "yt-dlp");
}

std::string Ytdlp::GetFileNameImpl()
{
    return "yt-dlp";
}

std::vector<GitHubRelease> Ytdlp::GetReleasesImpl(const int& resultsPerPage, const int& page)
{
    return GitHubAPI::GetReleases("yt-dlp", "yt-dlp", resultsPerPage, page);
}

// Assumes the path has no extension
YtdlpResult Ytdlp::Download(const std::string& url, const std::filesystem::path& pathNoExtension, const std::vector<std::string>& extraArgs, std::function<void(float)> progressCallback)
{
    YtdlpResult result;

    std::filesystem::path ytdlpPath = GetPath();
    std::filesystem::path ffmpegPath = Ffmpeg::GetPath();
    std::filesystem::path quickJsPath = JsRuntime::GetPath();
    if (ytdlpPath.empty() || ffmpegPath.empty() || quickJsPath.empty()) {
        std::ostringstream errorSs;
        errorSs << "yt-dlp and/or its dependencies are not installed: ";
        errorSs << "yt-dlp (" << (ytdlpPath.empty() ? "NOT INSTALLED" : "INSTALLED") << ") ";
        errorSs << "ffmpeg (" << (ffmpegPath.empty() ? "NOT INSTALLED" : "INSTALLED") << ") ";
        errorSs << "quickjs (" << (quickJsPath.empty() ? "NOT INSTALLED" : "INSTALLED") << ") ";
        Logger::Warning(errorSs.str());

        YtdlpError error;
        error.Details = "yt-dlp is not installed";
        error.Error = EYtdlpError::NotInstalled;
        result.Error = error;

        return result;
    }

    if (url.empty()) {
        Logger::Warning("Cannot download, no url was passed");
        YtdlpError error;
        error.Details = "Cannot download: empty URL";
        error.Error = EYtdlpError::Unknown;
        result.Error = error;
        return result;
    }

    // Remove leftover download if it exists
    std::filesystem::path pathM4a = pathNoExtension;
    std::filesystem::path pathWebm = pathNoExtension;
    pathM4a += ".m4a";
    pathWebm += ".webm";

    std::error_code rmEc;
    if (std::filesystem::exists(pathM4a, rmEc))
        std::filesystem::remove(pathM4a, rmEc);
    rmEc.clear();
    if (std::filesystem::exists(pathWebm, rmEc))
        std::filesystem::remove(pathWebm, rmEc);

    // Setup new line callback, get details from the download
    unsigned int bitrate = 0;
    unsigned int durationSeconds = 0;
    std::string extension = "";
    std::filesystem::path downloadedPath = pathNoExtension;

    std::vector<std::string> errorLines;
    std::vector<std::string> warningLines;
    std::vector<std::string> recentLines;

    std::function<void(std::string)> newLineCallback = [&](std::string line) {
        std::string cleanedLine = StripAnsi(line);
        if (!cleanedLine.empty()) {
            recentLines.push_back(cleanedLine);
            if (recentLines.size() > 15)
                recentLines.erase(recentLines.begin());
        }

        // Get the download progress
        if (progressCallback != nullptr &&
            StringUtils::Contains(line, "[download]") &&
            !StringUtils::Contains(line, FileUtils::PathToUtf8(pathNoExtension.filename()))
            ) {

            std::smatch matches;
            if (!std::regex_search(line, matches, std::regex(R"(\]\s*([\d.]+)%)")))
                return;

            float progressPercent = std::atof(matches[1].str().c_str()) / 100;
            progressCallback(progressPercent);
            
            return;
        }

        // Get the details
        if (StringUtils::Contains(line, "DETAILS: ") && !StringUtils::Contains(line, "debug")) {
            std::smatch matches;

            // Bitrate
            if (std::regex_search(line, matches, std::regex(R"(\[bitrate\](\d+))"))) {
                bitrate = std::stoi(matches[1]);
            }

            // Duration
            if (std::regex_search(line, matches, std::regex(R"(\[duration\](.*?)\[)"))) {
                std::string durationString = matches[1];
                durationSeconds = StringUtils::TimeToSeconds(durationString);
            }

            // Extension
            if (std::regex_search(line, matches, std::regex(R"(\[extension\](\w+))"))) {
                extension = matches[1];
                downloadedPath = pathNoExtension;
                downloadedPath += "." + extension;
            }
        }

        // Capture errors and warnings (yt-dlp can emit multiple lines)
        if (StringUtils::Contains(cleanedLine, "ERROR:"))
            errorLines.push_back(cleanedLine);
        else if (StringUtils::Contains(cleanedLine, "WARNING:"))
            warningLines.push_back(cleanedLine);
    };

    // Download
    ExternalProcess process(ytdlpPath);
    process.AddArgument("--ffmpeg-location", ffmpegPath.string());
#if _WIN32
    // Dont check for other runtimes on windows
    process.AddArgument("--no-js-runtimes");
    process.AddArgument("--js-runtimes", "quickjs:" + FileUtils::PathToUtf8(quickJsPath));
#else
    std::filesystem::path effectiveQuickJsPath = ResolveJsRuntimeForYtdlp(quickJsPath);
    process.AddArgument("--js-runtimes", "quickjs:" + FileUtils::PathToUtf8(effectiveQuickJsPath));
#endif
    process.AddArgument("--print", "DETAILS: [bitrate]%(abr)s[duration]%(duration_string)s[extension]%(ext)s");
    process.AddArgument("-v");
    process.AddArgument("--no-part");
    process.AddArgument("--no-playlist");
    process.AddArgument("--concurrent-fragments", "4");
    process.AddArgument("--progress");
    process.AddArgument("--no-simulate");
    process.AddArgument("-f", "ba");
    process.AddArgument("--audio-quality", "0");

    if (!MathUtils::DoublesEqual(0, Config::DownloadSpeedLimit))
        process.AddArgument("--limit-rate", std::to_string(Config::DownloadSpeedLimit) + "M");

    switch (Config::IPVersion) {
        case EIPVersion::IPv4:
            process.AddArgument("--force-ipv4");
            break;
        case EIPVersion::IPv6:
            process.AddArgument("--force-ipv6");
            break;
    }

    for (std::string arg : extraArgs) {
        process.AddArgument(arg);
    }

    process.AddArgument("-o", FileUtils::PathToUtf8(pathNoExtension) + ".%(ext)s");
    process.AddArgument(url);

    ExternalProcessResult outputResult = process.Execute(Config::DownloadTimeoutMs, newLineCallback);
    std::string output = outputResult.Output;
    std::string errorString = errorLines.empty() ? "" : errorLines.back();

    if (outputResult.Cancelled) {
        YtdlpError error;
        error.Details = "Download cancelled";
        error.Error = EYtdlpError::Unknown;
        result.Error = error;
        return result;
    }

    if (outputResult.TimedOut) {
        std::string timeoutDetails = "Download timed out after " + std::to_string(Config::DownloadTimeoutMs / 1000) + "s";
        if (!recentLines.empty())
            timeoutDetails += " (last output: " + recentLines.back() + ")";
        Logger::Warning("yt-dlp timed out: " + timeoutDetails + "\nOutput: " + output);
        YtdlpError error;
        error.Details = timeoutDetails;
        error.Error = EYtdlpError::TimedOut;
        result.Error = error;
        return result;
    }

    if (!outputResult.Started) {
        std::string launchMsg = "Failed to start yt-dlp (" + FileUtils::PathToUtf8(ytdlpPath) + "): " + outputResult.LaunchError;
        Logger::Warning(launchMsg);
        YtdlpError error;
        error.Details = launchMsg;
        error.Error = EYtdlpError::Unknown;
        result.Error = error;
        return result;
    }

    YtdlpError error = GetError(errorString, process.GetArgs());
    if (error.Error != EYtdlpError::None && error.Error != EYtdlpError::LowQuality) {
        // Temporary workaround until (https://github.com/yt-dlp/yt-dlp/issues/17989) is fixed
        // Retries the download 2 more times
        if (error.Error == EYtdlpError::Forbidden) {
            for (int i = 0; i < 2; i++) {
                Logger::Warning("yt-dlp got error 403, retrying... (Attempt " + std::to_string(i + 1) + ")");
                YtdlpResult retryResult = Download(url, pathNoExtension, extraArgs, progressCallback);
                if (retryResult.Error.Error != EYtdlpError::Forbidden)
                    return retryResult;
            }
        }

        Logger::Warning("yt-dlp Error (" + outputResult.GetStatusSummary() + ", binary: " + FileUtils::PathToUtf8(ytdlpPath) + "): " + error.Details + "\nOutput: " + output);
        result.Error = error;
        return result;
    }

    // Fallback: if --print missed [extension], check whether yt-dlp actually wrote the file
    std::error_code existsEc;
    if (!std::filesystem::exists(downloadedPath, existsEc) || !std::filesystem::is_regular_file(downloadedPath, existsEc)) {
        std::filesystem::path fallbackPath = FileUtils::FindPathWithAnyExtension(pathNoExtension.parent_path(), pathNoExtension.filename());
        existsEc.clear();
        if (!fallbackPath.empty() && std::filesystem::exists(fallbackPath, existsEc) && std::filesystem::is_regular_file(fallbackPath, existsEc)) {
            downloadedPath = fallbackPath;
        }
    }

    // Check if the file exists
    existsEc.clear();
    if (!std::filesystem::exists(downloadedPath, existsEc) || !std::filesystem::is_regular_file(downloadedPath, existsEc)) {
        std::string details;
        if (outputResult.TermSignal != 0) {
            details = "yt-dlp " + FormatSignalHint(outputResult.TermSignal);
        } else if (!errorLines.empty()) {
            details = "yt-dlp failed (" + outputResult.GetStatusSummary() + "): " + errorLines.back();
        } else if (!warningLines.empty()) {
            details = "yt-dlp produced no file (" + outputResult.GetStatusSummary() + "): " + warningLines.back();
        } else if (!recentLines.empty()) {
            details = "yt-dlp produced no file (" + outputResult.GetStatusSummary() + "): " + recentLines.back();
        } else {
            details = "yt-dlp exited with no output (" + outputResult.GetStatusSummary() + ", binary: " + FileUtils::PathToUtf8(ytdlpPath) + ")";
        }

        Logger::Warning("yt-dlp missing output file.\n  Reason: " + details +
            "\n  Binary: " + FileUtils::PathToUtf8(ytdlpPath) +
            "\n  Expected path: " + FileUtils::PathToUtf8(downloadedPath) +
            "\n  Status: " + outputResult.GetStatusSummary() +
            "\n  Output:\n" + output);

        error.Details = details;
        error.Error = EYtdlpError::Unknown;

        result.Error = error;
        return result;
    }

    result.Path = downloadedPath;
    return result;
}

YtdlpError Ytdlp::GetError(const std::string& errorString, const std::vector<std::string>& args)
{
    YtdlpError error;

    std::string cleaned = StripAnsi(errorString);
    if (cleaned.empty())
        return error;

    error.Parsed = cleaned;
    std::string errorLower = StringUtils::ToLower(cleaned);
    bool hasCookies = VectorUtils::Contains(args, std::string("--cookies"));

    if (StringUtils::Contains(errorLower, "invalid po_token configuration")) {
        error.Details = "PO Token is invalid";
        error.Error = EYtdlpError::InvalidPoToken;
        return error;
    }

    // Check for error 403, means cookies have expired if set, otherwise forbidden
    if (StringUtils::Contains(errorLower, "http error 403: forbidden")) {
        if (hasCookies) {
            error.Details = "Your cookies have expired. Please reset them and the PO Token";
            error.Error = EYtdlpError::CookiesExpired;
            return error;
        }

        // This shouldnt happen but return just incase
        error.Details = "HTTP Error 403: Forbidden. Please try downloading again or setting cookies";
        error.Error = EYtdlpError::Forbidden;
        return error;
    }

    if (StringUtils::Contains(errorLower, "http error 429") || StringUtils::Contains(errorLower, "too many requests")) {
        error.Details = "Rate limited by YouTube (HTTP 429: Too Many Requests). Try waiting a bit or using a different network/VPN.";
        error.Error = EYtdlpError::Unknown;
        return error;
    }

    if (StringUtils::Contains(errorLower, "sign in to confirm you're not a bot") ||
        StringUtils::Contains(errorLower, "sign in to confirm you\xe2\x80\x99re not a bot")) {
        error.Details = "IP was flagged by YouTube (bot check). Try adding cookies or enabling/disabling a VPN.";
        error.Error = EYtdlpError::IpFlagged;
        return error;
    }

    // If video is drm protected, cannot be downloaded
    if (StringUtils::Contains(errorLower, "drm protected") && !StringUtils::Contains(errorLower, "tv client https formats have been skipped as they are drm protected")) {
        error.Details = "Video is DRM protected";
        error.Error = EYtdlpError::DrmProtected;
        return error;
    }

    if (StringUtils::Contains(errorLower, "ssl") && (StringUtils::Contains(errorLower, "certificate") || StringUtils::Contains(errorLower, "verify failed"))) {
        error.Details = "SSL/TLS certificate verification failed: " + cleaned;
        error.Error = EYtdlpError::Unknown;
        return error;
    }

    if (StringUtils::Contains(errorLower, "permission denied") || StringUtils::Contains(errorLower, "operation not permitted")) {
        std::string msg = "Permission denied while downloading: " + cleaned;
#ifdef __APPLE__
        msg += " (check macOS System Settings > Privacy & Security > Files & Folders)";
#endif
        error.Details = msg;
        error.Error = EYtdlpError::Unknown;
        return error;
    }

    if (StringUtils::Contains(errorLower, "private video")) {
        error.Details = "Video is private and cannot be downloaded";
        error.Error = EYtdlpError::Unavailable;
        return error;
    }

    if (StringUtils::Contains(errorLower, "members-only") || StringUtils::Contains(errorLower, "join this channel")) {
        error.Details = "Video is members-only and cannot be downloaded without membership cookies";
        error.Error = EYtdlpError::Unavailable;
        return error;
    }

    if (StringUtils::Contains(errorLower, "not made this video available in your country") ||
        StringUtils::Contains(errorLower, "blocked it in your country")) {
        error.Details = "Video is geo-restricted / unavailable in your country";
        error.Error = EYtdlpError::Unavailable;
        return error;
    }

    // If the video does not have a downloadable format
    if (StringUtils::Contains(errorLower, "requested format is not available")) {
        error.Details = "Video does not have a downloadable audio format (" + cleaned + ")";
        error.Error = EYtdlpError::NoFile;
        return error;
    }

    // Video Unavailable (include full yt-dlp reason)
    if (StringUtils::Contains(errorLower, "video unavailable")) {
        std::string errorOutput = "Video is unavailable (" + cleaned + ")";
        if (hasCookies) errorOutput += " - try resetting/removing cookies";

        error.Details = errorOutput;
        error.Error = EYtdlpError::Unavailable;
        return error;
    }

    // Network / DNS errors
    if (StringUtils::Contains(errorLower, "name or service not known") ||
        StringUtils::Contains(errorLower, "temporary failure in name resolution") ||
        StringUtils::Contains(errorLower, "connection reset") ||
        StringUtils::Contains(errorLower, "unable to download webpage") ||
        StringUtils::Contains(errorLower, "timed out")) {
        error.Details = "Network error in yt-dlp: " + cleaned;
        error.Error = EYtdlpError::Unknown;
        return error;
    }

    // Never swallow an unrecognized yt-dlp ERROR line - always surface it!
    error.Details = "yt-dlp: " + cleaned;
    error.Error = EYtdlpError::Unknown;
    return error;
}