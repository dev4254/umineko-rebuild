// file:   cleaner.cpp
// Author: dev4254 (github)
// Copyright (c) 2026 dev4254
// Resource and Texture Garbage Collector implementation

#include "core/cleaner/cleaner.h"

namespace umi::core
{
    texture_gc::texture_gc(size_t max_bytes, uint64_t ttl_ms)
        : m_max_bytes(max_bytes), m_ttl_ms(ttl_ms)
    {
    }

    void texture_gc::set_budget(size_t max_bytes, uint64_t ttl_ms)
    {
        m_max_bytes = max_bytes;
        m_ttl_ms = ttl_ms;
    }

    void texture_gc::touch(const std::string &key, size_t bytes, uint64_t now_ms)
    {
        if (key.empty())
            return;

        auto it = m_index.find(key);
        if (it != m_index.end())
        {
            m_total_bytes -= it->second->bytes;
            it->second->bytes = bytes;
            it->second->last_used_ms = now_ms;
            m_total_bytes += bytes;
            m_lru.splice(m_lru.begin(), m_lru, it->second);
            return;
        }

        m_lru.push_front(entry{key, bytes, now_ms});
        m_index.emplace(key, m_lru.begin());
        m_total_bytes += bytes;
    }

    void texture_gc::remove(const std::string &key)
    {
        auto it = m_index.find(key);
        if (it == m_index.end())
            return;

        m_total_bytes -= it->second->bytes;
        m_lru.erase(it->second);
        m_index.erase(it);
    }

    void texture_gc::clear()
    {
        m_lru.clear();
        m_index.clear();
        m_total_bytes = 0;
    }

    void texture_gc::collect(
        uint64_t now_ms,
        const std::function<bool(const std::string &)> &is_in_use,
        const std::function<void(const std::string &)> &on_evict)
    {
        if (m_lru.empty())
            return;

        //  go from the bottom of the list (most long-used resources)
        auto it = m_lru.end();
        while (it != m_lru.begin())
        {
            --it;
            const bool expired = (m_ttl_ms > 0) &&
                                 (now_ms >= it->last_used_ms) &&
                                 ((now_ms - it->last_used_ms) >= m_ttl_ms);
            const bool over_budget = (m_max_bytes > 0) && (m_total_bytes > m_max_bytes);

            if (!expired && !over_budget)
                break;

            if (is_in_use && is_in_use(it->key))
                continue;

            const std::string evicted_key = it->key;
            m_total_bytes -= it->bytes;
            m_index.erase(evicted_key);
            it = m_lru.erase(it);

            if (on_evict)
                on_evict(evicted_key);
        }
    }

} // namespace umi::core
