// SPDX-License-Identifier: MIT
#pragma once
// Small durable index only. GPU session files remain the authority and are fully validated before restore.
#include "kv_journal/internal/core/conversation_cache.hpp"
#include <filesystem>
#include <string>
#include <vector>
#include <stdexcept>
#include <limits>
#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <cstdint>
#include <functional>
#include <string_view>
#if defined(__linux__)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace kv_journal::core::disk_index {
constexpr size_t max_bytes = 64u << 20;
inline uint64_t hash(const std::vector<uint8_t>& b, size_t n) {
    uint64_t h=1469598103934665603ull;
    for(size_t i=0;i<n;++i) h=(h^b[i])*1099511628211ull;
    return h;
}
struct Codec {
    std::vector<uint8_t> b; size_t at=0;
    void put(uint64_t v, size_t n=8) { for(size_t i=0;i<n;++i) b.push_back((uint8_t)(v>>(i*8))); }
    uint64_t get(size_t n=8) {
        if(at>b.size()||n>b.size()-at) throw std::runtime_error("truncated disk index");
        uint64_t v=0;for(size_t i=0;i<n;++i)v|=(uint64_t)b[at++]<<(8*i);return v;
    }
    void checkpoint(const ConversationCheckpoint& c) {
        put(c.ids.size());for(int32_t t:c.ids) put((uint32_t)t,4);
        put(c.imgs.size());for(const auto& x:c.imgs){put((uint64_t)x.start);put(x.hash);}
    }
    void checkpoint(ConversationCheckpoint& c, uint64_t max_tokens) {
        uint64_t n=get();if(n>max_tokens||n>(b.size()-at)/4)throw std::runtime_error("disk index token count");
        c.ids.resize((size_t)n);for(auto& t:c.ids)t=(int32_t)(uint32_t)get(4);
        n=get();if(n>max_tokens||n>(b.size()-at)/16)throw std::runtime_error("disk index image count");
        c.imgs.resize((size_t)n);for(auto& x:c.imgs){x.start=(int64_t)get();x.hash=get();}
    }
};
#if defined(__linux__)
// Test seams: make ONE write() step fail with an errno - "index_write" (before the byte loop),
// "index_flush" (the temp's fsync), "index_rename" (the publish), "index_dir_flush" (the folder flush
// after the rename); set step=nullptr to disarm.  write() and sync_dir consult injected(step).
struct InjectedFault { const char* step = nullptr; int err = 0; };
inline InjectedFault& fault_slot() { static InjectedFault f; return f; }
inline void set_injected_fault(const char* step, int err) { fault_slot() = {step, err}; }
inline int injected(const char* step) {
    const auto& f = fault_slot();
    return f.step && std::string_view(step) == f.step ? f.err : 0;
}
// A folder that cannot be flushed (fsync EINVAL) is tolerated, exactly like Publisher::publish() in
// conversation_file.cpp: the rename already happened, so the index IS published and only the power-loss
// guarantee is missing.  Any other errno fails.  Callers treat a throw as a failed commit: nothing in
// memory changed, and a rename that did land leaves segments the rollback deleted, which the next open's
// recover() discards: safe, but the whole entry goes.  Distinguishing published/durable in the result
// (the session PublishStatus shape) is tracked for v0.2; here the fault seams above are how these
// boundaries get tested.
inline void sync_dir(const std::filesystem::path& path) {
    int fd=::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if(fd<0)throw std::runtime_error("open disk index directory");
    if(const int e=injected("index_dir_flush"))
        {::close(fd);if(e!=EINVAL)throw std::runtime_error("flush disk index directory");return;}
    int r=::fsync(fd);::close(fd);
    if(r&&errno==EINVAL)return;   // this filesystem cannot flush a folder
    if(r)throw std::runtime_error("flush disk index directory");
}
struct WriteStatus { bool published = false; bool durable = false; bool dir_flush_unsupported = false; };
inline WriteStatus write_status(const std::filesystem::path& path, const std::vector<uint8_t>& b) {
    if (b.size() > max_bytes) throw std::runtime_error("disk index too large");
    std::string pattern = (path.parent_path() / ".index-XXXXXX").string();
    std::vector<char> tmp(pattern.begin(), pattern.end()); tmp.push_back(0);
    int fd = ::mkstemp(tmp.data());
    if (fd < 0) throw std::runtime_error("create disk index");
    bool renamed = false;
    WriteStatus status;
    try {
        if (::fchmod(fd, 0600)) throw std::runtime_error("disk index permissions");
        if (int e = injected("index_write")) throw std::runtime_error("write disk index");
        size_t at = 0;
        while (at < b.size()) {
            ssize_t n = ::write(fd, b.data() + at, b.size() - at);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) throw std::runtime_error("write disk index");
            at += (size_t)n;
        }
        if (int e = injected("index_flush"); e || ::fsync(fd)) throw std::runtime_error("flush disk index");
        ::close(fd); fd = -1;
        if (int e = injected("index_rename") || ::rename(tmp.data(), path.c_str()))
            throw std::runtime_error("publish disk index");
        renamed = true; status.published = true;
        try { sync_dir(path.parent_path()); status.durable = true; }
        catch (...) { /* rename already landed: published, but not durable */ }
        return status;
    } catch (...) { if (fd >= 0) ::close(fd); if (!renamed) ::unlink(tmp.data()); throw; }
}
inline void write(const std::filesystem::path& path, const std::vector<uint8_t>& b) {
    if (!write_status(path, b).published) throw std::runtime_error("publish disk index");
}
inline Codec read(const std::filesystem::path& path) {
    int fd=::open(path.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0)throw std::runtime_error("open disk index");
    try {
        struct stat st{};
        if(::fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_nlink!=1||st.st_uid!=::getuid()||
           (st.st_mode&0022)||st.st_size<80||(uint64_t)st.st_size>max_bytes)
            throw std::runtime_error("disk index file bounds/type/owner");
        Codec c;c.b.resize((size_t)st.st_size);size_t at=0;
        while(at<c.b.size()) {
            ssize_t n=::read(fd,c.b.data()+at,c.b.size()-at);
            if(n<0&&errno==EINTR)continue;
            if(n<=0)throw std::runtime_error("read disk index");at+=(size_t)n;
        }
        ::close(fd);return c;
    } catch(...) {::close(fd);throw;}
}
#else
inline void sync_dir(const std::filesystem::path&) { throw std::runtime_error("persistent disk index requires Linux"); }
#endif
} // namespace kv_journal::core::disk_index
