#include "Ffmpeg.h"

std::string Ffmpeg::DownloadExecutableImpl(std::filesystem::path path)
{
    // Get the download details
    std::string url = "";
    std::string archiveName = "";
    std::string pathInArchive = "";

#ifdef _WIN32
    url = "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/";
    archiveName = "ffmpeg-master-latest-win";
    
    #ifdef IS_ARM_CPU
        archiveName += "arm64-lgpl";
    #else
        archiveName += "64-lgpl";
    #endif

    url += archiveName + ".zip";
    pathInArchive = archiveName + "/bin/ffmpeg.exe";
#elif __APPLE__
    #if defined(IS_ARM_CPU) || defined(__aarch64__) || defined(__arm64__)
        // Native Apple Silicon static FFmpeg build (avoids requiring Rosetta 2)
        url = "https://github.com/Tyrrrz/FFmpegBin/releases/latest/download/ffmpeg-osx-arm64.zip";
        archiveName = "ffmpeg-osx-arm64.zip";
        pathInArchive = "ffmpeg";
    #else
        // Get download url from details json (Intel x86_64)
        NetworkRequest appleDetailsRequest;
        appleDetailsRequest.Url = "https://evermeet.cx/ffmpeg/info/ffmpeg/release";
        NetworkResponse appleDetailsResponse = appleDetailsRequest.Get();

        try {
            nlohmann::json appleResponseJson = nlohmann::json::parse(appleDetailsResponse.Body);
            url = appleResponseJson["download"]["zip"]["url"];
        } catch (const std::exception& e) {
            Logger::Warning("Failed to parse FFmpeg release info: " + std::string(e.what()));
            return "Failed to parse FFmpeg release information";
        }
        archiveName = "ffmpeg.zip";
        pathInArchive = "ffmpeg";
    #endif
#else
    url = "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/";
    archiveName = "ffmpeg-master-latest-linux";

    #ifdef IS_ARM_CPU
        archiveName += "arm64-lgpl";
    #else
        archiveName += "64-lgpl";
    #endif

    url += archiveName + ".tar.xz";
    pathInArchive = archiveName + "/bin/ffmpeg";
#endif

    // Download
    std::filesystem::path archivePath = Paths::GetTempDir() / archiveName;

    NetworkRequest request;
    request.Url = url;
    NetworkResponse response = request.DownloadToFile(archivePath);

    std::error_code ec;
    if (response.CurlCode != CURLE_OK || !std::filesystem::exists(archivePath, ec)) {
        std::string errSummary = response.GetErrorSummary();
        Logger::Warning("Failed to download FFmpeg from " + url + ": " + errSummary);
        return "Failed to download FFmpeg: " + errSummary;
    }

    if (!ArchiveHandler::ExtractFile(archivePath, pathInArchive, path)) {
        Logger::Warning("Failed to download FFmpeg: Failed to extract " + pathInArchive + " from " + FileUtils::PathToUtf8(archivePath));
        
        std::filesystem::remove(archivePath, ec);
        
        return "Failed to extract " + pathInArchive + " from the FFmpeg archive";
    }

    std::filesystem::remove(archivePath, ec);
    ec.clear();
    if (!std::filesystem::exists(path, ec)) {
        return "FFmpeg executable was missing after extraction at " + FileUtils::PathToUtf8(path) + (ec ? " (" + ec.message() + ")" : "");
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

std::string Ffmpeg::UpdateExecutableImpl()
{
    std::filesystem::path path = GetPath();
    if (path.empty()) {
        Logger::Warning("Failed to update FFmpeg: Could not get the executable path");
        return "Could not get the executable path";
    }

    std::filesystem::path tempPath = Paths::GetTempDir() / "ffmpeg-temp";
    std::string downloadError = DownloadExecutableImpl(tempPath);
    if (!downloadError.empty()) {
        Logger::Warning("Failed to update FFmpeg: Download error (" + downloadError + ")");
        return "Failed to download: " + downloadError;
    }

    // Replace the current executable with the updated one
    std::filesystem::path targetPath = Paths::GetDependencyPath(GetExecutableName());
    std::error_code ec;
    if (std::filesystem::exists(targetPath, ec)) {
        std::filesystem::remove(targetPath, ec);
        if (ec) {
            Logger::Warning("Failed to update FFmpeg: Could not remove (" + FileUtils::PathToUtf8(targetPath) + "): " + ec.message());
            std::error_code cleanupEc;
            std::filesystem::remove(tempPath, cleanupEc);
            return "Could not replace existing FFmpeg (" + ec.message() + "). Check folder permissions or run with elevated privileges.";
        }
    }

    bool fileMoved = FileUtils::MoveFile(tempPath, targetPath);
    if (!fileMoved) {
        Logger::Warning("Failed to update FFmpeg: Could not move from (" + FileUtils::PathToUtf8(tempPath) + ") to (" + FileUtils::PathToUtf8(targetPath) + ")");
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return "Failed to move to the target path. Check folder permissions or run with elevated privileges.";
    }

    return "";
}

std::string Ffmpeg::GetVersionImpl()
{
    std::filesystem::path path = GetPath();
    if (path.empty())
        return "";

    ExternalProcess process(path);
    process.AddArgument("-version");

    std::string output = process.Execute().Output;

    if (!IsManaged()) {
        // Dont check for specific version string if installed on the system
        std::smatch matches;
        if (!std::regex_search(output, matches, std::regex(R"(version\s(.*?\d)\s)")))
            return "";

        return matches[1];
    }

#ifdef __APPLE__
    std::smatch matches;
    if (!std::regex_search(output, matches, std::regex(R"(version\s(\d+\.\d+(?:\.\d+)?))")))
        return "";

    return matches[1];
#else
    std::smatch matches;
    if (!std::regex_search(output, matches, std::regex(R"(--extra-version=(.+)\s)")))
        return "";

    // Reformat version from yyyymmdd > yyyy-mm-dd
    std::string versionOutput = matches[1];
    if (versionOutput.size() < 8)
        return versionOutput;
    return versionOutput.substr(0, 4) + "-" + versionOutput.substr(4, 2) + "-" + versionOutput.substr(6, 2);
#endif
}

std::string Ffmpeg::GetLatestVersionImpl()
{
#ifdef __APPLE__
    #if defined(IS_ARM_CPU) || defined(__aarch64__) || defined(__arm64__)
        return GitHubAPI::GetLatestTag("Tyrrrz", "FFmpegBin");
    #else
        NetworkRequest request;
        request.Url = "https://evermeet.cx/ffmpeg/info/ffmpeg/release";
        NetworkResponse response = request.Get();

        if (response.CurlCode != CURLE_OK) {
            Logger::Warning("Failed to get the latest version for FFmpeg: " + std::string(curl_easy_strerror(response.CurlCode)));
            return "";
        }

        try {
            nlohmann::json json = nlohmann::json::parse(response.Body);
            return (json.contains("version") && json["version"].is_string()) ? json["version"].get<std::string>() : "";
        } catch (const std::exception& e) {
            Logger::Warning("Failed to parse latest FFmpeg version: " + std::string(e.what()));
            return "";
        }
    #endif
#else
    std::string latestTag = GitHubAPI::GetRecentTag("BtbN", "FFmpeg-Builds", 1);

    std::smatch matches;
    if (!std::regex_search(latestTag, matches, std::regex(R"(\D-(\d+-\d+-\d+)-)")))
        return "";
    
    return matches[1];
#endif
}

std::string Ffmpeg::GetFileNameImpl()
{
    return "ffmpeg";
}

std::vector<GitHubRelease> Ffmpeg::GetReleasesImpl(const int& resultsPerPage, const int& page)
{
    // Use release notes from the ffmpeg github mirror (git.ffmpeg.org has a bot check)
    // Versions will not align with the packaged ffmpeg builds

    NetworkRequest request;
    request.Url = "https://raw.githubusercontent.com/FFmpeg/FFmpeg/refs/heads/master/Changelog";
    NetworkResponse response = request.Get();
    if (response.CurlCode != CURLE_OK) {
        Logger::Warning("Failed to get FFmpeg release notes: " + std::string(curl_easy_strerror(response.CurlCode)));
        return {};
    }
                     // Its beautiful
    std::regex regex(R"(\nversion\s(\S+?):[^\n]*\n([\S\s]+?)\n(?=\nversion\s))");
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

FfmpegAudioDetails Ffmpeg::GetAudioDetails(const std::filesystem::path& filePath, const bool& getVolumeDetails)
{
    FfmpegAudioDetails details;

    std::filesystem::path ffmpegPath = GetPath();
    if (ffmpegPath.empty()) {
        Logger::Warning("FFmpeg is not installed...");
        return details;
    }

    ExternalProcess process(ffmpegPath);
    process.AddArgument("-i", FileUtils::PathToUtf8(filePath));

    if (getVolumeDetails) process.AddArgument("-af", "volumedetect,ebur128=peak=true:framelog=verbose");
    process.AddArgument("-f", "null"); // No format
    process.AddArgument("-"); // No output
    std::string output = process.Execute().Output;

    // Only read the input details
    std::string inputDetails = output;
    std::string outputDetails = output;

    std::vector<std::string> outputSplit = StringUtils::Split(output, "Stream mapping:");
    if (outputSplit.size() > 1) {
        inputDetails = outputSplit[0];
        outputDetails = outputSplit[1];
    }

    // Parse details    
    std::smatch matches;

    // Duration
    if (std::regex_search(inputDetails, matches, std::regex(R"(Duration:\s(.+?),)"))) {
        details.DurationMilliseconds = StringUtils::TimeToMilliseconds(matches[1]);
        details.DurationSeconds = details.DurationMilliseconds / 1000.0;
    }

    // Bitrate (Container, backup incase the audio stream doesnt provide it)
    if (std::regex_search(inputDetails, matches, std::regex(R"(bitrate:\s(\d+?)\s)")))
        details.Bitrate = std::stoi(matches[1]);

    // Bitrate (Stream)
    if (std::regex_search(inputDetails, matches, std::regex(R"(Stream.+?Audio:.+?,\s(\d+)\skb\/s)")))
        details.Bitrate = std::stoi(matches[1]);

    if (!getVolumeDetails)
        return details;

    // Decibals
    if (std::regex_search(outputDetails, matches, std::regex(R"(mean_volume:\s([^\s]+?)\s)")))
        details.MeanDB = std::stof(matches[1]);

    if (std::regex_search(outputDetails, matches, std::regex(R"(max_volume:\s([^\s]+?)\s)")))
        details.MaxDB = std::stof(matches[1]);

    // Integrated Loudness
    if (std::regex_search(outputDetails, matches, std::regex(R"(I:\s+?([^\s]+?)\s)")))
        details.IntegratedLoudnessLUFS = std::stof(matches[1]);

    if (std::regex_search(outputDetails, matches, std::regex(R"(loudness:[\S\s]+?Threshold:\s+?([^\s]+?)\s)")))
        details.IntegratedLoudnessThresholdLUFS = std::stof(matches[1]);

    // Loudness Range
    if (std::regex_search(outputDetails, matches, std::regex(R"(LRA:\s+?([^\s]+?)\s)")))
        details.LoudnessRangeLUFS = std::stof(matches[1]);

    if (std::regex_search(outputDetails, matches, std::regex(R"(range:[\S\s]+?Threshold:\s+?([^\s]+?)\s)")))
        details.LoudnessRangeThresholdLUFS = std::stof(matches[1]);

    if (std::regex_search(outputDetails, matches, std::regex(R"(LRA\slow:\s+?([^\s]+?)\s)")))
        details.LoudnessRangeLowLUFS = std::stof(matches[1]);

    if (std::regex_search(outputDetails, matches, std::regex(R"(LRA\shigh:\s+?([^\s]+?)\s)")))
        details.LoudnessRangeHighLUFS = std::stof(matches[1]);

    // True Peak
    if (std::regex_search(outputDetails, matches, std::regex(R"(Peak:\s+?([^\s]+?)\s)")))
        details.TruePeakDBFS = std::stof(matches[1]);

    return details;
}

std::filesystem::path Ffmpeg::ProcessAudio(const std::filesystem::path& filePath, const FfmpegProcessOptions& options, std::function<void(float)> progressCallback, std::string* errorOut)
{
    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec)) {
        if (errorOut) *errorOut = "Input audio file does not exist: " + FileUtils::PathToUtf8(filePath);
        return "";
    }

    std::unique_ptr<ICodec> sourceCodec = CodecFactory::Create(filePath.extension().string());
    std::unique_ptr<ICodec> targetCodec = CodecFactory::Create(options.TargetExtension);
    if (sourceCodec == nullptr || targetCodec == nullptr) {
        if (errorOut) *errorOut = "Unsupported audio codec for file: " + FileUtils::PathToUtf8(filePath);
        return "";
    }

    const bool needsConvert = (targetCodec->GetExtension() != sourceCodec->GetExtension());
    const bool needsNormalise = (options.NormaliseType != ENormaliseType::None);
    const bool needsBitrate = options.ManualBitrate && !targetCodec->GetBitrateDetails().LockedBirtate && options.ManualBitrateKbps > 0;

    // Fast path: nothing to re-encode or transform
    if (!needsConvert && !needsNormalise && !needsBitrate) {
        if (progressCallback != nullptr)
            progressCallback(1.0f);
        return filePath;
    }

    if (GetPath().empty()) {
        Logger::Warning("FFmpeg is not installed, cannot process " + FileUtils::PathToUtf8(filePath));
        if (errorOut) *errorOut = "FFmpeg is not installed";
        return "";
    }

    std::filesystem::path outputPath = filePath;
    const bool inPlace = !needsConvert;
    if (inPlace) {
        outputPath.replace_filename(FileUtils::PathToUtf8(filePath.stem()) + "_ffmpeg" + FileUtils::PathToUtf8(filePath.extension()));
    } else {
        outputPath.replace_extension(targetCodec->GetString());
    }

    // Analyze audio once on the raw downloaded file
    FfmpegAudioDetails audioDetails = GetAudioDetails(filePath, needsNormalise);
    std::vector<std::string> args {
        "-i", FileUtils::PathToUtf8(filePath),
        "-y",
        "-progress", "-",
        "-nostats",
        "-nostdin"
    };

    std::string filter;
    if (needsNormalise) {
        float gainDb = 0.0f;
        if (options.NormaliseType == ENormaliseType::Loudness) {
            gainDb = options.NormaliseLoudnessTargetLUFS - audioDetails.IntegratedLoudnessLUFS;
            float predictedPeak = audioDetails.TruePeakDBFS + gainDb;
            if (predictedPeak > MAXIMUM_TRUE_PEAK)
                gainDb = MAXIMUM_TRUE_PEAK - audioDetails.TruePeakDBFS;
        } else if (options.NormaliseType == ENormaliseType::Peak) {
            gainDb = options.NormalisePeakTargetDb - audioDetails.TruePeakDBFS;
        }
        filter = "volume=" + std::to_string(gainDb) + "dB";
    }

    std::vector<std::string> codecParams = targetCodec->GetFfmpegConversionParams();
    for (size_t i = 0; i < codecParams.size(); i++) {
        if (codecParams[i] == "-af" && i + 1 < codecParams.size()) {
            if (!filter.empty())
                filter += "," + codecParams[++i];
            else
                filter = codecParams[++i];
            continue;
        }
        args.push_back(codecParams[i]);
    }

    if (!filter.empty()) {
        args.push_back("-af");
        args.push_back(filter);
    }

    if (!targetCodec->GetBitrateDetails().LockedBirtate) {
        if (options.ManualBitrate && options.ManualBitrateKbps > 0) {
            args.push_back("-b:a");
            args.push_back(std::to_string(options.ManualBitrateKbps) + "k");
        } else if (audioDetails.Bitrate > 0) {
            args.push_back("-b:a");
            args.push_back(std::to_string(audioDetails.Bitrate) + "k");
        }
    }

    args.push_back(FileUtils::PathToUtf8(outputPath));

    ExternalProcessResult execRes = Execute(audioDetails, args, progressCallback);

    ec.clear();
    if (!std::filesystem::exists(outputPath, ec) || std::filesystem::file_size(outputPath, ec) == 0) {
        std::string reason = execRes.GetStatusSummary();
        if (execRes.TermSignal == 9) {
#ifdef __APPLE__
            reason += " (macOS may have blocked FFmpeg - try running: xattr -cr /Applications/Echolite.app)";
#endif
        }
        std::vector<std::string> lines = StringUtils::Split(execRes.Output, "\n");
        std::string lastLine;
        for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
            std::string trimmed = *it;
            while (!trimmed.empty() && (trimmed.back() == '\r' || trimmed.back() == ' '))
                trimmed.pop_back();
            if (trimmed.empty())
                continue;
            if (StringUtils::StartsWith(trimmed, "frame=") || StringUtils::StartsWith(trimmed, "size=") ||
                StringUtils::StartsWith(trimmed, "out_time") || StringUtils::StartsWith(trimmed, "bitrate=") ||
                StringUtils::StartsWith(trimmed, "total_size=") || StringUtils::StartsWith(trimmed, "dup_frames=") ||
                StringUtils::StartsWith(trimmed, "drop_frames=") || StringUtils::StartsWith(trimmed, "speed=") ||
                StringUtils::StartsWith(trimmed, "progress=")) {
                continue;
            }
            lastLine = trimmed;
            break;
        }
        if (!lastLine.empty())
            reason += ": " + lastLine;

        Logger::Warning("FFmpeg failed to process " + FileUtils::PathToUtf8(filePath) + " to " + FileUtils::PathToUtf8(outputPath) +
            " (" + reason + ")\nOutput:\n" + execRes.Output);
        if (errorOut) *errorOut = reason;

        std::error_code cleanupEc;
        std::filesystem::remove(outputPath, cleanupEc);
        return "";
    }

    if (inPlace) {
        std::string moveErr;
        if (!FileUtils::MoveFile(outputPath, filePath, &moveErr)) {
            if (errorOut) *errorOut = moveErr.empty() ? "Failed to replace original audio file after FFmpeg processing" : moveErr;
            std::error_code cleanupEc;
            std::filesystem::remove(outputPath, cleanupEc);
            return "";
        }
        return filePath;
    }

    if (options.DeleteOriginal) {
        std::error_code removeEc;
        std::filesystem::remove(filePath, removeEc);
    }

    return outputPath;
}

