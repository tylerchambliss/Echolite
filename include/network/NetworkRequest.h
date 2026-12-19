#ifndef NETWORKREQUEST_H
#define NETWORKREQUEST_H

#include "NetworkResponse.h"
#include "FileUtils.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <memory>
#include <fstream>

#include <curl/curl.h>
#include <nlohmann/json.hpp>

class NetworkRequest
{
    public:
        NetworkRequest() = default;
        ~NetworkRequest() = default;

        static void RequestShutdown();
        static bool IsShuttingDown();
        static void CancelActiveRequests();
        static uint64_t GetCancelGeneration();

        void SetHeader(const std::string& header);
        void SetHeader(const std::string& header, const std::string& value);
        void SetCookiePath(const std::string& path);

        using ProgressCallback = std::function<void(uint64_t downloaded, uint64_t total)>;

        NetworkResponse Get();
        NetworkResponse Post(const std::string& postData);
        NetworkResponse Post(nlohmann::json postData);
        NetworkResponse DownloadToFile(const std::filesystem::path& filePath, ProgressCallback progressCallback = nullptr);
    public:
        std::string Url = "";
    private:
        struct CurlGlobalHandler
        {
            CurlGlobalHandler()  { GlobalInit = curl_global_init(CURL_GLOBAL_DEFAULT); }
            ~CurlGlobalHandler() { _globalCleanedUp.store(true); curl_global_cleanup(); }
            CURLcode GlobalInit;
        };
        struct TransferContext
        {
            uint64_t CancelGenSnapshot = 0;
            ProgressCallback OnProgress = nullptr;
        };
    private:
        CURL* InitCurl(struct curl_slist*& outHeaders, TransferContext& transferCtx);
        NetworkResponse SendRequest(CURL* curl);
        void CleanupCurl(CURL* curl, struct curl_slist* headers);

        static size_t CurlWriteFunction(void* data, size_t size, size_t nmemb, void* clientp);
        static size_t CurlWriteFileFunction(void* data, size_t size, size_t nmemb, void* clientp);
        static int CurlProgressCallback(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow);
    private:
        static inline std::atomic<bool> _globalCleanedUp{false};
        static inline const CurlGlobalHandler _globalHandler;
        static inline std::atomic<bool> _shuttingDown{false};
        static inline std::atomic<uint64_t> _cancelGeneration{0};

        std::vector<std::string> _headers;
        std::string _cookiePath;
};

#endif