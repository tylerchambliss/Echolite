#include "NetworkRequest.h"

namespace
{
    struct ThreadCurlHandle
    {
        CURL* Handle = nullptr;
        std::atomic<bool>* CleanedUpFlag = nullptr;

        CURL* Acquire(std::atomic<bool>* cleanedUpFlag)
        {
            CleanedUpFlag = cleanedUpFlag;
            if (Handle == nullptr)
                Handle = curl_easy_init();
            else
                curl_easy_reset(Handle);
            return Handle;
        }

        ~ThreadCurlHandle()
        {
            if (Handle != nullptr && (CleanedUpFlag == nullptr || !CleanedUpFlag->load())) {
                curl_easy_cleanup(Handle);
            }
            Handle = nullptr;
        }
    };
}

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
    TransferContext transferCtx{ _cancelGeneration.load(), nullptr };
    CURL* curl = InitCurl(headerList, transferCtx);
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
    TransferContext transferCtx{ _cancelGeneration.load(), nullptr };
    CURL* curl = InitCurl(headerList, transferCtx);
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

NetworkResponse NetworkRequest::DownloadToFile(const std::filesystem::path& filePath, ProgressCallback progressCallback)
{
    NetworkResponse response;
    if (IsShuttingDown()) {
        response.CurlCode = CURLE_ABORTED_BY_CALLBACK;
        return response;
    }

    struct curl_slist* headerList = nullptr;
    TransferContext transferCtx{ _cancelGeneration.load(), std::move(progressCallback) };
    CURL* curl = InitCurl(headerList, transferCtx);
    if (curl == nullptr) {
        response.CurlCode = CURLE_FAILED_INIT;
        return response;
    }

    std::ofstream file(filePath, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        CleanupCurl(curl, headerList);
        response.CurlCode = CURLE_WRITE_ERROR;
        response.CurlError = "Could not open file for writing: " + FileUtils::PathToUtf8(filePath);
        return response;
    }

    char errorBuffer[CURL_ERROR_SIZE] = { 0 };
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errorBuffer);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &CurlWriteFileFunction);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &file);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_HTTP_CONTENT_DECODING, 1L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 0L);

    response.CurlCode = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.HTTPCode);
    if (response.CurlCode != CURLE_OK && errorBuffer[0] != '\0')
        response.CurlError = errorBuffer;

    file.close();
    CleanupCurl(curl, headerList);

    // Remove the file if it didnt finish
    if (response.CurlCode != CURLE_OK) {
        std::error_code ec;
        std::filesystem::remove(filePath, ec);
    }

    return response;
}

CURL* NetworkRequest::InitCurl(struct curl_slist*& outHeaders, TransferContext& transferCtx)
{
    if (_globalHandler.GlobalInit != CURLcode::CURLE_OK)
        return nullptr;

    thread_local ThreadCurlHandle tlsCurl;
    CURL* curl = tlsCurl.Acquire(&_globalCleanedUp);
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

    // Enable cooperative cancellation on shutdown or playlist cancel and optional progress reporting
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &CurlProgressCallback);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &transferCtx);

    if (!_cookiePath.empty())
        curl_easy_setopt(curl, CURLOPT_COOKIEFILE, _cookiePath.c_str());

    return curl;
}

NetworkResponse NetworkRequest::SendRequest(CURL* curl)
{
    NetworkResponse response;
    char errorBuffer[CURL_ERROR_SIZE] = { 0 };

    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errorBuffer);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &CurlWriteFunction);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.Body);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_HTTP_CONTENT_DECODING, 1L);

    response.CurlCode = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.HTTPCode);
    if (response.CurlCode != CURLE_OK && errorBuffer[0] != '\0')
        response.CurlError = errorBuffer;

    return response;
}

void NetworkRequest::CleanupCurl(CURL* curl, struct curl_slist* headers)
{
    if (curl != nullptr)
        curl_easy_reset(curl);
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

int NetworkRequest::CurlProgressCallback(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t)
{
    if (_shuttingDown.load())
        return 1;

    if (clientp != nullptr) {
        const TransferContext* ctx = static_cast<const TransferContext*>(clientp);
        if (_cancelGeneration.load() != ctx->CancelGenSnapshot)
            return 1;

        if (ctx->OnProgress && dlnow >= 0) {
            uint64_t total = dltotal > 0 ? static_cast<uint64_t>(dltotal) : 0;
            ctx->OnProgress(static_cast<uint64_t>(dlnow), total);
        }
    }

    return 0;
}