std::filesystem::path Ffmpeg::Convert(const std::filesystem::path& filePath, const EExtension& newExtension, const bool& deleteOriginal, std::function<void(float)> progressCallback, std::string* errorOut)
{
    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec)) {
        if (errorOut) *errorOut = "Input audio file does not exist: " + FileUtils::PathToUtf8(filePath);
        return "";
    }

    if (GetPath().empty()) {
        Logger::Warning("FFmpeg is not installed, cannot convert " + FileUtils::PathToUtf8(filePath));
        if (errorOut) *errorOut = "FFmpeg is not installed";
        return "";
    }

    // Get the new path and details
    std::unique_ptr<ICodec> targetCodec = CodecFactory::Create(newExtension);
    
    std::filesystem::path newPath = filePath;
    newPath.replace_extension(targetCodec->GetString());

    if (std::filesystem::exists(newPath, ec))
        return newPath;

    // Convert
    FfmpegAudioDetails audioDetails = GetAudioDetails(filePath, false);
    std::vector<std::string> args {
        "-i", FileUtils::PathToUtf8(filePath),
        "-y",
        "-progress", "-",
        "-nostats",
        "-nostdin"
    };

    for (const std::string& param : targetCodec->GetFfmpegConversionParams()) {
        args.push_back(param);
    }

    if (!targetCodec->GetBitrateDetails().LockedBirtate && audioDetails.Bitrate > 0) {
        args.push_back("-b:a");
        args.push_back(std::to_string(audioDetails.Bitrate) + "k");
    }

    args.push_back(FileUtils::PathToUtf8(newPath));

    ExternalProcessResult execRes = Execute(audioDetails, args, progressCallback);

    ec.clear();
    if (!std::filesystem::exists(newPath, ec) || std::filesystem::file_size(newPath, ec) == 0) {
        std::string reason = execRes.GetStatusSummary();
        if (execRes.TermSignal == 9) {
#ifdef __APPLE__
            reason += " (macOS may have blocked FFmpeg — try running: xattr -cr /Applications/Echolite.app)";
#endif
        }
        // Extract last non-empty progress-unrelated diagnostic line
        std::vector<std::string> lines = StringUtils::Split(execRes.Output, "\n");
        std::string lastLine;
        for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
            std::string trimmed = *it;
            while (!trimmed.empty() && (trimmed.back() == '\r' || trimmed.back() == ' '))
                trimmed.pop_back();
            if (trimmed.empty())
                continue;
            if (StringUtils::StartsWith(trimmed, "frame=") || StringUtils::StartsWith(trimmed, "size=") ||
                StringUtils::StartsWith(trimmed, "out_time") || StringUtils::StartsWith(trimmed, "bitrate=") ||
                StringUtils::StartsWith(trimmed, "total_size=") || StringUtils::StartsWith(trimmed, "dup_frames=") ||
                StringUtils::StartsWith(trimmed, "drop_frames=") || StringUtils::StartsWith(trimmed, "speed=") ||
                StringUtils::StartsWith(trimmed, "progress=")) {
                continue;
            }
            lastLine = trimmed;
            break;
        }
        if (!lastLine.empty())
            reason += ": " + lastLine;

        Logger::Warning("FFmpeg failed to convert " + FileUtils::PathToUtf8(filePath) + " to " + FileUtils::PathToUtf8(newPath) +
            " (" + reason + ")\nOutput:\n" + execRes.Output);
        if (errorOut) *errorOut = reason;

        std::error_code cleanupEc;
        std::filesystem::remove(newPath, cleanupEc);
        return "";
    }

    if (deleteOriginal) {
        std::error_code removeEc;
        std::filesystem::remove(filePath, removeEc);
    }

    return newPath;
}

