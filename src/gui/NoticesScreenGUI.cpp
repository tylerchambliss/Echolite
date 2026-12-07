#include "NoticesScreenGUI.h"

#include <QCoreApplication>
#include <QPointer>

NoticesScreenGUI::NoticesScreenGUI(QObject* parent) : QObject(parent)
{
    if (Config::AutoCheckForNotices)
        UpdateNotices();
}

Q_INVOKABLE void NoticesScreenGUI::SelectNotice(const int& index)
{
    _selectedNoticeIndex = index;
    emit SelectedNoticeChanged();
}

QList<Notice*> NoticesScreenGUI::GetNotices()
{
    return _notices;
}

Notice* NoticesScreenGUI::GetSelectedNotice()
{
    if (_notices.size() <= _selectedNoticeIndex)
        return nullptr;

    return _notices[_selectedNoticeIndex];
}

void NoticesScreenGUI::UpdateNotices()
{
    SetFailedToGetNotices(false);
    SetLoadingNotices(true);

    QPointer<NoticesScreenGUI> self(this);
    std::thread([self]() {
        if (NetworkRequest::IsShuttingDown() || !self)
            return;

        NetworkRequest request;
        request.Url = NOTICES_URL;
        NetworkResponse response = request.Get();

        if (NetworkRequest::IsShuttingDown() || !self)
            return;

        nlohmann::json noticesCache = self->LoadNoticesCache();

        nlohmann::json json;
        bool parsedOnline = false;
        if (response.CurlCode == CURLE_OK && response.HTTPCode >= 200 && response.HTTPCode < 300 && !response.Body.empty()) {
            try {
                nlohmann::json parsed = nlohmann::json::parse(response.Body);
                if (parsed.is_array()) {
                    json = std::move(parsed);
                    parsedOnline = true;
                    self->UpdateNoticesCache(json);
                }
            } catch (const std::exception& e) {
                Logger::Warning("Failed to parse notices JSON: " + std::string(e.what()));
            }
        } else {
            Logger::Warning("Failed to get notices, using cache: " + std::string(curl_easy_strerror(response.CurlCode)));
        }

        if (!parsedOnline) {
            json = noticesCache;
        }

        if (NetworkRequest::IsShuttingDown() || !self)
            return;

        QMetaObject::invokeMethod(self, [self, json, noticesCache]() {
            if (!self)
                return;
            // Must make the notices on the main thread

            // Mark any new notices
            // Dont mark new notices if this is the first time opening the app
            int noticesDifference = 0;
            if (noticesCache.size() != 0)
                noticesDifference = json.size() - noticesCache.size();
                
            self->SetNewNoticeAvailable(noticesDifference > 0);

            QList<Notice*> notices;
            if (json.is_array()) {
                for (int i = 0; i < static_cast<int>(json.size()); i++) {
                    const nlohmann::json& noticeJson = json[i];
                    if (!noticeJson.is_object())
                        continue;

                    Notice* notice = new Notice(self);
                    notice->Index = i;
                    notice->ReleaseDate = QString::fromStdString(noticeJson.value("release_date", ""));
                    notice->Title = QString::fromStdString(noticeJson.value("title", ""));
                    notice->Content = QString::fromStdString(noticeJson.value("content", ""));
                    notice->SetIsNew(noticesDifference > 0);

                    QObject::connect(notice, &Notice::IsNewChanged, self, &NoticesScreenGUI::AnyNoticeIsNewChanged);

                    notices.push_back(notice);

                    if (noticesDifference > 0)
                        noticesDifference--;
                }
            }

            self->SetLoadingNotices(false);

            if (notices.size() == 0) {
                self->SetFailedToGetNotices(true);
            } else {
                self->_notices = notices;
                self->SelectNotice(self->_selectedNoticeIndex);
                emit self->NoticesChanged();
            }
        }, Qt::QueuedConnection);
    }).detach();

    emit NoticesChanged();
}

void NoticesScreenGUI::UpdateNoticesCache(const nlohmann::json& json)
{
    std::filesystem::path filePath = GetNoticesCachePath();
    if (filePath.empty()) {
        Logger::Warning("Could not load notices cache, the file path was not found");
        return;
    }

    std::ofstream file(filePath);
    std::string contents = json.dump(4);
    file << contents;
    file.close();
}

nlohmann::json NoticesScreenGUI::LoadNoticesCache()
{
    std::filesystem::path filePath = GetNoticesCachePath();
    if (filePath.empty()) {
        Logger::Warning("Could not load notices cache, the file path was not found");
        return {};
    }

    std::ifstream file(filePath);
    if (!file.is_open()) {
        Logger::Warning("Could not open notices cache file at " + FileUtils::PathToUtf8(filePath));
        return {};
    }

    std::string contents = std::string((std::istreambuf_iterator<char>(file)), (std::istreambuf_iterator<char>()));
    file.close();

    if (contents.empty())
        return {};

    nlohmann::json json;
    try {
        json = nlohmann::json::parse(contents);
    } catch (const std::exception& e) {
        Logger::Warning("Could not parse notices cache json: " + std::string(e.what()));
        return {};
    }

    if (!json.is_array()) {
        Logger::Warning("Could not read notices json");
        return {};
    }

    return json;
}

std::filesystem::path NoticesScreenGUI::GetNoticesCachePath()
{
    if (!_noticesFilePathCache.empty())
        return _noticesFilePathCache;

    std::filesystem::path cachePath = Paths::GetCacheDir();
    if (cachePath.empty())
        return "";

    _noticesFilePathCache = cachePath / CACHE_FILE_NAME;
    return _noticesFilePathCache;
}

void NoticesScreenGUI::AnyNoticeIsNewChanged()
{
    for (Notice* notice : _notices) {
        if (notice->GetIsNew()){
            SetNewNoticeAvailable(true);
            return;
        }
    }

    SetNewNoticeAvailable(false);
}