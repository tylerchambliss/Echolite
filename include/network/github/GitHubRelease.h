#ifndef GITHUBRELEASE_H
#define GITHUBRELEASE_H

#include <cstdint>
#include <string>
#include <vector>

struct GitHubAsset
{
    std::string Name = "";
    std::string DownloadUrl = "";
    uint64_t Size = 0;
};

struct GitHubRelease
{
    std::string Name = "";
    std::string TagName = "";
    std::string Body = "";
    std::string HtmlUrl = "";
    std::vector<GitHubAsset> Assets;
};

#endif