bool Ffmpeg::Normalise(const std::filesystem::path& filePath, const std::function<float(const FfmpegAudioDetails&)>& gainFunction, std::function<void(float)> progressCallback)
{
    if (!std::filesystem::exists(filePath))
        return false;

    // Get details
    FfmpegAudioDetails audioDetails = GetAudioDetails(filePath); 
    std::unique_ptr<ICodec> codec = CodecFactory::Create(filePath.extension().string());

    std::filesystem::path tempPath = filePath;
    tempPath.replace_filename(FileUtils::PathToUtf8(filePath.stem()) + "_ffmpeg" + FileUtils::PathToUtf8(filePath.extension()));

    float gainDb = gainFunction(audioDetails);

    // Normalise
    std::vector<std::string> args {
        "-i", FileUtils::PathToUtf8(filePath),
        "-y",
        "-progress", "-",
        "-nostats",
        "-nostdin",
    };

    std::string filter = "volume=" + std::to_string(gainDb) + "dB";

    std::vector<std::string> codecParams = codec->GetFfmpegConversionParams();
    for (int i = 0; i < codecParams.size(); i++) {
        // Append filter otherwise it will overwrite the volume change
        if (codecParams[i] == "-af") {
            filter += "," + codecParams[++i];
            continue;
        }

        args.push_back(codecParams[i]);
    }

    args.push_back("-af");
    args.push_back(filter);

    if (!codec->GetBitrateDetails().LockedBirtate && audioDetails.Bitrate > 0) {
        args.push_back("-b:a");
        args.push_back(std::to_string(audioDetails.Bitrate) + "k");
    }

    args.push_back(FileUtils::PathToUtf8(tempPath.string()));

    Execute(audioDetails, args, progressCallback);

    // Rename back to original
    std::error_code ec;
    if (!std::filesystem::exists(tempPath, ec) || std::filesystem::file_size(tempPath, ec) == 0) {
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return false;
    }

    if (!FileUtils::MoveFile(tempPath, filePath)) {
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return false;
    }

    return true;
}

