#include "GitHubAPI.h"

NetworkRequest GitHubAPI::GetRequest(const std::string& endpoint)
{
    NetworkRequest request;
    request.Url = "https://api.github.com/" + endpoint;
    request.SetHeader("User-Agent", "tylerchambliss/Echolite");
    request.SetHeader("Content-Type", "application/json");

    return request;
}

GitHubRelease GitHubAPI::ParseReleaseJson(const nlohmann::json& releaseJson)
{
    GitHubRelease release;
    if (releaseJson.contains("tag_name") && releaseJson["tag_name"].is_string())
        release.TagName = releaseJson["tag_name"].get<std::string>();

    if (releaseJson.contains("name") && releaseJson["name"].is_string() && !releaseJson["name"].get<std::string>().empty())
        release.Name = releaseJson["name"].get<std::string>();
    else
        release.Name = release.TagName;

    if (releaseJson.contains("body") && releaseJson["body"].is_string())
        release.Body = releaseJson["body"].get<std::string>();

    if (releaseJson.contains("html_url") && releaseJson["html_url"].is_string())
        release.HtmlUrl = releaseJson["html_url"].get<std::string>();

    if (releaseJson.contains("assets") && releaseJson["assets"].is_array()) {
        for (const nlohmann::json& assetJson : releaseJson["assets"]) {
            if (!assetJson.is_object())
                continue;

            GitHubAsset asset;
            if (assetJson.contains("name") && assetJson["name"].is_string())
                asset.Name = assetJson["name"].get<std::string>();
            if (assetJson.contains("browser_download_url") && assetJson["browser_download_url"].is_string())
                asset.DownloadUrl = assetJson["browser_download_url"].get<std::string>();
            if (assetJson.contains("size") && assetJson["size"].is_number_unsigned())
                asset.Size = assetJson["size"].get<uint64_t>();
            else if (assetJson.contains("size") && assetJson["size"].is_number_integer() && assetJson["size"].get<int64_t>() > 0)
                asset.Size = static_cast<uint64_t>(assetJson["size"].get<int64_t>());

            if (!asset.Name.empty() && !asset.DownloadUrl.empty())
                release.Assets.push_back(std::move(asset));
        }
    }

    return release;
}

std::string GitHubAPI::ExtractApiErrorMessage(const NetworkResponse& response)
{
    std::string summary = response.GetErrorSummary();
    if (!response.Body.empty()) {
        try {
            nlohmann::json errJson = nlohmann::json::parse(response.Body);
            if (errJson.is_object() && errJson.contains("message") && errJson["message"].is_string()) {
                summary += " - " + errJson["message"].get<std::string>();
            }
        } catch (...) {
            // Ignore JSON parse failure on non-JSON error body
        }
    }
    return summary;
}

std::string GitHubAPI::GetLatestTag(const std::string& repoOwner, const std::string& repoName)
{
    return GetRecentTag(repoOwner, repoName, 0);
}

std::string GitHubAPI::GetRecentTag(const std::string& repoOwner, const std::string& repoName, const int& index)
{
    NetworkRequest request = GetRequest("repos/" + repoOwner + "/" + repoName + "/tags");
    NetworkResponse response = request.Get();

    if (response.CurlCode != CURLE_OK || response.HTTPCode < 200 || response.HTTPCode >= 300) {
        Logger::Warning("Failed to get the latest version for " + repoOwner + "/" + repoName + ": " + ExtractApiErrorMessage(response));
        return "";
    }

    nlohmann::json responseJson;
    try {
        responseJson = nlohmann::json::parse(response.Body);
    } catch (const std::exception& e) {
        Logger::Warning("Failed to parse tags JSON for " + repoOwner + "/" + repoName + ": " + std::string(e.what()));
        return "";
    }

    if (!responseJson.is_array()) {
        Logger::Warning("Failed to get the latest version for " + repoOwner + "/" + repoName + ": " + responseJson.dump());
        return "";
    }

    if (index < 0 || static_cast<size_t>(index) >= responseJson.size() || !responseJson[index].is_object() ||
        !responseJson[index].contains("name") || !responseJson[index]["name"].is_string()) {
        return "";
    }

    return responseJson[index]["name"].get<std::string>();
}

std::optional<GitHubRelease> GitHubAPI::GetLatestRelease(const std::string& repoOwner, const std::string& repoName, std::string* errorOut)
{
    NetworkRequest request = GetRequest("repos/" + repoOwner + "/" + repoName + "/releases/latest");
    NetworkResponse response = request.Get();

    if (response.CurlCode != CURLE_OK || response.HTTPCode < 200 || response.HTTPCode >= 300) {
        std::string errMsg = "Failed to get latest release for " + repoOwner + "/" + repoName + ": " + ExtractApiErrorMessage(response);
        Logger::Warning(errMsg);
        if (errorOut) *errorOut = errMsg;
        return std::nullopt;
    }

    nlohmann::json responseJson;
    try {
        responseJson = nlohmann::json::parse(response.Body);
    } catch (const std::exception& e) {
        std::string errMsg = "Failed to parse latest release JSON for " + repoOwner + "/" + repoName + ": " + std::string(e.what());
        Logger::Warning(errMsg);
        if (errorOut) *errorOut = errMsg;
        return std::nullopt;
    }

    if (!responseJson.is_object()) {
        std::string errMsg = "Unexpected latest release response for " + repoOwner + "/" + repoName + ": " + responseJson.dump();
        Logger::Warning(errMsg);
        if (errorOut) *errorOut = errMsg;
        return std::nullopt;
    }

    return ParseReleaseJson(responseJson);
}

std::vector<GitHubRelease> GitHubAPI::GetReleases(const std::string& repoOwner, const std::string& repoName, const int& resultsPerPage, const int& page)
{
    std::string endpoint = "repos/" + repoOwner + "/" + repoName + "/releases?per_page=" + std::to_string(resultsPerPage) + "&page=" + std::to_string(page);
    NetworkRequest request = GetRequest(endpoint);
    NetworkResponse response = request.Get();

    if (response.CurlCode != CURLE_OK || response.HTTPCode < 200 || response.HTTPCode >= 300) {
        Logger::Warning("Failed to get releases for " + repoOwner + "/" + repoName + ": " + ExtractApiErrorMessage(response));
        return {};
    }

    nlohmann::json responseJson;
    try {
        responseJson = nlohmann::json::parse(response.Body);
    } catch (const std::exception& e) {
        Logger::Warning("Failed to parse releases JSON for " + repoOwner + "/" + repoName + ": " + std::string(e.what()));
        return {};
    }

    if (!responseJson.is_array()) {
        Logger::Warning("Failed to get releases for " + repoOwner + "/" + repoName + ": " + responseJson.dump());
        return {};
    }

    std::vector<GitHubRelease> releases;
    for (const nlohmann::json& releaseJson : responseJson) {
        if (!releaseJson.is_object())
            continue;

        releases.push_back(ParseReleaseJson(releaseJson));
    }

    return releases;
}