// file:   cleaner.h
// Author: dev4254 (github)
// Copyright (c) 2026 dev4254
// Resource and Texture Garbage Collector (LRU + TTL + Memory Budget)

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <string>
#include <unordered_map>

namespace umi::core
{
    class texture_gc
    {
    public:
        texture_gc(size_t max_bytes = 128 * 1024 * 1024, uint64_t ttl_ms = 15000);

        void set_budget(size_t max_bytes, uint64_t ttl_ms);
        size_t total_bytes() const { return m_total_bytes; }

        void touch(const std::string &key, size_t bytes, uint64_t now_ms);
        void remove(const std::string &key);
        void clear();

        void collect(
            uint64_t now_ms,
            const std::function<bool(const std::string &)> &is_in_use,
            const std::function<void(const std::string &)> &on_evict);

    private:
        struct entry
        {
            std::string key;
            size_t bytes = 0;
            uint64_t last_used_ms = 0;
        };

        size_t m_max_bytes = 0;
        uint64_t m_ttl_ms = 0;
        size_t m_total_bytes = 0;

        std::list<entry> m_lru;
        std::unordered_map<std::string, std::list<entry>::iterator> m_index;
    };

} // namespace umi::core