bool Ffmpeg::NormaliseLoudness(const std::filesystem::path& filePath, const float& targetLUFS, std::function<void(float)> progressCallback)
{
    return Normalise(filePath, [&targetLUFS](const FfmpegAudioDetails& audioDetails) {
        float gainDb = targetLUFS - audioDetails.IntegratedLoudnessLUFS;

        // Cap the peak
        float predictedPeak = audioDetails.TruePeakDBFS + gainDb;
        if (predictedPeak > MAXIMUM_TRUE_PEAK)
            gainDb = MAXIMUM_TRUE_PEAK - audioDetails.TruePeakDBFS;

        return gainDb;
    }, progressCallback);
}

bool Ffmpeg::NormalisePeak(const std::filesystem::path& filePath, const float& targetDb, std::function<void(float)> progressCallback)
{
    return Normalise(filePath, [&targetDb](const FfmpegAudioDetails& audioDetails) {
        return targetDb - audioDetails.TruePeakDBFS;
    }, progressCallback);
}

bool Ffmpeg::SetBitrate(const std::filesystem::path& filePath, const unsigned int& bitrate, std::function<void(float)> progressCallback)
{
    if (!std::filesystem::exists(filePath))
        return false;

    // Get details
    std::filesystem::path tempPath = filePath;
    tempPath.replace_filename(FileUtils::PathToUtf8(filePath.stem()) + "_ffmpeg" + FileUtils::PathToUtf8(filePath.extension()));
    
    FfmpegAudioDetails audioDetails = GetAudioDetails(filePath, false);
    std::unique_ptr<ICodec> codec = CodecFactory::Create(filePath.extension().string());

    // Set bitrate
    std::vector<std::string> args {
        "-i", FileUtils::PathToUtf8(filePath),
        "-y",
        "-progress", "-",
        "-nostats",
        "-nostdin",
        "-b:a", std::to_string(bitrate) + "k",
    };

    for (const std::string& param : codec->GetFfmpegConversionParams()) {
        args.push_back(param);
    }

    args.push_back(FileUtils::PathToUtf8(tempPath.string()));

    Execute(audioDetails, args, progressCallback);

    // Rename back to original
    std::error_code ec;
    if (!std::filesystem::exists(tempPath, ec) || std::filesystem::file_size(tempPath, ec) == 0) {
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return false;
    }

    if (!FileUtils::MoveFile(tempPath, filePath)) {
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return false;
    }

    return true;
}

ExternalProcessResult Ffmpeg::Execute(const FfmpegAudioDetails& audioDetails, const std::vector<std::string>& args, const std::function<void(float)>& progressCallback)
{
    std::filesystem::path ffmpegPath = GetPath();
    if (ffmpegPath.empty()) {
        Logger::Warning("FFmpeg is not installed...");
        ExternalProcessResult res;
        res.Started = false;
        res.LaunchError = "FFmpeg is not installed";
        return res;
    }

    // Get the progress
    std::function<void(std::string)> newLineCallback = [&](std::string line) {
        if (progressCallback == nullptr)
            return;

        if (!StringUtils::Contains(line, "out_time_ms"))
            return;

        std::smatch matches;
        if (!std::regex_search(line, matches, std::regex(R"(=(\d+))")))
            return;

        int msProgress = std::stoi(matches[1]) / 1000;
        float progressPercent = (float)msProgress / (float)audioDetails.DurationMilliseconds;
        progressCallback(progressPercent);
    };

    // Setup command
    ExternalProcess process(ffmpegPath);
    for (const std::string& arg : args)
        process.AddArgument(arg);

    // Execute command
    return process.Execute(0, newLineCallback);
}
