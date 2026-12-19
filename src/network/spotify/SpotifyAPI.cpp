#include "SpotifyAPI.h"

NetworkRequest SpotifyAPI::GetRequest(const std::string& endpoint, const std::string& id)
{
    WaitForRateLimit();

    std::string url = BASE_URL + endpoint + "/" + id;
    
    NetworkRequest request;
    request.Url = url;
    request.SetHeader("User-Agent", USER_AGENT);
	request.SetHeader("Accept", "*/*");
	request.SetHeader("Referer", "https://open.spotify.com");
	request.SetHeader("DNT", "1");
    return request;
}

nlohmann::json SpotifyAPI::GetPageJson(const std::string& endpoint, const std::string& id)
{
    // Get page
    NetworkRequest request = GetRequest(endpoint, id);
    NetworkResponse response = request.Get();
    if (response.CurlCode != CURLE_OK || response.HTTPCode < 200 || response.HTTPCode >= 300) {
        Logger::Warning("SpotifyAPI GetPageJson failed for " + endpoint + "/" + id + ": " + response.GetErrorSummary());
        return nlohmann::json::object();
    }
    std::string responseHtml = response.Body;
    if (responseHtml.empty()) {
        Logger::Warning("SpotifyAPI GetPageJson returned empty body for " + endpoint + "/" + id + " (HTTP " + std::to_string(response.HTTPCode) + ")");
        return nlohmann::json::object();
    }

    // Get json
    HtmlParser parser(responseHtml);
    std::string jsonString64 = parser.Select(R"(script[id="initialState"])").GetText();
    if (jsonString64.empty()) return nlohmann::json::object();

    try {
        // Decode json from base64
        std::string jsonString = base64_decode(jsonString64);
        nlohmann::json json = nlohmann::json::parse(jsonString);

        if (!json.contains("entities") || !json["entities"].is_object())
            return nlohmann::json::object();

        if (!json["entities"].contains("items") || !json["entities"]["items"].is_object() || json["entities"]["items"].empty())
            return nlohmann::json::object();

        const nlohmann::json& items = json["entities"]["items"];

        return items.front();
    } catch (const std::exception& e) {
        Logger::Warning("Failed to parse Spotify page JSON: " + std::string(e.what()));
        return nlohmann::json::object();
    }
}

void SpotifyAPI::WaitForRateLimit()
{
    uint64_t startGen = NetworkRequest::GetCancelGeneration();
    std::chrono::time_point currentTime = std::chrono::system_clock::now();
    std::chrono::milliseconds msSinceLastRequest = std::chrono::duration_cast<std::chrono::milliseconds>(currentTime - _lastRequestTime);
    if (msSinceLastRequest < RATE_LIMIT_MS) {
        auto remaining = RATE_LIMIT_MS - msSinceLastRequest;
        while (remaining.count() > 0) {
            if (NetworkRequest::IsShuttingDown() || NetworkRequest::GetCancelGeneration() != startGen)
                return;
            auto step = remaining > std::chrono::milliseconds(50) ? std::chrono::milliseconds(50) : remaining;
            std::this_thread::sleep_for(step);
            remaining -= step;
        }
    }

    _lastRequestTime = std::chrono::system_clock::now();
}

TrackData SpotifyAPI::GetTrack(const std::string& id)
{
    nlohmann::json json = GetPageJson("track", id);
    if (json.empty()) return TrackData(EPlatform::Unknown);

    return ParseTrack(json);
}

TrackData SpotifyAPI::GetEpisode(const std::string& id)
{
    nlohmann::json json = GetPageJson("episode", id);
    if (json.empty()) return TrackData(EPlatform::Unknown);

    return ParseTrack(json);
}

AlbumTracks SpotifyAPI::GetAlbum(const std::string& id)
{
    nlohmann::json json = GetPageJson("album", id);
    if (json.empty()) return AlbumTracks();

    return ParseAlbum(json);
}

