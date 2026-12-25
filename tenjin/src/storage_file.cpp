// The S2S queue in one file next to the game saves. A write goes to <file>.tmp and is renamed over the file, so a
// write cut off midway never leaves a broken queue behind. Every step is checked: the caller tells the game that a
// purchase is saved only when it is.
#include "platform.h"

#if defined(TENJIN_SUPPORTED)

#if defined(TENJIN_HOST)
#include "host_sdk.h"
#else
#include <dmsdk/sdk.h>
#include <dmsdk/dlib/sys.h>
#endif

#include <errno.h>
#include <stdio.h>
#include <string.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace dmTenjin
{

static std::string g_Path;

static std::string Reason()
{
    return errno ? std::string(": ") + strerror(errno) : std::string();
}

// The rename may reach the disk before the data does: after a power loss the queue would be an empty file
static bool Sync(FILE* file)
{
#if defined(_WIN32)
    (void)file;
    return true;
#else
    // EINVAL: the file system has nothing to sync
    return fsync(fileno(file)) == 0 || errno == EINVAL;
#endif
}

void StorageSetPath(const std::string& path)
{
    g_Path = path;
}

LoadResult StorageLoad(std::string* data, std::string* error)
{
    data->clear();

    if (g_Path.empty())
    {
        *error = "no file for the queue";
        return LOAD_FAILED;
    }

    errno = 0;
    FILE* file = fopen(g_Path.c_str(), "rb");

    if (!file)
    {
        if (errno == ENOENT)
            return LOAD_NO_FILE;

        *error = "can't open " + g_Path + Reason();
        return LOAD_FAILED;
    }

    char buffer[16384];
    size_t read = 0;

    while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0)
        data->append(buffer, read);

    bool ok = ferror(file) == 0;

    if (!ok)
    {
        *error = "can't read " + g_Path + Reason();
        data->clear();
    }

    fclose(file);
    return ok ? LOAD_OK : LOAD_FAILED;
}

bool StorageSave(const std::string& data, std::string* error)
{
    if (g_Path.empty())
    {
        *error = "no file for the queue";
        return false;
    }

    std::string tmp = g_Path + ".tmp";
    errno = 0;
    FILE* file = fopen(tmp.c_str(), "wb");

    if (!file)
    {
        *error = "can't open " + tmp + Reason();
        return false;
    }

    bool ok = fwrite(data.data(), 1, data.size(), file) == data.size();
    ok = ok && fflush(file) == 0;
    ok = ok && Sync(file);

    if (!ok)
        *error = "can't write " + tmp + Reason();

    if (fclose(file) != 0 && ok)
    {
        *error = "can't close " + tmp + Reason();
        ok = false;
    }

    if (!ok)
    {
        dmSys::Unlink(tmp.c_str());
        return false;
    }

    if (dmSys::Rename(g_Path.c_str(), tmp.c_str()) != dmSys::RESULT_OK)
    {
        *error = "can't replace " + g_Path + Reason();
        dmSys::Unlink(tmp.c_str());
        return false;
    }

    return true;
}

} // namespace dmTenjin

#endif
