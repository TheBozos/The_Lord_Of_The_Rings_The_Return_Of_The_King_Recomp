#pragma once
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#ifndef _WIN32
#include <sys/types.h>
#endif

namespace rotk
{
    // The converted files are read by a few threads as soon as the game has a resource in memory, well before it draws it:
    // a level's few hundred textures and meshes, read by the game's thread in the first frame that shows them, stopped the
    // picture and the sound for up to a second.
    class LoaderThreads
    {
    public:
        static LoaderThreads &shared()
        {
            static LoaderThreads threads;
            return threads;
        }
        void run(std::function<void()> job)
        {
            {
                const std::lock_guard lock(m_mutex);
                m_jobs.push_back(std::move(job));
            }
            m_wake.notify_one();
        }

    private:
        LoaderThreads()
        {
            const unsigned cores = std::thread::hardware_concurrency();
            for (unsigned i = 0; i < (cores >= 8 ? 4u : cores >= 4 ? 2u : 1u); ++i)
                m_threads.emplace_back([this] { work(); });
        }
        ~LoaderThreads()
        {
            {
                const std::lock_guard lock(m_mutex);
                m_stop = true;
            }
            m_wake.notify_all();
            for (std::thread &t : m_threads)
                t.join();
        }
        void work()
        {
            for (;;)
            {
                std::function<void()> job;
                {
                    std::unique_lock lock(m_mutex);
                    m_wake.wait(lock, [this] { return m_stop || !m_jobs.empty(); });
                    if (m_stop)
                        return;
                    job = std::move(m_jobs.front());
                    m_jobs.pop_front();
                }
                job();
            }
        }
        std::mutex m_mutex;
        std::condition_variable m_wake;
        std::deque<std::function<void()>> m_jobs;
        std::vector<std::thread> m_threads;
        bool m_stop = false;
    };

    // Files kept once read, by key. want() and get() are the game's thread's; get() reads the file itself when no thread
    // has begun it, and waits for the one that has. `load` runs on any thread. A file that could not be read (another
    // program holding it, a drive that was away) is tried again, at most once a second: it is not missing for good.
    template <typename Key, typename T> class FileCache
    {
    public:
        using Load = std::shared_ptr<const T> (*)(const Key &);
        explicit FileCache(Load load) : m_load(load) {}
        void want(const Key &key)
        {
            std::shared_ptr<Entry> &entry = m_entries[key];
            if (entry)
                return;
            entry = std::make_shared<Entry>();
            LoaderThreads::shared().run([entry = entry, key, load = m_load] { entry->read(key, load); });
        }
        const std::shared_ptr<const T> &get(const Key &key)
        {
            std::shared_ptr<Entry> &entry = m_entries[key];
            if (!entry)
                entry = std::make_shared<Entry>();
            entry->read(key, m_load);
            if (!entry->value)
                if (const auto now = std::chrono::steady_clock::now(); now >= entry->again)
                {
                    if (entry->again != std::chrono::steady_clock::time_point{})
                        entry->value = m_load(key);
                    entry->again = now + std::chrono::seconds(1);
                }
            return entry->value;
        }

    private:
        struct Entry
        {
            void read(const Key &key, Load load)
            {
                std::call_once(once, [&] { value = load(key); });
            }
            std::once_flag once;
            std::shared_ptr<const T> value;
            std::chrono::steady_clock::time_point again{}; // the game's thread's: when a file not read is next tried
        };
        Load m_load;
        std::unordered_map<Key, std::shared_ptr<Entry>> m_entries;
    };

    // Reads the disc image ahead of the game's stream into the system's file cache (what it reads is thrown away): the
    // game's own reads are made on its thread, which a slow drive would stop in the middle of a frame.
    class DiscAhead
    {
    public:
        explicit DiscAhead(const std::string &iso) : m_file(std::fopen(iso.c_str(), "rb"))
        {
            if (m_file)
                m_thread = std::thread([this] { work(); });
        }
        ~DiscAhead()
        {
            if (!m_file)
                return;
            {
                const std::lock_guard lock(m_mutex);
                m_stop = true;
            }
            m_wake.notify_all();
            m_thread.join();
            std::fclose(m_file);
        }
        DiscAhead(const DiscAhead &) = delete;
        DiscAhead &operator=(const DiscAhead &) = delete;
        void follow(uint64_t position) // bytes: where the game reads next
        {
            {
                const std::lock_guard lock(m_mutex);
                if (position == m_position)
                    return;
                m_position = position;
            }
            m_wake.notify_all();
        }

    private:
        static constexpr uint64_t kAhead = 32u << 20; // some six seconds of a PS2's drive
        static constexpr size_t kPiece = 512u << 10;
        void work()
        {
            std::vector<char> piece(kPiece);
            uint64_t from = 0, to = 0; // what has been read
            for (;;)
            {
                {
                    std::unique_lock lock(m_mutex);
                    m_wake.wait(lock, [&] { return m_stop || (m_position != kNowhere && (m_position < from || m_position > to || to < m_position + kAhead)); });
                    if (m_stop)
                        return;
                    if (m_position < from || m_position > to)
                        from = to = m_position;
                }
#ifdef _WIN32
                const bool there = _fseeki64(m_file, static_cast<long long>(to), SEEK_SET) == 0;
#else
                const bool there = fseeko(m_file, static_cast<off_t>(to), SEEK_SET) == 0;
#endif
                if (there)
                    (void)!std::fread(piece.data(), 1, piece.size(), m_file);
                to += kPiece;
            }
        }
        static constexpr uint64_t kNowhere = ~0ull;
        std::FILE *m_file = nullptr;
        std::thread m_thread;
        std::mutex m_mutex;
        std::condition_variable m_wake;
        uint64_t m_position = kNowhere;
        bool m_stop = false;
    };
}