PlaylistTracks SpotifyAPI::GetPlaylist(const std::string& id)
{
    uint64_t startGen = NetworkRequest::GetCancelGeneration();
    if (NetworkRequest::IsShuttingDown())
        return PlaylistTracks();

    SpotifyAuth auth;
    {
        std::lock_guard<std::mutex> lock(_authMutex);
        if (_spotifyAuth.Authorization.empty())
            _spotifyAuth = SpotifyAuthRetriever::GetAuth(GetRequest("playlist", id).Url);
        auth = _spotifyAuth;
    }

    if (NetworkRequest::IsShuttingDown() || NetworkRequest::GetCancelGeneration() != startGen)
        return PlaylistTracks();
    
    if (auth.Authorization.empty()) {
        // Could not get auth, return first 30 tracks
        Logger::Warning("Failed to get Spotify auth tokens; falling back to first 30 playlist tracks from HTML page.");
        
        nlohmann::json json = GetPageJson("playlist", id);
        if (json.empty() || json.is_null()) return PlaylistTracks();
        
        return ParsePlaylist(json);
    }

    // Get playlist tracks in blocks of 100 until we get all the tracks
    nlohmann::json json;
    unsigned int totalTracks = 1;
    unsigned int retrievedTracks = 0;
    bool retriedAuth = false;

    while (retrievedTracks < totalTracks) {
        if (NetworkRequest::IsShuttingDown() || NetworkRequest::GetCancelGeneration() != startGen)
            return PlaylistTracks();

        WaitForRateLimit();

        if (NetworkRequest::IsShuttingDown() || NetworkRequest::GetCancelGeneration() != startGen)
            return PlaylistTracks();

        NetworkRequest request;
        request.Url = "https://api-partner.spotify.com/pathfinder/v2/query";
        request.SetHeader("User-Agent", USER_AGENT);
        request.SetHeader("Authorization", auth.Authorization);
        request.SetHeader("Client-Token", auth.ClientToken);

        nlohmann::json postData {
            {"variables", {
                {"uri", "spotify:playlist:" + id},
                {"limit", PLAYLIST_REQUEST_TRACK_LIMIT},
                {"offset", retrievedTracks}
            }},
            {"operationName", "queryPlaylist"},
            {"extensions", {
                {"persistedQuery", {
                    {"version", 1},
                    {"sha256Hash", auth.PlaylistQueryHash}
                }}
            }}
        };

        NetworkResponse response = request.Post(postData);
        if (response.HTTPCode == 401 && retrievedTracks == 0 && !retriedAuth) {
            retriedAuth = true;
            Logger::Warning("Spotify playlist query returned HTTP 401; refreshing auth tokens and retrying once.");
            {
                std::lock_guard<std::mutex> lock(_authMutex);
                _spotifyAuth = SpotifyAuth();
                _spotifyAuth = SpotifyAuthRetriever::GetAuth(GetRequest("playlist", id).Url);
                auth = _spotifyAuth;
            }
            if (auth.Authorization.empty())
                break;
            continue;
        }
        if (response.CurlCode != CURLE_OK || response.HTTPCode < 200 || response.HTTPCode >= 300 || response.Body.empty()) {
            Logger::Warning("Spotify playlist query failed at offset " + std::to_string(retrievedTracks) + ": " + response.GetErrorSummary());
            break;
        }

        nlohmann::json currentJson;
        try {
            currentJson = nlohmann::json::parse(response.Body);
        } catch (const std::exception& e) {
            Logger::Warning("Failed to parse Spotify playlist response: " + std::string(e.what()));
            break;
        }

        if (!currentJson.contains("data") || !currentJson["data"].is_object() ||
            !currentJson["data"].contains("playlistV2") || !currentJson["data"]["playlistV2"].is_object() ||
            !currentJson["data"]["playlistV2"].contains("content") || !currentJson["data"]["playlistV2"]["content"].is_object()) {
            Logger::Warning("Spotify playlist response is missing expected playlistV2.content data");
            break;
        }

        const nlohmann::json& currentContent = currentJson["data"]["playlistV2"]["content"];
        if (!currentContent.contains("items") || !currentContent["items"].is_array()) {
            Logger::Warning("Spotify playlist response is missing content.items array");
            break;
        }

        if (json.empty()) {
            json = currentJson;
            totalTracks = (currentContent.contains("totalCount") && currentContent["totalCount"].is_number()) ? currentContent["totalCount"].get<unsigned int>() : 0u;
            retrievedTracks = json["data"]["playlistV2"]["content"]["items"].size();
            if (retrievedTracks == 0)
                break;
            continue;
        }
        
        const nlohmann::json& newItems = currentContent["items"];
        if (newItems.empty())
            break;

        // Add new tracks to json
        JsonUtils::ExtendArray(json["data"]["playlistV2"]["content"]["items"], newItems);
        retrievedTracks = json["data"]["playlistV2"]["content"]["items"].size();
    }

    // Fallback to page JSON if authenticated request returned nothing
    if (json.empty()) {
        Logger::Warning("Spotify playlist query returned no data; falling back to first 30 playlist tracks from HTML page.");
        nlohmann::json pageJson = GetPageJson("playlist", id);
        if (pageJson.empty() || pageJson.is_null()) return PlaylistTracks();
        return ParsePlaylist(pageJson);
    }

    return ParsePlaylist(json);
}

