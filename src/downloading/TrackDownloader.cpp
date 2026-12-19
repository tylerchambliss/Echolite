#include "TrackDownloader.h"

#include <future>

namespace
{
    std::mutex g_coverArtMutexMapLock;
    std::unordered_map<std::string, std::shared_ptr<std::mutex>> g_coverArtMutexes;

    std::shared_ptr<std::mutex> GetAlbumCoverMutex(const std::string& albumUniqueId)
    {
        std::lock_guard<std::mutex> lock(g_coverArtMutexMapLock);
        auto& mtx = g_coverArtMutexes[albumUniqueId];
        if (!mtx)
            mtx = std::make_shared<std::mutex>();
        return mtx;
    }

    Image GetOrDownloadCoverArt(const TrackData& track, const std::filesystem::path& imageFilePath, const std::function<void(DownloadEvent)>& eventCallback)
    {
        std::shared_ptr<std::mutex> albumMutex = GetAlbumCoverMutex(track.Album.GetUniqueId());
        std::lock_guard<std::mutex> lock(*albumMutex);

        std::filesystem::path existingImageFilePath = FileUtils::FindPathWithAnyExtension(imageFilePath.parent_path(), imageFilePath.filename());
        if (!existingImageFilePath.empty())
            return ImageHandler::LoadImage(existingImageFilePath);

        if (track.Album.ImageUrl.empty())
            return Image();

        Image image = ImageHandler::DownloadImage(track.Album.ImageUrl);
        if (image.Data != nullptr) {
            std::filesystem::path imagePath = ImageHandler::SaveImage(imageFilePath, image);
            if (!imagePath.empty() && eventCallback != nullptr) {
                TrackCoverArtDownloadedEvent coverArtDownloadedEvent;
                coverArtDownloadedEvent.TrackUniqueId = track.GetUniqueId();
                coverArtDownloadedEvent.FilePath = imagePath;
                eventCallback(coverArtDownloadedEvent);
            }
        }
        return image;
    }
}

