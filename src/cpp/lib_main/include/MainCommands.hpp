#pragma once

#include <string>
#include <unordered_set>

namespace tagl::commands
{

    struct ImportEventsFromFiles
    {
        std::unordered_set<std::string> filePaths;
    };

    struct ClearEventPool {};

    struct Shutdown {};
    
} // namespace tagl
