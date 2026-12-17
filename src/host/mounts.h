#pragma once

#include "request.h"
#include "cleanup.h"
#include "windows.h"
#include <list>

namespace host {
class Mounts {
    struct Source;
    struct Entry;
    Cleanup cleanup_;
    std::list<Entry> entries_;
    std::shared_ptr<Source> source(const Path& path, const User& user);
    Json mount(Request request, const User& user);
public:
    Mounts();
    ~Mounts();
    bool empty() const;
    Json dispatch(const Json& request, const User& user);
};

Path internal_disk(const Path& root, unsigned index, const Path& selection);
}
