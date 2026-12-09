// The S2S queue in one file next to the game saves. A write goes to <file>.tmp and is renamed over the file, so a
// write cut off midway never leaves a broken queue behind.
#include "platform.h"

#if defined(TENJIN_SUPPORTED)

#if defined(TENJIN_HOST)
#include "host_sdk.h"
#else
#include <dmsdk/sdk.h>
#include <dmsdk/dlib/sys.h>
#endif

#include <stdio.h>

namespace dmTenjin
{

static std::string g_Path;

void StorageSetPath(const std::string& path)
{
    g_Path = path;
}

bool StorageLoad(std::string* data)
{
    if (g_Path.empty())
        return false;

    FILE* file = fopen(g_Path.c_str(), "rb");

    if (!file)
        return false;

    char buffer[16384];
    size_t read = 0;
    data->clear();

    while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0)
        data->append(buffer, read);

    fclose(file);
    return true;
}

bool StorageSave(const std::string& data, std::string* error)
{
    if (g_Path.empty())
    {
        *error = "no file for the queue";
        return false;
    }

    std::string tmp = g_Path + ".tmp";
    FILE* file = fopen(tmp.c_str(), "wb");

    if (!file)
    {
        *error = "can't open " + tmp;
        return false;
    }

    bool ok = fwrite(data.data(), 1, data.size(), file) == data.size();
    ok = fflush(file) == 0 && ok;
    ok = fclose(file) == 0 && ok;

    if (!ok)
    {
        dmSys::Unlink(tmp.c_str());
        *error = "can't write " + tmp;
        return false;
    }

    if (dmSys::Rename(g_Path.c_str(), tmp.c_str()) != dmSys::RESULT_OK)
    {
        dmSys::Unlink(tmp.c_str());
        *error = "can't replace " + g_Path;
        return false;
    }

    return true;
}

} // namespace dmTenjin

#endif
