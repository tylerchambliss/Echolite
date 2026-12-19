#include "SpotifyAuthInterceptor.h"

#include <QUrl>
#include <QUrlQuery>
#include <QRegularExpression>

bool SpotifyAuthInterceptor::CopyValues(std::string& authorization, std::string& clientToken, std::string& mobileJsUrl, std::string& playlistQueryHash)
{
    std::lock_guard<std::mutex> lock(_mutex);
    authorization = _authorization;
    clientToken = _clientToken;
    mobileJsUrl = _mobileJsUrl;
    playlistQueryHash = _playlistQueryHash;
    return _foundAll;
}

void SpotifyAuthInterceptor::interceptRequest(QWebEngineUrlRequestInfo &info)
{
    bool shouldEmit = false;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (_foundAll)
            return;

        const QUrl url = info.requestUrl();
        const QString requestUrl = url.toString();
        const QString urlNoQuery = url.toString(QUrl::RemoveQuery | QUrl::RemoveFragment);

        if (requestUrl.contains("api-partner.spotify.com", Qt::CaseInsensitive)) {
            const QHash<QByteArray, QByteArray> httpHeaders = info.httpHeaders();
            for (auto it = httpHeaders.constBegin(); it != httpHeaders.constEnd(); ++it) {
                QByteArray keyLower = it.key().toLower();
                if (keyLower == "authorization" && _authorization.empty() && !it.value().isEmpty())
                    _authorization = it.value().toStdString();
                else if (keyLower == "client-token" && _clientToken.empty() && !it.value().isEmpty())
                    _clientToken = it.value().toStdString();
            }

            if (_playlistQueryHash.empty() && requestUrl.contains("pathfinder/v2/query", Qt::CaseInsensitive)) {
                QUrlQuery query(url);
                if (query.queryItemValue("operationName") == "queryPlaylist") {
                    QString extensions = QUrl::fromPercentEncoding(query.queryItemValue("extensions", QUrl::FullyEncoded).toUtf8());
                    static const QRegularExpression hashRegex(QStringLiteral("\"sha256Hash\"\\s*:\\s*\"([0-9a-fA-F]+)\""));
                    QRegularExpressionMatch match = hashRegex.match(extensions);
                    if (match.hasMatch())
                        _playlistQueryHash = match.captured(1).toStdString();
                }
            }
        }

        // Only capture the JS bundle (Spotify also loads mobile-web-player.<hash>.css which previously matched first!)
        if (_mobileJsUrl.empty() &&
            urlNoQuery.contains("open.spotifycdn.com/cdn/build/mobile-web-player/mobile-web-player.", Qt::CaseInsensitive) &&
            urlNoQuery.endsWith(".js", Qt::CaseInsensitive)) {
            _mobileJsUrl = requestUrl.toStdString();
        }

        if (!_authorization.empty() &&
            !_clientToken.empty() &&
            (!_playlistQueryHash.empty() || !_mobileJsUrl.empty())) {
            _foundAll = true;
            shouldEmit = true;
        }
    }

    if (shouldEmit)
        emit ValuesRetrieved();
}
