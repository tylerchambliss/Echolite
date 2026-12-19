#ifndef EXTERNALPROCESS_H
#define EXTERNALPROCESS_H

#include "Logger.h"
#include "ExternalProcessResult.h"
#include "Paths.h"
#include "StringUtils.h"

#include <atomic>
#include <cstdint>
#include <vector>
#include <functional>
#include <chrono>
#include <optional>

#ifdef _WIN32
#include <windows.h>
#include <atomic>
#include <thread>
#else
#include <sys/wait.h>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#endif

class ExternalProcess
{
    public:
        ExternalProcess(const std::filesystem::path& path);
        static ExternalProcess GetRelativeProcess(const std::filesystem::path& relativePath);
        static std::optional<std::filesystem::path> FindInstalledPath(const std::string& fileNameNoExtension);

        static void RequestShutdown();
        static bool IsShuttingDown();
        static void CancelActiveProcesses();

        void AddArgument(const std::string& arg);
        void AddArgument(const std::string& arg, const std::string& value);

        std::vector<std::string> GetArgs();

        ExternalProcessResult Execute(const int& timeoutMs = 0, std::function<void(std::string)> lineAvailableCallback = nullptr);
    private:
#ifdef _WIN32
        std::wstring GetCommand();
        std::string QuoteArg(std::string arg);
#endif
    private:
        static inline std::atomic<bool> _shuttingDown{false};
        static inline std::atomic<uint64_t> _cancelGeneration{0};

        std::filesystem::path _path;
        std::vector<std::string> _args;
};

#endif