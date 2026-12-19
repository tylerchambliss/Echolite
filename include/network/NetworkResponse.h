#ifndef NETWORKRESPONSE_H
#define NETWORKRESPONSE_H

#include <string>
#include <curl/curl.h>

class NetworkResponse
{
    public:
        unsigned short HTTPCode = 0;
        CURLcode CurlCode = CURLcode::CURLE_OK;
        std::string CurlError = "";
        std::string Body = "";

        std::string GetErrorSummary() const
        {
            std::string summary;
            if (CurlCode != CURLE_OK) {
                const char* codeStr = curl_easy_strerror(CurlCode);
                summary = codeStr ? codeStr : ("cURL error " + std::to_string(static_cast<int>(CurlCode)));
                if (!CurlError.empty() && CurlError != summary)
                    summary += " (" + CurlError + ")";
            } else if (!CurlError.empty()) {
                summary = CurlError;
            }

            if (HTTPCode != 0) {
                if (!summary.empty())
                    summary += ", ";
                summary += "HTTP " + std::to_string(HTTPCode);
            }

            return summary.empty() ? "No error details" : summary;
        }
};

#endif