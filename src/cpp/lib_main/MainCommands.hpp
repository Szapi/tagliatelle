#pragma once

#include <string>
#include <unordered_set>

#include "EventSource.hpp"

namespace tagl::commands
{

    // Imports the lines of text files, using the parser of the given event source. Paths are UTF-8.
    struct ImportEventsFromFiles
    {
        SourceToken source;
        std::unordered_set<std::string> filePaths;
    };

    struct ClearEventPool {};

    struct Shutdown {};
    
} // namespace tagl
