#include "FileUtils.h"

#include <chrono>
#include <fstream>

std::string FileUtils::ValidateFileName(const std::string& fileName)
{
    std::string copiedString = fileName;
    for (const char c : INVALID_FILE_CHARS) {
        copiedString = StringUtils::RemoveChar(copiedString, c);
    }

    return copiedString;
};

std::string FileUtils::ValidateDirectory(const std::string& directoryName)
{
    std::string copiedString = directoryName;
    for (const char c : INVALID_DIR_CHARS) {
        copiedString = StringUtils::RemoveChar(copiedString, c);
    }

    // Remove double seperators (//, \\)
    copiedString = StringUtils::ReplaceAll(copiedString, "//", "/");
    copiedString = StringUtils::ReplaceAll(copiedString, "\\\\", "\\");

#ifndef _WIN32
    // Replace home dir
    if (StringUtils::StartsWith(copiedString, "~/") || StringUtils::StartsWith(copiedString, "~\\")) {
        EnvironmentVariable<std::filesystem::path> homePath = EnvironmentUtils::GetVariablePath("HOME");
        if (homePath.Exists) {
            std::string homePathString = PathToUtf8(homePath.Value);
            copiedString = homePathString + "/" + copiedString.substr(2, copiedString.length() - 2);
        }
    }
#endif

    // Insert backspaces
    while (StringUtils::Contains(copiedString, "..")) {
        int startIndex = copiedString.find_first_of("..");
        int endIndex = startIndex + 2;

        int previousSlashIndexFirst = StringUtils::GetLastIndexOfAny(copiedString.substr(0, startIndex), { '/', '\\' });
        int previousSlashIndexSecond = StringUtils::GetLastIndexOfAny(copiedString.substr(0, previousSlashIndexFirst), { '/', '\\' });

        // If either of the previous slashes are not found, remove this backspace
        if (previousSlashIndexFirst == std::string::npos || previousSlashIndexSecond == std::string::npos) {
            copiedString = copiedString.substr(endIndex, copiedString.length() - endIndex);
            continue;
        }

        // Remove the previous folder and this backspace
        std::string newCopiedString = copiedString.substr(0, previousSlashIndexSecond);
        newCopiedString += copiedString.substr(endIndex, copiedString.length() - endIndex);
        copiedString = newCopiedString;
    }

    return copiedString;
};

std::string FileUtils::PathToUtf8(const std::filesystem::path& path)
{
#ifdef _WIN32
    return StringUtils::FromWString(path.wstring());
#else
    return path.string();
#endif
}

std::filesystem::path FileUtils::PathFromUtf8(const std::string& path)
{
#ifdef _WIN32
    return std::filesystem::path(StringUtils::ToWString(path));
#else
    return std::filesystem::path(path);
#endif
}

std::string FileUtils::EncodePath(const std::filesystem::path& path)
{
    std::string pathString = PathToUtf8(path);

    std::regex whitespaceRegex(R"([\s]+)");
    pathString = std::regex_replace(pathString, whitespaceRegex, "%20");
    
    return pathString;
}

FILE* FileUtils::OpenFile(const std::filesystem::path& path, const std::string& mode)
{
#ifdef _WIN32
    return _wfopen(path.wstring().c_str(), StringUtils::ToWString(mode).c_str());
#else
    return fopen(path.c_str(), mode.c_str());
#endif
}

bool FileUtils::MoveFile(const std::filesystem::path& fromPath, const std::filesystem::path& toPath, std::string* errorOut)
{
    std::error_code ec;
    std::filesystem::rename(fromPath, toPath, ec);
    if (!ec)
        return true;

    std::string renameErr = ec.message();

    // If rename fails (e.g., between drives or destination exists), copy with overwrite and remove source
    ec.clear();
    bool copied = std::filesystem::copy_file(fromPath, toPath, std::filesystem::copy_options::overwrite_existing, ec);
    if (!copied || ec) {
        std::string msg = "Failed to move " + PathToUtf8(fromPath) + " to " + PathToUtf8(toPath) +
            " (rename: " + renameErr + "; copy: " + (ec ? ec.message() : "unknown copy failure") + ")";
        Logger::Warning(msg);
        if (errorOut) *errorOut = msg;
        return false;
    }

    std::filesystem::remove(fromPath, ec);
    if (ec) {
        Logger::Warning("Copied file to " + PathToUtf8(toPath) + " but failed to remove source " + PathToUtf8(fromPath) + ": " + ec.message());
    }

    return true;
}

