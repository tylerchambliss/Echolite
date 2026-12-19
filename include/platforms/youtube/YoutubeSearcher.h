#ifndef YOUTUBESEARCHER_H
#define YOUTUBESEARCHER_H

#include "IPlatformSearcher.h"
#include "YTMusicAPI.h"
#include "ArrayUtils.h"
#include "MathUtils.h"

#include <mutex>
#include <regex>
#include <unordered_map>

class YoutubeSearcher : public IPlatformSearcher
{
    public:
        YoutubeSearcher();

        PlatformSearcherResult FindTrack(const TrackData& track, std::function<void(float)> progressCallback = nullptr) override;
        AlbumTracks FindAlbum(const AlbumTracks& track) override { return AlbumTracks(); };
        PlaylistTracks FindPlaylist(const PlaylistTracks& track) override { return PlaylistTracks(); };
    private:
        float ScoreTrack(const TrackData& src, const TrackData& track);
        PlatformSearcherResult GetClosestTrack(const TrackData& target, std::vector<YoutubeSearchResult> tracks);
    private:
        static inline constexpr float SECONDS_DIFFERENCE_ALLOWED = 15.0;
        static inline constexpr float HIGH_CONFIDENCE_THRESHOLD = 3.5f;
        static inline constexpr float GOOD_CONFIDENCE_THRESHOLD = 3.2f;
        static inline constexpr size_t MAX_ALBUM_CACHE_SIZE = 200;

        // Keywords that are not allowed in a song title if they dont exist in the source
        static inline const std::string BANNED_TITLE_KEYWORDS[] = { "reverse", "instrumental" };
        static inline const std::string BANNED_TITLE_KEYWORDS_FORMATS[] = { " % ", "(%", "%)", "%" };

        static inline std::mutex _albumCacheMutex;
        static inline std::unordered_map<std::string, AlbumTracks> _albumCache;

        YTMusicAPI _yt;
};

#endif