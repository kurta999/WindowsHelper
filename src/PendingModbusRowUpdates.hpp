#pragma once

#include <cstddef>
#include <mutex>
#include <set>
#include <vector>

class PendingModbusRowUpdates
{
public:
    void Add(const std::vector<std::size_t>& rows)
    {
        std::scoped_lock lock(m_mutex);
        m_rows.insert(rows.begin(), rows.end());
    }

    std::vector<std::size_t> Take()
    {
        std::set<std::size_t> rows;
        {
            std::scoped_lock lock(m_mutex);
            rows.swap(m_rows);
        }
        return { rows.begin(), rows.end() };
    }

    void Clear()
    {
        std::scoped_lock lock(m_mutex);
        m_rows.clear();
    }

private:
    std::mutex m_mutex;
    std::set<std::size_t> m_rows;
};
