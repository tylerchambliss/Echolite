#include "NetworkRequest.h"

void NetworkRequest::RequestShutdown()
{
    _shuttingDown.store(true);
    _cancelGeneration.fetch_add(1);
}

bool NetworkRequest::IsShuttingDown()
{
    return _shuttingDown.load();
}

void NetworkRequest::CancelActiveRequests()
{
    _cancelGeneration.fetch_add(1);
}

uint64_t NetworkRequest::GetCancelGeneration()
{
    return _cancelGeneration.load();
}

void NetworkRequest::SetHeader(const std::string& header)
{
    // Avoid overriding libcurl's automatic Accept-Encoding decompression handling
    std::string lower = StringUtils::ToLower(header);
    if (StringUtils::StartsWith(lower, "accept-encoding:") || StringUtils::StartsWith(lower, "accept-encoding;"))
        return;

    _headers.push_back(header);
}

void NetworkRequest::SetHeader(const std::string& header, const std::string& value)
{
    if (StringUtils::ToLower(header) == "accept-encoding")
        return;

    std::string headerString = "";
    if (value.empty()) headerString = header + ";";
    else               headerString = header + ": " + value;

    _headers.push_back(headerString);
}

void NetworkRequest::SetCookiePath(const std::string& path)
{
    _cookiePath = path;
}

NetworkResponse NetworkRequest::Get()
{
    NetworkResponse response;
    if (IsShuttingDown()) {
        response.CurlCode = CURLE_ABORTED_BY_CALLBACK;
        return response;
    }

    struct curl_slist* headerList = nullptr;
    uint64_t startGen = _cancelGeneration.load();
    CURL* curl = InitCurl(headerList, startGen);
    if (curl == nullptr) {
        response.CurlCode = CURLE_FAILED_INIT;
        return response;
    }

    response = SendRequest(curl);
    CleanupCurl(curl, headerList);
    return response;
}

NetworkResponse NetworkRequest::Post(const std::string& postData)
{
    NetworkResponse response;
    if (IsShuttingDown()) {
        response.CurlCode = CURLE_ABORTED_BY_CALLBACK;
        return response;
    }

    struct curl_slist* headerList = nullptr;
    uint64_t startGen = _cancelGeneration.load();
    CURL* curl = InitCurl(headerList, startGen);
    if (curl == nullptr) {
        response.CurlCode = CURLE_FAILED_INIT;
        return response;
    }

    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, postData.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(postData.size()));

    response = SendRequest(curl);
    CleanupCurl(curl, headerList);
    return response;
}

NetworkResponse NetworkRequest::Post(nlohmann::json postData)
{
    bool hasContentType = false;
    for (const std::string& h : _headers) {
        if (StringUtils::StartsWith(StringUtils::ToLower(h), "content-type:")) {
            hasContentType = true;
            break;
        }
    }
    if (!hasContentType)
        SetHeader("Content-Type", "application/json");

    return Post(postData.dump());
}

NetworkResponse NetworkRequest::DownloadToFile(const std::filesystem::path& filePath)
{
    NetworkResponse response;
    if (IsShuttingDown()) {
        response.CurlCode = CURLE_ABORTED_BY_CALLBACK;
        return response;
    }

    struct curl_slist* headerList = nullptr;
    uint64_t startGen = _cancelGeneration.load();
    CURL* curl = InitCurl(headerList, startGen);
    if (curl == nullptr) {
        response.CurlCode = CURLE_FAILED_INIT;
        return response;
    }

    std::ofstream file(filePath, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        CleanupCurl(curl, headerList);
        response.CurlCode = CURLE_WRITE_ERROR;
        return response;
    }

    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &CurlWriteFileFunction);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &file);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_HTTP_CONTENT_DECODING, 1L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 0L);

    response.CurlCode = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.HTTPCode);

    file.close();
    CleanupCurl(curl, headerList);

    // Remove the file if it didnt finish
    if (response.CurlCode != CURLE_OK) {
        std::error_code ec;
        std::filesystem::remove(filePath, ec);
    }

    return response;
}

CURL* NetworkRequest::InitCurl(struct curl_slist*& outHeaders, uint64_t& cancelGenSnapshot)
{
    if (_globalHandler.GlobalInit != CURLcode::CURLE_OK)
        return nullptr;

    CURL* curl = curl_easy_init();
    if (curl == nullptr)
        return curl;

    outHeaders = nullptr;
    for (const std::string& header : _headers) {
        outHeaders = curl_slist_append(outHeaders, header.c_str());
    }

    curl_easy_setopt(curl, CURLOPT_URL, Url.c_str());
    if (outHeaders != nullptr)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, outHeaders);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);

    // Enable cooperative cancellation on shutdown or playlist cancel
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &CurlProgressCallback);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &cancelGenSnapshot);

    if (!_cookiePath.empty())
        curl_easy_setopt(curl, CURLOPT_COOKIEFILE, _cookiePath.c_str());

    return curl;
}

NetworkResponse NetworkRequest::SendRequest(CURL* curl)
{
    NetworkResponse response;

    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &CurlWriteFunction);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.Body);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_HTTP_CONTENT_DECODING, 1L);

    response.CurlCode = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.HTTPCode);

    return response;
}

void NetworkRequest::CleanupCurl(CURL* curl, struct curl_slist* headers)
{
    if (curl != nullptr)
        curl_easy_cleanup(curl);
    if (headers != nullptr)
        curl_slist_free_all(headers);
}

size_t NetworkRequest::CurlWriteFunction(void* data, size_t size, size_t nmemb, void* clientp)
{
    size_t totalSize = size * nmemb;
    std::string* stream = static_cast<std::string*>(clientp);
    stream->append(static_cast<char*>(data), totalSize);
    return totalSize;
}

size_t NetworkRequest::CurlWriteFileFunction(void* data, size_t size, size_t nmemb, void* clientp)
{
    size_t totalSize = size * nmemb;
    std::ofstream* file = static_cast<std::ofstream*>(clientp);
    file->write(static_cast<char*>(data), totalSize);
    return file->good() ? totalSize : 0;
}

int NetworkRequest::CurlProgressCallback(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    if (_shuttingDown.load())
        return 1;

    if (clientp != nullptr) {
        const uint64_t* startGen = static_cast<const uint64_t*>(clientp);
        if (_cancelGeneration.load() != *startGen)
            return 1;
    }

    return 0;
}