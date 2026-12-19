#ifndef EXTERNALPROCESSRESULT_H
#define EXTERNALPROCESSRESULT_H

#include <string>

struct ExternalProcessResult
{
    std::string Output = "";
    bool TimedOut = false;
    bool Cancelled = false;
    bool Started = true;
    int ExitCode = -1;
    int TermSignal = 0;
    std::string LaunchError = "";

    std::string GetStatusSummary() const
    {
        if (!Started)
            return LaunchError.empty() ? "failed to start process" : ("failed to start: " + LaunchError);
        if (TimedOut)
            return "timed out";
        if (Cancelled)
            return "cancelled";
        if (TermSignal != 0)
            return "killed by signal " + std::to_string(TermSignal);
        if (ExitCode >= 0)
            return "exit code " + std::to_string(ExitCode);
        return "unknown exit status";
    }
};

#endif