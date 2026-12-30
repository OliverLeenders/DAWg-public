#pragma once

#include "dawg/Realtime.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace dawg
{

/**
    A background thread that builds what nodes read on the audio thread, such as wavetables and grain recordings: the
    newest request per node, one at a time. Nodes asking for the same recipe (a node in every voice slot of a voice graph)
    share what is built.

    @tparam Recipe   What a node asks for. Needs operator==; equal recipes share one product.
    @tparam Product  What is built.
*/
template <typename Recipe, typename Product>
class SnapshotBuilder
{
public:
    /**
        A node's connection to the builder: its newest request and what was built for it.
    */
    class Inbox final
    {
    public:
        /**
            The products for the audio thread.
        */
        SnapshotExchange<Product> exchange;

        /**
            Returns whether a build is waiting or running.
        */
        [[nodiscard]] bool pending() const noexcept { return m_pending.load(); }

    private:
        friend class SnapshotBuilder;

        std::optional<Recipe> m_request; // under the builder's lock
        std::atomic<bool> m_pending { false };
    };

    /**
        Builds one product, on the builder's thread. Throwing leaves the node with what it had.
    */
    using Make = std::function<std::shared_ptr<const Product> (const Recipe&)>;

    /**
        Starts the thread.

        @param make  Builds a product.
    */
    explicit SnapshotBuilder (Make make)
        : m_make (std::move (make)),
          m_thread ([this] { run(); })
    {
    }

    ~SnapshotBuilder()
    {
        {
            const std::scoped_lock lock (m_lock);
            m_stop = true;
        }

        m_wake.notify_all();
        m_thread.join();
    }

    SnapshotBuilder (const SnapshotBuilder&) = delete;
    SnapshotBuilder& operator= (const SnapshotBuilder&) = delete;
    SnapshotBuilder (SnapshotBuilder&&) = delete;
    SnapshotBuilder& operator= (SnapshotBuilder&&) = delete;

    /**
        Asks for a product; replaces a request of the same inbox that hasn't started.

        @param inbox   The node's inbox.
        @param recipe  What to build.
        @note  Any thread but the audio thread.
    */
    void request (const std::shared_ptr<Inbox>& inbox, Recipe recipe)
    {
        {
            const std::scoped_lock lock (m_lock);
            inbox->m_request = std::move (recipe);
            inbox->m_pending.store (true);

            const auto same = [&inbox] (const std::weak_ptr<Inbox>& entry) { return entry.lock() == inbox; };

            if (std::ranges::none_of (m_queue, same))
                m_queue.push_back (inbox);

            if (std::ranges::none_of (m_known, same))
                m_known.push_back (inbox);
        }

        m_wake.notify_all();
    }

    /**
        Waits until no request is waiting or running.

        @note  Any thread but the audio thread.
    */
    void waitIdle()
    {
        std::unique_lock lock (m_lock);
        m_idle.wait (lock, [this] { return m_queue.empty() && ! m_busy; });
    }

private:
    struct Cached
    {
        Recipe recipe;
        std::weak_ptr<const Product> product;
    };

    [[nodiscard]] std::shared_ptr<const Product> productFor (const Recipe& recipe)
    {
        std::erase_if (m_cache, [] (const Cached& entry) { return entry.product.expired(); });

        for (const auto& entry : m_cache)
            if (entry.recipe == recipe)
                if (auto product = entry.product.lock())
                    return product;

        auto product = m_make (recipe);
        m_cache.push_back ({ recipe, product });
        return product;
    }

    void run()
    {
        for (;;)
        {
            std::shared_ptr<Inbox> inbox;
            std::optional<Recipe> recipe;
            std::vector<std::shared_ptr<Inbox>> collect;

            {
                std::unique_lock lock (m_lock);
                m_wake.wait_for (lock, std::chrono::milliseconds (500), [this] { return m_stop || ! m_queue.empty(); });

                if (m_stop)
                    return;

                if (m_queue.empty())
                {
                    // Now and then, free what the audio threads retired.
                    std::erase_if (m_known, [] (const auto& entry) { return entry.expired(); });

                    for (const auto& entry : m_known)
                        if (auto alive = entry.lock())
                            collect.push_back (std::move (alive));
                }
                else
                {
                    inbox = m_queue.front().lock();
                    m_queue.erase (m_queue.begin());

                    if (inbox != nullptr)
                    {
                        recipe = std::move (inbox->m_request);
                        inbox->m_request.reset();
                    }

                    m_busy = recipe.has_value();
                }
            }

            for (const auto& entry : collect)
                entry->exchange.collectGarbage();

            collect.clear();

            if (recipe.has_value())
            {
                try
                {
                    inbox->exchange.publish (productFor (*recipe));
                }
                catch (...) // NOLINT(bugprone-empty-catch): a failed build leaves the last product playing
                {
                }
            }

            {
                const std::scoped_lock lock (m_lock);
                m_busy = false;

                if (inbox != nullptr && ! inbox->m_request.has_value())
                    inbox->m_pending.store (false);
            }

            inbox.reset(); // a node gone meanwhile is freed here, not under the lock
            m_idle.notify_all();
        }
    }

    Make m_make;
    std::mutex m_lock;
    std::condition_variable m_wake;
    std::condition_variable m_idle;
    std::vector<std::weak_ptr<Inbox>> m_queue;
    std::vector<std::weak_ptr<Inbox>> m_known;
    std::vector<Cached> m_cache; // the builder's thread only
    bool m_busy = false;
    bool m_stop = false;
    std::thread m_thread; // last, so that everything it uses is there when it starts
};

} // namespace dawg