TrackData SpotifyAPI::ParseTrackV3(const nlohmann::json& json)
{
    if (!json.is_object())
        return TrackData(EPlatform::Unknown);

    std::string uri = GetStringValue(json, "uri");
    if (uri.empty())
        return TrackData(EPlatform::Unknown);

    std::string entityType = "";
    if (json.contains("entityTypeTrait") && json["entityTypeTrait"].is_object())
        entityType = GetStringValue(json["entityTypeTrait"], "type");

    bool isEpisode = (entityType == "ENTITY_TYPE_EPISODE") || StringUtils::StartsWith(uri, "spotify:episode:");

    TrackData track(EPlatform::Spotify);
    track.Id = ExtractIdFromUri(uri);
    if (!track.Id.empty())
        track.Url = (isEpisode ? EPISODE_URL : TRACK_URL) + track.Id;

    // Identity (name, description, contributors, parent album/show)
    if (json.contains("identityTrait") && json["identityTrait"].is_object()) {
        const nlohmann::json& identity = json["identityTrait"];
        track.Name = GetStringValue(identity, "name");
        track.Description = GetStringValue(identity, "description");

        if (identity.contains("contributors") && identity["contributors"].is_object() &&
            identity["contributors"].contains("items") && identity["contributors"]["items"].is_array()) {
            track.Artists = ParseArtists(identity["contributors"]["items"]);
        }

        if (identity.contains("contentHierarchyParent") && identity["contentHierarchyParent"].is_object()) {
            const nlohmann::json& parent = identity["contentHierarchyParent"];
            AlbumData album(EPlatform::Spotify);
            album.Id = ExtractIdFromUri(GetStringValue(parent, "uri"));
            if (!album.Id.empty())
                album.Url = ALBUM_URL + album.Id;

            if (parent.contains("identityTrait") && parent["identityTrait"].is_object()) {
                album.Name = GetStringValue(parent["identityTrait"], "name");
                album.Description = GetStringValue(parent["identityTrait"], "description");
            } else {
                album.Name = GetStringValue(parent, "name");
            }

            if (parent.contains("entityTypeTrait") && parent["entityTypeTrait"].is_object()) {
                std::string parentType = GetStringValue(parent["entityTypeTrait"], "type");
                if (parentType == "SINGLE")
                    album.Type = EAlbumType::Single;
                else if (parentType == "COMPILATION")
                    album.Type = EAlbumType::Compilation;
            }

            track.Album = album;
        }
    }

    if (track.Name.empty())
        return TrackData(EPlatform::Unknown);

    // Consumption experience (duration, explicit rating)
    if (json.contains("consumptionExperienceTrait") && json["consumptionExperienceTrait"].is_object()) {
        const nlohmann::json& consumption = json["consumptionExperienceTrait"];

        if (consumption.contains("contentRatings") && consumption["contentRatings"].is_array()) {
            for (const nlohmann::json& rating : consumption["contentRatings"]) {
                if (rating.is_string()) {
                    if (StringUtils::Contains(rating.get<std::string>(), "EXPLICIT")) {
                        track.Explicit = true;
                        break;
                    }
                } else if (rating.is_object() && GetStringValue(rating, "label") == "EXPLICIT") {
                    track.Explicit = true;
                    break;
                }
            }
        }

        if (consumption.contains("duration") && consumption["duration"].is_object()) {
            const nlohmann::json& duration = consumption["duration"];
            if (duration.contains("totalMilliseconds") && duration["totalMilliseconds"].is_number())
                track.SetDuration(duration["totalMilliseconds"].get<unsigned int>());
            else if (duration.contains("milliseconds") && duration["milliseconds"].is_number())
                track.SetDuration(duration["milliseconds"].get<unsigned int>());
            else if (duration.contains("seconds") && duration["seconds"].is_number())
                track.SetDuration(duration["seconds"].get<unsigned int>() * 1000);
        }
    }

    // Cover art
    if (json.contains("visualIdentityTrait") && json["visualIdentityTrait"].is_object()) {
        const nlohmann::json& visual = json["visualIdentityTrait"];
        if (visual.contains("squareCoverImage") && visual["squareCoverImage"].is_object()) {
            const nlohmann::json& square = visual["squareCoverImage"];
            if (square.contains("image") && square["image"].is_object() &&
                square["image"].contains("data") && square["image"]["data"].is_object() &&
                square["image"]["data"].contains("sources") && square["image"]["data"]["sources"].is_array()) {
                track.Album.ImageUrl = GetLargestImageUrl(square["image"]["data"]["sources"]);
            }
        }
    }

    // Optional typedEntity metadata (disc/track numbers if present)
    if (json.contains("typedEntity") && json["typedEntity"].is_object() &&
        json["typedEntity"].contains("data") && json["typedEntity"]["data"].is_object()) {
        const nlohmann::json& typedData = json["typedEntity"]["data"];
        if (typedData.contains("discNumber") && typedData["discNumber"].is_number())
            track.DiscNumber = typedData["discNumber"].get<unsigned int>();
        if (typedData.contains("trackNumber") && typedData["trackNumber"].is_number())
            track.TrackNumber = typedData["trackNumber"].get<unsigned int>();
    }

    if (track.Album.Artists.empty() && !track.Artists.empty())
        track.Album.Artists.push_back(track.GetMainArtist());

    track.PlaylistTrackNumber = 0;

    return track;
}

