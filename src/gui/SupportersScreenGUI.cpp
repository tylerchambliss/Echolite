#include "SupportersScreenGUI.h"

#include <QCoreApplication>
#include <QPointer>

SupportersScreenGUI::SupportersScreenGUI(QObject* parent) : QObject(parent) {}

QList<SupporterSection> SupportersScreenGUI::GetSupporterSections()
{
    return _supporterSections;
}

void SupportersScreenGUI::UpdateSupporters()
{
    SetFailedToGetSupporters(false);
    SetLoadingSupporters(true);

    QPointer<SupportersScreenGUI> self(this);
    std::thread([self]() {
        if (NetworkRequest::IsShuttingDown() || !self)
            return;

        NetworkRequest request;
        request.Url = SUPPORTERS_URL;
        NetworkResponse response = request.Get();

        if (NetworkRequest::IsShuttingDown() || !self)
            return;

        nlohmann::json json;
        bool parsedOnline = false;
        if (response.CurlCode == CURLE_OK && response.HTTPCode >= 200 && response.HTTPCode < 300 && !response.Body.empty()) {
            try {
                nlohmann::json parsed = nlohmann::json::parse(response.Body);
                if (parsed.is_object()) {
                    json = std::move(parsed);
                    parsedOnline = true;
                    self->UpdateSupportersCache(json);
                }
            } catch (const std::exception& e) {
                Logger::Warning("Failed to parse supporters JSON: " + std::string(e.what()));
            }
        } else {
            Logger::Warning("Failed to get supporters, using cache: " + std::string(curl_easy_strerror(response.CurlCode)));
        }

        if (!parsedOnline) {
            json = self->LoadSupportersCache();
        }

        if (NetworkRequest::IsShuttingDown() || !self)
            return;
        
        QList<SupporterSection> supporterSections;

        // Monthly supporters
        if (json.is_object() && json.contains("current_supporters") && json["current_supporters"].is_object()) {
        nlohmann::json currentSupportersJson = json["current_supporters"];
        for (auto it : currentSupportersJson.items()) {
            if (!it.value().is_array())
                continue;
            QList<Supporter> supporters;
            for (const nlohmann::json& supporterJson : it.value()) {
                if (!supporterJson.is_object())
                    continue;
                QDate qDate = QDate::fromString(QString::fromStdString(supporterJson.value("start_date", "")), "yyyy-MM-dd");
                int daysSince = qDate.daysTo(QDate::currentDate());

                QString timeString = "";
                if (daysSince < 31) {
                    timeString = "For " + QString::number(daysSince) + " day" + (daysSince == 1 ? "" : "s");
                } else if (daysSince < 365) {
                    int monthsSince = std::floor(daysSince / 30.44);
                    timeString = "For " + QString::number(monthsSince) + " month" + (monthsSince == 1 ? "" : "s");
                } else {
                    int yearsSince = std::floor(daysSince / 365.0);
                    timeString = "For " + QString::number(yearsSince) + " year" + (yearsSince == 1 ? "" : "s");
                }

                Supporter supporter;
                supporter.Name = QString::fromStdString(supporterJson.value("name", ""));
                supporter.TimeString = timeString;
                
                supporters.push_front(supporter);
            }

            SupporterSection section;
            section.Title = QString::fromStdString(it.key()) + "s";
            section.Supporters = supporters;
            supporterSections.push_back(section);
        }
        }

        // One time supporters
        if (json.is_object() && json.contains("one_time") && json["one_time"].is_array()) {
        nlohmann::json oneTimeSupportersJson = json["one_time"];
        QList<Supporter> oneTimeSupporters;
        for (const nlohmann::json& supporterJson : oneTimeSupportersJson) {
            if (!supporterJson.is_object())
                continue;
            QDate qDate = QDate::fromString(QString::fromStdString(supporterJson.value("date", "")), "yyyy-MM-dd");
            int daysSince = qDate.daysTo(QDate::currentDate());

            QString timeString = "";
            if (daysSince < 31) {
                timeString = QString::number(daysSince) + " day" + (daysSince == 1 ? "" : "s") + " ago";
            } else if (daysSince < 365) {
                int monthsSince = std::floor(daysSince / 30.44);
                timeString = QString::number(monthsSince) + " month" + (monthsSince == 1 ? "" : "s") + " ago";
            } else {
                int yearsSince = std::floor(daysSince / 365.0);
                timeString = QString::number(yearsSince) + " year" + (yearsSince == 1 ? "" : "s") + " ago";
            }

            Supporter supporter;
            supporter.Name = QString::fromStdString(supporterJson.value("name", ""));
            supporter.TimeString = timeString;

            oneTimeSupporters.push_front(supporter);
        }

        SupporterSection oneTimeSupportersSection;
        oneTimeSupportersSection.Title = "One Time Donators";
        oneTimeSupportersSection.Supporters = oneTimeSupporters;
        supporterSections.push_back(oneTimeSupportersSection);
        }

        if (NetworkRequest::IsShuttingDown() || !self)
            return;

        QMetaObject::invokeMethod(self, [self, supporterSections]() {
            if (!self)
                return;

            self->SetLoadingSupporters(false);

            if (supporterSections.size() == 0) {
                self->SetFailedToGetSupporters(true);
            } else {
                self->_supporterSections = supporterSections;
                emit self->SupporterSectionsChanged();
            }
        }, Qt::QueuedConnection);

    }).detach();
}

void SupportersScreenGUI::UpdateSupportersCache(const nlohmann::json& json)
{
    std::filesystem::path filePath = GetSupportersCachePath();
    if (filePath.empty()) {
        Logger::Warning("Could not load notices cache, the file path was not found");
        return;
    }

    std::ofstream file(filePath);
    std::string contents = json.dump(4);
    file << contents;
    file.close();
}

nlohmann::json SupportersScreenGUI::LoadSupportersCache()
{
    std::filesystem::path filePath = GetSupportersCachePath();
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

    try {
        return nlohmann::json::parse(contents);
    } catch (const std::exception& e) {
        Logger::Warning("Could not parse supporters cache json: " + std::string(e.what()));
        return {};
    }
}

std::filesystem::path SupportersScreenGUI::GetSupportersCachePath()
{
    if (!_supportersFilePathCache.empty())
        return _supportersFilePathCache;

    std::filesystem::path cachePath = Paths::GetCacheDir();
    if (cachePath.empty())
        return "";

    _supportersFilePathCache = cachePath / CACHE_FILE_NAME;
    return _supportersFilePathCache;
}