#pragma once

#include "session_cache_file.hpp"
#include <algorithm>
#include <span>
#include <vector>
#ifndef _WIN32
#include <sys/mman.h>
#endif

namespace rf::gfx::detail {

// Immutable, read-only view of a level above the selected quality ceiling.
// A quality increase can still request the original bytes. Shared ownership
// also covers a worker outliving the texture that scheduled its upload.
class MipBacking {
    std::shared_ptr<const unsigned char> address_;
    std::size_t length_{};
public:
    std::span<const unsigned char> view(std::span<const unsigned char> memory) const noexcept {
        if (address_) return {address_.get(),length_};
        return memory;
    }
    bool mapped() const noexcept { return bool(address_); }

    bool store(std::vector<unsigned char>& bytes) {
        if (bytes.empty() || address_) return false;
        const auto size=bytes.size();
        auto file=sessionCacheFile();
        if (!file || std::fwrite(bytes.data(),1,size,file.get())!=size) return false;
#ifdef _WIN32
        const auto handle=reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file.get())));
        const auto mapping=CreateFileMappingW(handle,nullptr,PAGE_READONLY,0,0,nullptr);
        if (!mapping) return false;
        auto* data=static_cast<const unsigned char*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,size));
        CloseHandle(mapping);
        if (!data) return false;
        address_={data,[](const unsigned char* ptr) { UnmapViewOfFile(ptr); }};
#else
        auto* data=::mmap(nullptr,size,PROT_READ,MAP_SHARED,::fileno(file.get()),0);
        if (data==MAP_FAILED) return false;
        address_={static_cast<const unsigned char*>(data),[size](const unsigned char* ptr) {
            ::munmap(const_cast<unsigned char*>(ptr),size);
        }};
#endif
        length_=size;
        std::vector<unsigned char>().swap(bytes);
        return true;
    }
};

// Only move large, currently inaccessible source levels. Never touch the
// active chain or defer its decode. Failed writes leave the original intact.
class MipCache {
    bool disabled_{};
    std::size_t mappedBytes_{};
public:
    void stage(MipBacking& backing,std::vector<unsigned char>& bytes,int edge,int cap) {
        if (disabled_ || edge<=cap || bytes.size()<(256u<<10) || backing.mapped()) return;
        const auto size=bytes.size();
        if (backing.store(bytes)) mappedBytes_+=size;
        else {
            disabled_=true;
            std::fputs("JSD: temporary texture storage unavailable, keeping new mip levels in RAM.\n",stderr);
        }
    }
    std::size_t mappedBytes() const noexcept { return mappedBytes_; }
    ~MipCache() {
        if (mappedBytes_)
            std::fprintf(stderr,"JSD staged texture cache: %.1f MiB of source mips mapped above quality limits.\n",
                         double(mappedBytes_)/1048576.);
    }
};

} // namespace rf::gfx::detail