TrackData SpotifyAPI::ParseTrack(nlohmann::json json)
{
    if (!json.is_object())
        return TrackData(EPlatform::Unknown);

    if (json.contains("itemV3")) {
        if (json["itemV3"].is_object() && json["itemV3"].contains("data"))
            return ParseTrackV3(json["itemV3"]["data"]);
        return TrackData(EPlatform::Unknown);
    }

    if (json.contains("identityTrait") && !json.contains("name"))
        return ParseTrackV3(json);

    if (json.contains("track") && json["track"].is_object()) {
        json = json["track"];
    } else if (json.contains("itemV2")) {
        if (!json["itemV2"].is_object() || !json["itemV2"].contains("data") || !json["itemV2"]["data"].is_object())
            return TrackData(EPlatform::Unknown);
        json = json["itemV2"]["data"];
    }

    std::string uri = GetStringValue(json, "uri");
    if (uri.empty())
        return TrackData(EPlatform::Unknown);

    bool isEpisode = json.contains("showOrAudiobook");

    TrackData track(EPlatform::Spotify);
    track.Id = ExtractIdFromUri(uri);
    track.Url = (isEpisode ? EPISODE_URL : TRACK_URL) + track.Id;
    track.Name = GetStringValue(json, "name");
    if (track.Name.empty())
        return TrackData(EPlatform::Unknown);

    track.Description = GetStringValue(json, "description");
    if (json.contains("contentRating") && json["contentRating"].is_object())
        track.Explicit = GetStringValue(json["contentRating"], "label") == "EXPLICIT";
    if (json.contains("discNumber") && json["discNumber"].is_number())
        track.DiscNumber = json["discNumber"].get<unsigned int>();
    if (json.contains("trackNumber") && json["trackNumber"].is_number())
        track.TrackNumber = json["trackNumber"].get<unsigned int>();
    track.PlaylistTrackNumber = 0;
    if (json.contains("duration") && json["duration"].is_object() &&
        json["duration"].contains("totalMilliseconds") && json["duration"]["totalMilliseconds"].is_number()) {
        track.SetDuration(json["duration"]["totalMilliseconds"].get<unsigned int>());
    }

    // Artists
    if (json.contains("firstArtist") && json["firstArtist"].is_object() && json["firstArtist"].contains("items")) {
        nlohmann::json artistsJson = json["firstArtist"]["items"];
        if (json.contains("otherArtists") && json["otherArtists"].is_object() && json["otherArtists"].contains("items"))
            JsonUtils::ExtendArray(artistsJson, json["otherArtists"]["items"]);
        track.Artists = ParseArtists(artistsJson);
    } else if (json.contains("artists") && json["artists"].is_object() && json["artists"].contains("items")) {
        track.Artists = ParseArtists(json["artists"]["items"]);
    }

    // Album
    nlohmann::json albumJson;
    if (json.contains("albumOfTrack") && json["albumOfTrack"].is_object())
        albumJson = json["albumOfTrack"];
    else if (isEpisode && json["showOrAudiobook"].is_object() && json["showOrAudiobook"].contains("data") && json["showOrAudiobook"]["data"].is_object())
        albumJson = json["showOrAudiobook"]["data"];
    if (!albumJson.empty()) {
        track.Album = ParseAlbum(albumJson).Data;
        
        if (track.Album.Artists.empty() && !track.Artists.empty()) {
            ArtistData firstTrackArtist = track.GetMainArtist();
            track.Album.Artists.push_back(firstTrackArtist);
        }
        
        if (isEpisode && !track.Album.Artists.empty())
            track.Artists = std::vector<ArtistData> { track.Album.Artists };

        track.ReleaseDate = track.Album.ReleaseDate;
        track.ReleaseYear = track.Album.ReleaseYear;
    }

    // Release date
    if (json.contains("releaseDate") && json["releaseDate"].is_object()) {
        nlohmann::json dateJson = json["releaseDate"];
        if (dateJson.contains("year") && dateJson["year"].is_number()) {
            track.ReleaseYear = std::to_string(dateJson["year"].get<int>());
            track.ReleaseDate = track.ReleaseYear;
            if (dateJson.contains("month") && dateJson["month"].is_number()) track.ReleaseDate += "-" + std::to_string(dateJson["month"].get<int>());
            if (dateJson.contains("day") && dateJson["day"].is_number())     track.ReleaseDate += "-" + std::to_string(dateJson["day"].get<int>());

            if (track.Album.ReleaseDate == "") {
                track.Album.ReleaseDate = track.ReleaseDate;
                track.Album.ReleaseYear = StringUtils::Split(track.ReleaseDate, "-")[0];
            }
        }
    }

    return track;
}