DownloadResult TrackDownloader::DownloadTrack(const TrackData& track, const EPlatform& searchPlatform, const std::string& directory, const std::function<void(DownloadEvent)>& eventCallback)
{
    DownloadResult result;
    result.Success = false;

    if (track.Platform == EPlatform::Unknown || track.Id.empty()) {
        result.FailReason = "An invalid track was provided";
        return result;
    }

    std::string directoryValidated = FileUtils::ValidateDirectory(directory);
    if (!std::filesystem::exists(FileUtils::PathFromUtf8(directoryValidated))) {
        result.FailReason = "Target directory does not exist: " + directoryValidated;
        return result;
    }

    Logger::Info(track.GetUniqueId() + ": Starting download");

    SetProgress(eventCallback, track, 0.0, "Setting Up...");

    // TODO: Move below into seperate files and functions
    //       Just getting it working at the moment

    // == Get paths
    std::unique_ptr<ICodec> targetCodec = CodecFactory::Create(Config::CodecExtension);
    if (targetCodec == nullptr) {
        result.FailReason = "Could not create the codec (" + std::to_string((int)Config::CodecExtension) + "), please inform me of this error";
        return result;
    }

    TrackTagHandler tagHandler(track);
    tagHandler.SetCodec(targetCodec.get());
    TagHandlerResult fileNameTagResult = tagHandler.FormatString(Config::FileName, Config::FileNameTagsOpeningChar, Config::FileNameTagsClosingChar);
    if (fileNameTagResult.Error != ETagError::None) {
        result.FailReason = "Could not get the track file name with the error: " + fileNameTagResult.ErrorString;
        return result;
    }

    TagHandlerResult subFolderTagResult = tagHandler.FormatString(Config::SubFolders, Config::SubFoldersTagsOpeningChar, Config::SubFoldersTagsClosingChar);
    if (subFolderTagResult.Error != ETagError::None) {
        result.FailReason = "Could not get the sub folders path with the error: " + subFolderTagResult.ErrorString;
        return result;
    }

    std::string fileName = fileNameTagResult.FormattedString + "." + targetCodec->GetString();
    fileName = FileUtils::ValidateFileName(fileName);
    
    // Validate subfolders after combining so ../ can account for the target directory
    std::string targetFolderString = FileUtils::ValidateDirectory(directoryValidated + "/" + subFolderTagResult.FormattedString);
    std::filesystem::path targetFolder = FileUtils::PathFromUtf8(targetFolderString);
    std::filesystem::path targetDownloadPath = targetFolder / FileUtils::PathFromUtf8(fileName);
    
    FilePathReserver pathReserver;
    targetDownloadPath = pathReserver.FindAvailableTrackPath(track, targetDownloadPath);

    std::filesystem::path tempDownloadPath = Paths::GetTrackDownloadPathNoExtension(track);

    result.FilePath = targetDownloadPath;

    if (!Config::Overwrite && std::filesystem::exists(targetDownloadPath)) {
        Logger::Info(track.GetUniqueId() + ": Not downloading as it already exists");

        TrackSourceFoundEvent sourceFoundEvent;
        sourceFoundEvent.TrackUniqueId = track.GetUniqueId();
        sourceFoundEvent.Platform = EPlatform::LocalFile;
        sourceFoundEvent.Link = FileUtils::PathToUtf8(targetDownloadPath);
        eventCallback(sourceFoundEvent);

        // Showing as a success since its already downloaded
        result.Success = true;
        return result;
    }

    // == Start cover art download concurrently with search & audio download
    Logger::Info(track.GetUniqueId() + ": Getting Cover Art (async)");
    std::filesystem::path imageFilePath = Paths::GetTrackImagePathNoExtension(track);
    std::future<Image> imageFuture = std::async(std::launch::async, [track, imageFilePath, eventCallback]() -> Image {
        try {
            return GetOrDownloadCoverArt(track, imageFilePath, eventCallback);
        } catch (const std::exception& e) {
            Logger::Warning(track.GetUniqueId() + ": Cover art fetch failed: " + std::string(e.what()));
            return Image();
        } catch (...) {
            Logger::Warning(track.GetUniqueId() + ": Cover art fetch failed with unknown error");
            return Image();
        }
    });

    // == Get the song on the target platform
    SetProgress(eventCallback, track, 0.1, "Searching...");

    PlatformSearcherResult searchResult;
    
    if (track.Platform == searchPlatform) {
        // No need to search if its on the same platform
        searchResult.Confidence = 1;
        searchResult.Data = track;
    } else {
        Logger::Info(track.GetUniqueId() + ": Searching on a different platform (" + std::to_string((int)searchPlatform) + ")");

        std::unique_ptr<IPlatformSearcher> searcher = PlatformFactory::CreateSearcher(searchPlatform);
        if (searcher == nullptr) {
            std::string platformName = PlatformUtils::GetPlatformString(searchPlatform);
            Logger::Warning(track.GetUniqueId() + ": Searcher not implemented for platform " + platformName);
            result.FailReason = "Searcher not implemented for platform: " + platformName;
            return result;
        }

        searchResult = searcher->FindTrack(track, [&](float progress) {
            SetProgress(eventCallback, track, MathUtils::Lerp(0.1, 0.3, progress), "Searching...");
        });

        if (searchResult.Data.Platform == EPlatform::Unknown) {
            std::string platformName = PlatformUtils::GetPlatformString(searchPlatform);
            Logger::Info(track.GetUniqueId() + ": Could not find the track on " + platformName);

            // TODO: let the user input a platform url to download in this case

            result.FailReason = "Could not find a matching track on " + platformName + " for \"" + track.Name + "\"";
            return result;
        }

        if (eventCallback != nullptr) {
            TrackSourceFoundEvent sourceFoundEvent;
            sourceFoundEvent.TrackUniqueId = track.GetUniqueId();
            sourceFoundEvent.Platform = searchPlatform;
            sourceFoundEvent.Link = searchResult.Data.Url;
            eventCallback(sourceFoundEvent);
        }
    }

    // == Download
    
    // Get extra download data
    std::string downloadUrl = searchResult.Data.Url;
    std::vector<std::string> extraDownloadArgs;
    std::unique_ptr<IPlatformData> platformData = PlatformFactory::CreateData(searchPlatform);
    if (platformData != nullptr) {
        std::string downloadError = platformData->GetTrackDownloadError(searchResult.Data);
        if (!downloadError.empty()) {
            result.FailReason = downloadError;
            return result;
        }

        extraDownloadArgs = platformData->GetExtraDownloadArgs(searchResult.Data);
        downloadUrl = platformData->UpdateUrl(searchResult.Data);
    }

    // == Start lyrics fetch concurrently with yt-dlp & FFmpeg processing
    std::future<Lyrics> lyricsFuture;
    bool fetchLyricsAsync = Config::GetLyrics;
    if (fetchLyricsAsync) {
        TrackData searchTrackCopy = searchResult.Data;
        lyricsFuture = std::async(std::launch::async, [track, searchTrackCopy]() -> Lyrics {
            try {
                Lyrics found(ELyricsSource::Unknown);
                // Try source platform
                found = LyricsFinder::GetSourceLyrics(track);
                // Try searched platform
                if (found.Type == ELyricsType::None)
                    found = LyricsFinder::GetSourceLyrics(searchTrackCopy);
                // Try external platforms
                if (found.Type == ELyricsType::None)
                    found = LyricsFinder::GetBestLyrics(track);
                return found;
            } catch (const std::exception& e) {
                Logger::Warning(track.GetUniqueId() + ": Lyrics fetch failed: " + std::string(e.what()));
                return Lyrics(ELyricsSource::Unknown);
            } catch (...) {
                Logger::Warning(track.GetUniqueId() + ": Lyrics fetch failed with unknown error");
                return Lyrics(ELyricsSource::Unknown);
            }
        });
    }

    // Download
    Logger::Info(track.GetUniqueId() + ": Downloading");
    SetProgress(eventCallback, track, 0.3, "Downloading Track...");

    YtdlpResult downloadResult = Ytdlp::Download(downloadUrl, tempDownloadPath, extraDownloadArgs, [&](float progress) {
        SetProgress(eventCallback, track, MathUtils::Lerp(0.3, 0.7, progress), "Downloading Track...");
    });

    tempDownloadPath = downloadResult.Path;

    if (downloadResult.Error.Error != EYtdlpError::None) {
        Logger::Info(track.GetUniqueId() + ": " + downloadResult.Error.Details);
        result.FailReason = downloadResult.Error.Details;
        return result;
    }

    // == Single-pass FFmpeg processing (convert + normalise + bitrate)
    Logger::Info(track.GetUniqueId() + ": Processing audio with FFmpeg");
    SetProgress(eventCallback, track, 0.7, "Processing Audio...");

    std::string downloadedExt = tempDownloadPath.extension().string();
    std::unique_ptr<ICodec> downloadedCodec = CodecFactory::Create(downloadedExt);
    if (downloadedCodec == nullptr) {
        result.FailReason = "Unsupported downloaded audio format \"" + (downloadedExt.empty() ? "(none)" : downloadedExt) + "\" (file: " + FileUtils::PathToUtf8(tempDownloadPath) + ")";
        return result;
    }

    Ffmpeg::FfmpegProcessOptions ffmpegOptions;
    ffmpegOptions.TargetExtension = targetCodec->GetExtension();
    ffmpegOptions.NormaliseType = Config::NormaliseType;
    ffmpegOptions.NormaliseLoudnessTargetLUFS = static_cast<float>(Config::NormaliseLoudnessTargetLUFS);
    ffmpegOptions.NormalisePeakTargetDb = static_cast<float>(Config::NormalisePeakTargetDb);
    ffmpegOptions.ManualBitrate = Config::ManualBitrate;
    auto bitrateIt = Config::BitrateKbps.find(targetCodec->GetExtension());
    ffmpegOptions.ManualBitrateKbps = (bitrateIt != Config::BitrateKbps.end() && bitrateIt->second > 0)
        ? static_cast<unsigned int>(bitrateIt->second)
        : 0u;
    ffmpegOptions.DeleteOriginal = true;

    std::string ffmpegError;
    tempDownloadPath = Ffmpeg::ProcessAudio(tempDownloadPath, ffmpegOptions, [&](float progress) {
        SetProgress(eventCallback, track, MathUtils::Lerp(0.7, 0.95, progress), "Processing Audio...");
    }, &ffmpegError);
    std::error_code convertEc;
    if (tempDownloadPath.empty() || !std::filesystem::exists(tempDownloadPath, convertEc)) {
        result.FailReason = ffmpegError.empty()
            ? "Failed to process track with FFmpeg (check Info > Updates to verify FFmpeg)"
            : ("FFmpeg processing failed: " + ffmpegError);
        return result;
    }

    // == Collect parallel cover art & lyrics results
    Image image;
    if (imageFuture.valid()) {
        try {
            image = imageFuture.get();
        } catch (...) {
            image = Image();
        }
    }

    Lyrics lyrics(ELyricsSource::Unknown);
    if (fetchLyricsAsync && lyricsFuture.valid()) {
        try {
            lyrics = lyricsFuture.get();
        } catch (...) {
            lyrics = Lyrics(ELyricsSource::Unknown);
        }

        // Create lyrics file
        if (Config::CreateLyricsFile && lyrics.Type != ELyricsType::None) {
            SavableTrackTagHandler lyricsFileTagHandler(track);
            lyricsFileTagHandler.SetCodec(targetCodec.get());
            lyricsFileTagHandler.SetSaveLocation(directoryValidated);
            TagHandlerResult lyricsFileTagResult = lyricsFileTagHandler.FormatString(Config::LyricsFileName, Config::LyricsFileNameTagsOpeningChar, Config::LyricsFileNameTagsClosingChar);
            if (lyricsFileTagResult.Error == ETagError::None)
                LyricsFile::Create(lyricsFileTagResult.FormattedString, track, lyrics);
        }
    }

    // == Assign metadata
    SetProgress(eventCallback, track, 1.0, "Assigning Metadata...");

    int trackNumber = MetadataManager::GetTrackNumber(track);

    std::string publisherText = "Downloaded with " + std::string(APP_NAME) + " by William Schack";
    std::string copyrightText = "";
    copyrightText += "Source: " + PlatformUtils::GetPlatformString(track.Platform) + " (" + track.Id + ")";
    copyrightText += ", Downloaded: " + PlatformUtils::GetPlatformString(searchResult.Data.Platform) + " (" + searchResult.Data.Id + ")";
    if (lyrics.Type != ELyricsType::None) copyrightText += ", Lyrics: (" + lyrics.SourceMessage + ")";
    std::string commentText = "Thanks for using my program! :) - William S";

    MetadataManager metadata(tempDownloadPath);
    metadata.SetCoverImage(image);
    metadata.SetTitle(track.Name);
    metadata.SetArtists(track.Artists);
    metadata.SetAlbumName(track.Album.Name);
    metadata.SetAlbumArtists(track.Album.Artists);
    metadata.SetPublisher(publisherText);
    metadata.SetCopyright(copyrightText);
    metadata.SetComment(commentText);
    metadata.SetReleaseDate(track.ReleaseDate);
    metadata.SetTrackNumber(trackNumber);
    metadata.SetDiscNumber(track.DiscNumber);
    if (lyrics.Type != ELyricsType::None) metadata.SetLyrics(lyrics.GetString());
    metadata.Close();

    // == Move to target path
    std::error_code fsEc;
    if (Config::Overwrite && std::filesystem::exists(targetDownloadPath, fsEc)) {
        std::filesystem::remove(targetDownloadPath, fsEc);
        if (fsEc) {
            result.FailReason = "Could not overwrite existing file (" + fsEc.message() + ")";
            return result;
        }
    }
    
    fsEc.clear();
    if (!std::filesystem::is_directory(targetFolder, fsEc)) {
        std::filesystem::create_directories(targetFolder, fsEc);
        if (fsEc) {
            result.FailReason = "Could not create target folder (" + fsEc.message() + ")";
            return result;
        }
    }

    std::string moveError;
    bool fileMoved = FileUtils::MoveFile(tempDownloadPath, targetDownloadPath, &moveError);
    if (!fileMoved) {
        result.FailReason = moveError.empty()
            ? ("Could not move file to " + FileUtils::PathToUtf8(targetDownloadPath))
            : moveError;
        return result;
    }

    if (eventCallback != nullptr) {
        TrackSourceFoundEvent sourceFoundEvent;
        sourceFoundEvent.TrackUniqueId = track.GetUniqueId();
        sourceFoundEvent.Platform = EPlatform::LocalFile;
        sourceFoundEvent.Link = FileUtils::PathToUtf8(targetDownloadPath);
        eventCallback(sourceFoundEvent);
    }

    result.Success = true;
    return result;
}

void TrackDownloader::SetProgress(const std::function<void(DownloadEvent)>& eventCallback, const TrackData& track, const float& progress, const std::string& message)
{
    if (eventCallback == nullptr)
        return;

    TrackProgressEvent event;
    event.TrackUniqueId = track.GetUniqueId();
    event.Progress = progress;
    event.Message = message;
    eventCallback(event);
}