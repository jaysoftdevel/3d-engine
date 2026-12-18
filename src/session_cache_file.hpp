#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <memory>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace rf::gfx::detail {

// Anonymous after creation on Linux, delete-on-close on Windows. The handle
// is shared by geometry chunks or closed once an immutable view owns the file.
inline std::shared_ptr<std::FILE> sessionCacheFile() {
#ifdef _WIN32
    // tmpfile() may need write access to the drive root on Windows.
    wchar_t dir[MAX_PATH+1]{},name[MAX_PATH+1]{};
    const auto n=GetTempPathW(MAX_PATH+1,dir);
    if (!n || n>MAX_PATH || !GetTempFileNameW(dir,L"jsd",0,name)) return {};
    const auto handle=CreateFileW(name,GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_DELETE_ON_CLOSE,nullptr);
    if (handle==INVALID_HANDLE_VALUE) { DeleteFileW(name); return {}; }
    const int fd=_open_osfhandle(reinterpret_cast<std::intptr_t>(handle),_O_BINARY|_O_RDWR);
    if (fd<0) { CloseHandle(handle); return {}; }
    auto* f=_fdopen(fd,"w+b");
    if (!f) { _close(fd); return {}; }
#else
    // /tmp is frequently a RAM filesystem. Prefer the user's disk cache.
    namespace fs=std::filesystem;
    fs::path dir;
    if (const char* cache=std::getenv("XDG_CACHE_HOME"); cache && fs::path(cache).is_absolute())
        dir=cache;
    else if (const char* home=std::getenv("HOME"); home && *home)
        dir=fs::path(home)/".cache";
    if (dir.empty()) return {};
    dir/="jsd";
    std::error_code ec;
    fs::create_directories(dir,ec);
    if (ec) return {};
    auto name=(dir/"staging-XXXXXX").string();
    const int fd=::mkstemp(name.data());
    if (fd<0) return {};
    if (::unlink(name.c_str())!=0) { ::close(fd); return {}; }
    auto* f=::fdopen(fd,"w+b");
    if (!f) { ::close(fd); return {}; }
#endif
    // No buffered writes: don't release source data until the write succeeds.
    if (std::setvbuf(f,nullptr,_IONBF,0)!=0) { std::fclose(f); return {}; }
    return {f,&std::fclose};
}

} // namespace rf::gfx::detail
