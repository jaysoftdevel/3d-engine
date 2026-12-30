#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace jsd::texture_build {
// A slot contains only the output of a deterministic CPU operation. Dimensions,
// lengths and format are always supplied by the caller, never read from disk.
using Key=std::array<std::uint64_t,4>;
inline std::filesystem::path directory() {
#ifdef _WIN32
    const auto env=[](const wchar_t* name) {
#ifdef _MSC_VER
        wchar_t* raw=nullptr;
        const auto result=_wdupenv_s(&raw,nullptr,name);
        const std::unique_ptr<wchar_t,decltype(&std::free)> owned(raw,&std::free);
        return result==0 && raw?std::wstring(raw):std::wstring{};
#else
        const auto* raw=_wgetenv(name);
        return raw?std::wstring(raw):std::wstring{};
#endif
    };
    if (env(L"JSD_TEXTURE_CACHE")==L"0") return {};
    const auto local=env(L"LOCALAPPDATA");
    if (!local.empty() && std::filesystem::path(local).is_absolute())
        return std::filesystem::path(local)/L"JSD"/L"texture-build";
#else
    if (const auto* setting=std::getenv("JSD_TEXTURE_CACHE");setting && std::strcmp(setting,"0")==0) return {};
    if (const auto* root=std::getenv("XDG_CACHE_HOME");root && *root=='/')
        return std::filesystem::path(root)/"jsd"/"texture-build";
    if (const auto* home=std::getenv("HOME");home && *home=='/')
        return std::filesystem::path(home)/".cache"/"jsd"/"texture-build";
#endif
    return {};
}

// Fingerprint the actual pixels (including local edits) and checksum the
// output separately. All cacheable buffers consist of four-byte texels or blocks.
inline std::uint64_t checksum(std::span<const unsigned char> data,
                              std::uint64_t seed=0x9e3779b185ebca87ull) {
    std::uint64_t h=seed^data.size();
    while (data.size()>=8) {
        std::uint64_t word;
        std::memcpy(&word,data.data(),8);
        h=(h^word)*0xc2b2ae3d27d4eb4full;
        h^=h>>29;
        data=data.subspan(8);
    }
    for (auto v:data) h=(h^v)*1099511628211ull;
    return h^(h>>32);
}

class Slot {
    std::filesystem::path file_;
    Key key_;
public:
    Slot(const std::filesystem::path& dir,const std::string& slot,Key key)
        : file_(dir.empty()?std::filesystem::path{}:dir/(slot+".bin")),key_(key) {}

    bool present() const {
        std::error_code ec;
        return !file_.empty() && std::filesystem::is_regular_file(std::filesystem::symlink_status(file_,ec));
    }

    template<class Buffers>
    bool load(Buffers&& buffers) const {
        if (!present()) return false;
        std::ifstream in(file_,std::ios::binary);
        Key actual{};
        if (!in.read(reinterpret_cast<char*>(actual.data()),sizeof(actual)) || actual!=key_) return false;
        std::uint64_t sum=0;
        for (auto& bytes:buffers) {
            if (!in.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size()))) return false;
            sum=checksum(bytes,sum);
        }
        std::uint64_t saved{};
        return in.read(reinterpret_cast<char*>(&saved),sizeof(saved)) && saved==sum &&
               in.peek()==std::char_traits<char>::eof() && !in.bad();
    }

    template<class Buffers>
    void save(const Buffers& buffers) const {
        if (file_.empty()) return;
        std::error_code ec;
        std::filesystem::create_directories(file_.parent_path(),ec);
        if (ec) return;
        const auto space=std::filesystem::space(file_.parent_path(),ec);
        if (ec || space.available<(256ull<<20)) return;
#ifdef _WIN32
        const auto pid=_getpid();
#else
        const auto pid=getpid();
#endif
        static std::atomic_uint serial{};
        auto tmp=file_;
        tmp+="."+std::to_string(pid)+"."+std::to_string(serial++)+".tmp";
        if (std::filesystem::symlink_status(tmp,ec).type()!=std::filesystem::file_type::not_found) return;
        std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
        if (!out) return;
        out.write(reinterpret_cast<const char*>(key_.data()),sizeof(key_));
        std::uint64_t sum=0;
        for (const auto& bytes:buffers) {
            sum=checksum(bytes,sum);
            out.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
        }
        out.write(reinterpret_cast<const char*>(&sum),sizeof(sum));
        out.close();
        // Another process may have populated the slot. Neither build needs
        // the cache for correctness. Publish only a complete file.
        if (out) {
            std::filesystem::rename(tmp,file_,ec);
            if (!ec) return;
        }
        std::filesystem::remove(tmp,ec);
    }
};
}