std::vector<TrackData> SpotifyAPI::ParseTracks(const nlohmann::json& json)
{
    std::vector<TrackData> tracks;
    if (!json.is_array()) return tracks;

    for (const nlohmann::json& trackJson : json) {
        try {
            TrackData track = ParseTrack(trackJson);
            if (track.Platform == EPlatform::Unknown)
                continue;
            tracks.push_back(track);
        } catch (const std::exception& e) {
            Logger::Warning("Skipping unparseable Spotify track entry: " + std::string(e.what()));
        }
    }

    return tracks;
}

ArtistData SpotifyAPI::ParseArtist(const nlohmann::json& json)
{
    ArtistData artist(EPlatform::Spotify);
    if (!json.is_object())
        return artist;

    artist.Id = ExtractIdFromUri(GetStringValue(json, "uri"));
    if (!artist.Id.empty())
        artist.Url = ARTIST_URL + artist.Id;

    if (json.contains("profile") && json["profile"].is_object())
        artist.Name = GetStringValue(json["profile"], "name");
    else
        artist.Name = GetStringValue(json, "name");

    return artist;
}

std::vector<ArtistData> SpotifyAPI::ParseArtists(const nlohmann::json& json)
{
    std::vector<ArtistData> artists;
    if (!json.is_array()) return artists;

    for (const nlohmann::json& artistJson : json) {
        ArtistData artist = ParseArtist(artistJson);
        if (!artist.Name.empty() || !artist.Id.empty())
            artists.push_back(artist);
    }

    return artists;
}

