#ifndef SPOTIFYAUTHRETRIEVER_H
#define SPOTIFYAUTHRETRIEVER_H

#include "Logger.h"
#include "SpotifyAuth.h"
#include "SpotifyAuthInterceptor.h"
#include "NetworkRequest.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QMetaObject>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QtWebEngineCore>

#include <iostream>
#include <memory>
#include <regex>

class SpotifyAuthRetriever
{
    public:
        static SpotifyAuth GetAuth(const std::string& url);
    private:
        static inline const std::string USER_AGENT = "Mozilla/5.0 (Linux; Android 14) Mobile";
        static inline const std::string PLAYLIST_QUERY_REGEX = "\"queryPlaylist\",\"query\",\"(.*?)\"";
        static inline const unsigned int TIMEOUT_MS = 30000;
};

#endif
