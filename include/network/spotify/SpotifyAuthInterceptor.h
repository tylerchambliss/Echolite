#ifndef SPOTIFYAUTHINTERCEPTOR_H
#define SPOTIFYAUTHINTERCEPTOR_H

#include <QtWebEngineCore>

#include <mutex>
#include <string>

class SpotifyAuthInterceptor : public QWebEngineUrlRequestInterceptor
{
    Q_OBJECT

    public:
        bool CopyValues(std::string& authorization, std::string& clientToken, std::string& mobileJsUrl, std::string& playlistQueryHash);
        void interceptRequest(QWebEngineUrlRequestInfo &info) override;
    signals:
        void ValuesRetrieved();
    private:
        std::mutex _mutex;
        std::string _authorization = "";
        std::string _clientToken = "";
        std::string _mobileJsUrl = "";
        std::string _playlistQueryHash = "";
        bool _foundAll = false;
};

#endif