AlbumTracks SpotifyAPI::ParseAlbum(const nlohmann::json& json)
{
    AlbumTracks albumTracks;
    if (!json.is_object())
        return albumTracks;

    AlbumData album(EPlatform::Spotify);
    album.Id = ExtractIdFromUri(GetStringValue(json, "uri"));
    if (!album.Id.empty())
        album.Url = ALBUM_URL + album.Id;
    album.Name = GetStringValue(json, "name");
    album.Description = GetStringValue(json, "description");
    
    // Type
    album.Type = EAlbumType::Album;
    std::string albumType = GetStringValue(json, "type");
    if      (albumType == "SINGLE")      album.Type = EAlbumType::Single;
    else if (albumType == "COMPILATION") album.Type = EAlbumType::Compilation;

    // Cover Art
    if (json.contains("coverArt") && json["coverArt"].is_object() && json["coverArt"].contains("sources"))
        album.ImageUrl = GetLargestImageUrl(json["coverArt"]["sources"]);

    // Release Date
    if (json.contains("date") && json["date"].is_object()) {
        nlohmann::json dateJson = json["date"];
        if (dateJson.contains("year") && dateJson["year"].is_number()) {
            album.ReleaseYear = std::to_string(dateJson["year"].get<int>());
            album.ReleaseDate = album.ReleaseYear;
            if (dateJson.contains("month") && dateJson["month"].is_number()) album.ReleaseDate += "-" + std::to_string(dateJson["month"].get<int>());
            if (dateJson.contains("day") && dateJson["day"].is_number())     album.ReleaseDate += "-" + std::to_string(dateJson["day"].get<int>());
        }
    }

    // Main Artist
    if (json.contains("artists") && json["artists"].is_object() &&
        json["artists"].contains("items") && json["artists"]["items"].is_array() &&
        !json["artists"]["items"].empty()) {
        album.SetMainArtist(ParseArtist(json["artists"]["items"][0]));
    } else if (json.contains("publisher") && json["publisher"].is_object()) {
        ArtistData publisher(EPlatform::Spotify);
        publisher.Name = GetStringValue(json["publisher"], "name");
        album.SetMainArtist(publisher);
    }

    // Tracks
    nlohmann::json tracksJson;
    if      (json.contains("tracks") && json["tracks"].is_object())     tracksJson = json["tracks"];
    else if (json.contains("tracksV2") && json["tracksV2"].is_object()) tracksJson = json["tracksV2"];
    if (!tracksJson.empty() && tracksJson.contains("items") && tracksJson["items"].is_array()) {
        tracksJson = tracksJson["items"];
        album.TotalTracks = tracksJson.size();
        albumTracks.Tracks = ParseTracks(tracksJson);

        // Add album & release date
        for (TrackData& track : albumTracks.Tracks) {
            track.Album = album;

            if (track.ReleaseDate == "") {
                track.ReleaseDate = album.ReleaseDate;
                track.ReleaseYear = album.ReleaseYear;
            }
        }
    }

    albumTracks.Data = album;

    return albumTracks;
}