bool FileUtils::CheckDirectoryAccess(const std::filesystem::path& directory, std::string& errorMessage)
{
    auto formatPermissionError = [&](const std::string& detail) -> std::string {
        std::string dirDisplay = PathToUtf8(directory);
#ifdef __APPLE__
        std::string msg = "Echolite does not have permission to access \"" + dirDisplay + "\".";
        if (!detail.empty())
            msg += " (" + detail + ")";
        msg += "\n\nTo fix this on macOS:\n";
        msg += "1. Open System Settings > Privacy & Security > Files & Folders.\n";
        msg += "2. Find Echolite and enable access for this folder (such as Desktop, Documents, Downloads, or Removable Volumes).\n";
        msg += "3. If Echolite is not listed or access is still blocked, go to Privacy & Security > Full Disk Access, click \"+\", add Echolite from Applications, and restart Echolite.\n\n";
        msg += "Alternatively, choose a different folder such as your Music folder (~/Music).";
        return msg;
#else
        std::string msg = "Echolite does not have permission to write to \"" + dirDisplay + "\".";
        if (!detail.empty())
            msg += " (" + detail + ")";
        msg += " Please choose a different save folder or check folder permissions.";
        return msg;
#endif
    };

    if (directory.empty()) {
        errorMessage = "Please select a valid save folder";
        return false;
    }

    std::error_code ec;
    bool exists = std::filesystem::exists(directory, ec);
    if (ec) {
        if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted) {
            errorMessage = formatPermissionError(ec.message());
        } else {
            errorMessage = "Could not access the chosen directory (" + ec.message() + ")";
        }
        return false;
    }

    if (!exists) {
        errorMessage = "The chosen directory does not exist";
        return false;
    }

    bool isDir = std::filesystem::is_directory(directory, ec);
    if (ec || !isDir) {
        if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted) {
            errorMessage = formatPermissionError(ec.message());
        } else {
            errorMessage = "The chosen path is not a folder";
        }
        return false;
    }

    // Check read access (on macOS, triggers the TCC folder permission prompt if not yet granted)
    ec.clear();
    std::filesystem::directory_iterator dirIter(directory, ec);
    (void)dirIter;
    if (ec) {
        if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted) {
            errorMessage = formatPermissionError(ec.message());
        } else {
            errorMessage = "Could not read the chosen directory (" + ec.message() + ")";
        }
        return false;
    }

    // Check write access with a tiny temporary probe file
    auto nowNs = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path probePath = directory / (".echolite_access_check_" + std::to_string(nowNs));
    {
        std::ofstream probeFile(probePath, std::ios::binary | std::ios::trunc);
        if (!probeFile.is_open()) {
            errorMessage = formatPermissionError("write access denied");
            return false;
        }
        probeFile << "ok";
        probeFile.flush();
        if (!probeFile.good()) {
            probeFile.close();
            std::error_code cleanupEc;
            std::filesystem::remove(probePath, cleanupEc);
            errorMessage = formatPermissionError("write access failed");
            return false;
        }
    }

    std::error_code cleanupEc;
    std::filesystem::remove(probePath, cleanupEc);
    return true;
}

// TODO: Might be a good idea to cache this, just check it with many files in the target directory
std::filesystem::path FileUtils::FindPathWithAnyExtension(const std::filesystem::path& directory, const std::filesystem::path& fileName)
{
    if (!std::filesystem::exists(directory))
        return {};

    for (const std::filesystem::directory_entry& dirEntry : std::filesystem::directory_iterator(directory)) {
        if (!dirEntry.is_regular_file())
            continue;

        if (dirEntry.path().stem() == fileName)
            return dirEntry.path();
    }

    return {};
}