PlaylistTracks SpotifyAPI::ParsePlaylist(const nlohmann::json& json)
{
    PlaylistTracks playlistTracks;
    if (!json.is_object())
        return playlistTracks;

    const nlohmann::json& playlistJson =
        (json.contains("data") && json["data"].is_object() && json["data"].contains("playlistV2") && json["data"]["playlistV2"].is_object())
        ? json["data"]["playlistV2"]
        : json;

    PlaylistData playlist(EPlatform::Spotify);
    playlist.Id = GetStringValue(playlistJson, "id");
    if (playlist.Id.empty())
        playlist.Id = ExtractIdFromUri(GetStringValue(playlistJson, "uri"));
    if (!playlist.Id.empty())
        playlist.Url = PLAYLIST_URL + playlist.Id;
    playlist.Name = GetStringValue(playlistJson, "name");
    playlist.Description = GetStringValue(playlistJson, "description");

    if (playlistJson.contains("images") && playlistJson["images"].is_object() &&
        playlistJson["images"].contains("items") && playlistJson["images"]["items"].is_array() &&
        !playlistJson["images"]["items"].empty() &&
        playlistJson["images"]["items"][0].is_object() &&
        playlistJson["images"]["items"][0].contains("sources")) {
        playlist.ImageUrl = GetLargestImageUrl(playlistJson["images"]["items"][0]["sources"]);
    }

    // Owner
    if (playlistJson.contains("ownerV2") && playlistJson["ownerV2"].is_object() &&
        playlistJson["ownerV2"].contains("data") && playlistJson["ownerV2"]["data"].is_object()) {
        const nlohmann::json& ownerJson = playlistJson["ownerV2"]["data"];
        ArtistData owner(EPlatform::Spotify);
        owner.Id = GetStringValue(ownerJson, "username");
        if (!owner.Id.empty())
            owner.Url = USER_URL + owner.Id;
        owner.Name = GetStringValue(ownerJson, "name");
        playlist.Owner = owner;
    }

    // Tracks
    std::vector<TrackData> tracks;
    if (playlistJson.contains("content") && playlistJson["content"].is_object()) {
        const nlohmann::json& contentJson = playlistJson["content"];
        if (contentJson.contains("totalCount") && contentJson["totalCount"].is_number())
            playlist.TotalTracks = contentJson["totalCount"].get<unsigned int>();

        if (contentJson.contains("items") && contentJson["items"].is_array())
            tracks = ParseTracks(contentJson["items"]);
    }

    for (int i = 0; i < tracks.size(); i++) {
        tracks[i].PlaylistTrackNumber = i + 1;
    }

    playlistTracks.Data = playlist;
    playlistTracks.Tracks = tracks;

    return playlistTracks;
}

std::string SpotifyAPI::GetLargestImageUrl(const nlohmann::json& json)
{
    std::string imageUrl = "";
    if (!json.is_array())
        return imageUrl;

    unsigned int highestResolution = 0;
    for (const nlohmann::json& coverArtDetails : json) {
        if (!coverArtDetails.is_object())
            continue;

        std::string url = GetStringValue(coverArtDetails, "url");
        if (url.empty())
            continue;

        unsigned int resolution = 0;
        if (coverArtDetails.contains("width") && coverArtDetails["width"].is_number())
            resolution = coverArtDetails["width"].get<unsigned int>();
        else if (coverArtDetails.contains("maxWidth") && coverArtDetails["maxWidth"].is_number())
            resolution = coverArtDetails["maxWidth"].get<unsigned int>();

        if (resolution < highestResolution)
            continue;
        
        highestResolution = resolution;
        imageUrl = url;
    }

    return imageUrl;
}

std::string SpotifyAPI::ExtractIdFromUri(const std::string& uri)
{
    if (uri.empty())
        return "";

    std::vector<std::string> parts = StringUtils::Split(uri, ":");
    if (parts.empty())
        return "";

    return parts.back();
}

std::string SpotifyAPI::GetStringValue(const nlohmann::json& json, const std::string& key, const std::string& defaultValue)
{
    if (!json.is_object() || !json.contains(key) || !json[key].is_string())
        return defaultValue;

    return json[key].get<std::string>();
}
