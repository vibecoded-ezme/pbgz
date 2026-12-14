// pbgz: parallel BGZF decompression.
//
// Every BGZF block is an independent deflate stream, so blocks do not need
// rapidgzip's two-stage marker/window reconstruction.  This implements a
// bounded pipeline instead:
//
//   reader (caller thread) --work--> workers (libdeflate), writing in order
//
// Blocks are decoded out of order into a small ring of output slots.  The
// worker that completes the next block in file order writes it (and any
// following slots that are already decoded), so output order is preserved for
// both regular files and pipes without a dedicated writer thread.
#pragma once

#include <algorithm>
#include <cerrno>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <libdeflate.h>

#include "pbgz_io.hpp"

namespace pbgz
{
namespace detail
{

constexpr size_t BGZF_PARALLEL_HEADER_SIZE = 18;
constexpr size_t BGZF_PARALLEL_MAX_BLOCK_SIZE = 65536;
constexpr size_t BGZF_PARALLEL_MAX_PAYLOAD = 65536;

inline void
write_all_fd(int fd, const uint8_t* data, size_t size)
{
    size_t done = 0;
    while (done < size) {
        const auto written = PBGZ_WRITE(fd, data + done, size - done);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw std::runtime_error(
                std::string("failed to write decompressed output: ") + std::strerror(errno));
        }
        if (written == 0) {
            throw std::runtime_error("failed to write decompressed output");
        }
        done += static_cast<size_t>(written);
    }
}

class BgzfParallelDecoder
{
public:
    BgzfParallelDecoder(int inFd,
                        int outFd,
                        size_t threads,
                        std::string name,
                        size_t maxOutputSize) :
        m_inFd(inFd),
        m_outFd(outFd),
        m_name(std::move(name)),
        m_maxOutputSize(maxOutputSize)
    {
        // The caller's thread does the reading, so when the user already asked
        // for every core, leave one logical CPU for it instead of adding an
        // extra thread on top of an oversubscribed machine.
        const size_t logical = std::max<size_t>(1, std::thread::hardware_concurrency());
        m_workerCount = std::max<size_t>(1, (threads >= logical) ? threads - 1 : threads);
        const size_t depth = std::max<size_t>(4, m_workerCount * 2 + 2);
        m_slotCount = depth;

        m_items.reserve(depth);
        for (size_t i = 0; i < depth; ++i) {
            auto item = std::make_unique<WorkItem>();
            item->data.resize(BGZF_PARALLEL_MAX_BLOCK_SIZE);
            m_freeItems.push_back(item.get());
            m_items.push_back(std::move(item));
        }
        m_slots.resize(depth);
        for (auto& slot : m_slots) {
            slot.data.resize(BGZF_PARALLEL_MAX_BLOCK_SIZE);
        }
    }

    void
    run()
    {
        std::vector<std::thread> workers;
        workers.reserve(m_workerCount);

        bool readerFailed = false;
        std::string readerError;
        try {
            for (size_t i = 0; i < m_workerCount; ++i) {
                workers.emplace_back(&BgzfParallelDecoder::workerLoop, this);
            }
            readLoop();
        } catch (const std::exception& error) {
            readerFailed = true;
            readerError = error.what();
            abort();
        } catch (...) {
            readerFailed = true;
            readerError = "decompression failed: " + m_name;
            abort();
        }

        for (auto& worker : workers) {
            worker.join();
        }

        // Every block is normally written by the worker that decoded it.  This
        // only has an effect if an error interrupted the normal flow.
        drainReadySlots();

        if (readerFailed) {
            throw std::runtime_error(readerError);
        }
        if (!m_error.empty()) {
            throw std::runtime_error(m_error);
        }
        if (!m_abort && (m_writeIndex != m_totalBlocks)) {
            throw std::runtime_error("decompression failed: " + m_name);
        }
    }

private:
    struct WorkItem
    {
        std::vector<uint8_t> data;
        size_t size{ 0 };
        size_t outSize{ 0 };
        uint64_t index{ 0 };
    };

    struct Slot
    {
        std::vector<uint8_t> data;
        size_t size{ 0 };
        bool ready{ false };
    };

    WorkItem*
    acquireItem()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_itemCv.wait(lock, [this] { return m_abort || !m_freeItems.empty(); });
        if (m_abort) {
            return nullptr;
        }
        WorkItem* item = m_freeItems.back();
        m_freeItems.pop_back();
        return item;
    }

    void
    releaseItem(WorkItem* item) noexcept
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_freeItems.push_back(item);
        }
        m_itemCv.notify_one();
    }

    WorkItem*
    popWork()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_workCv.wait(lock,
                      [this] { return m_abort || m_inputDone || !m_pending.empty(); });
        if (m_pending.empty()) {
            return nullptr;
        }
        WorkItem* item = m_pending.front();
        m_pending.pop_front();
        return item;
    }

    bool
    waitForSlot(uint64_t index)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_slotCv.wait(lock, [&] {
            return m_abort || (index < m_writeIndex + m_slotCount);
        });
        return !m_abort;
    }

    void
    abort() noexcept
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_abort = true;
            m_inputDone = true;
        }
        m_workCv.notify_all();
        m_itemCv.notify_all();
        m_slotCv.notify_all();
    }

    void
    setError(std::string message) noexcept
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_error.empty()) {
                m_error = std::move(message);
            }
        }
        abort();
    }

    // Write every block that is decoded and next in file order.  Only one
    // thread may run this at a time; callers hold m_writeMutex.
    void
    drainReadySlots() noexcept
    {
        for (;;) {
            size_t size = 0;
            uint64_t index = 0;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_abort || (m_writeIndex >= m_totalBlocks)
                    || !m_slots[m_writeIndex % m_slotCount].ready) {
                    return;
                }
                index = m_writeIndex;
                size = m_slots[index % m_slotCount].size;
            }

            try {
                write_all_fd(m_outFd, m_slots[index % m_slotCount].data.data(), size);
            } catch (const std::exception& error) {
                setError(error.what());
                return;
            } catch (...) {
                setError("failed to write decompressed output");
                return;
            }

            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_slots[index % m_slotCount].ready = false;
                m_writeIndex = index + 1;
            }
            m_slotCv.notify_all();
        }
    }

    void
    readLoop()
    {
        uint64_t index = 0;
        size_t totalOutput = 0;

        for (;;) {
            WorkItem* item = acquireItem();
            if (item == nullptr) {
                return;
            }

            size_t got = 0;
            while (got < BGZF_PARALLEL_HEADER_SIZE) {
                const auto r = PBGZ_READ(m_inFd,
                                         item->data.data() + got,
                                         BGZF_PARALLEL_HEADER_SIZE - got);
                if (r < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    releaseItem(item);
                    throw std::runtime_error("failed to read input: " + m_name);
                }
                if (r == 0) {
                    break;
                }
                got += static_cast<size_t>(r);
            }

            if (got == 0) {
                releaseItem(item);
                break;
            }
            if (got < BGZF_PARALLEL_HEADER_SIZE) {
                releaseItem(item);
                throw std::runtime_error("input is not gzip/BGZF data: " + m_name);
            }

            const uint8_t* header = item->data.data();
            const size_t xlen = static_cast<size_t>(header[10])
                                | (static_cast<size_t>(header[11]) << 8);
            if (header[0] != 0x1f || header[1] != 0x8b || header[2] != 0x08
                || header[3] != 0x04 || xlen < 6 || header[12] != 'B'
                || header[13] != 'C' || header[14] != 2 || header[15] != 0) {
                releaseItem(item);
                throw std::runtime_error("input is not gzip/BGZF data: " + m_name);
            }

            const size_t blockSize =
                (static_cast<size_t>(header[16])
                 | (static_cast<size_t>(header[17]) << 8)) + 1;
            if (blockSize < BGZF_PARALLEL_HEADER_SIZE + 8
                || blockSize > BGZF_PARALLEL_MAX_BLOCK_SIZE) {
                releaseItem(item);
                throw std::runtime_error("input is not gzip/BGZF data: " + m_name);
            }

            size_t done = BGZF_PARALLEL_HEADER_SIZE;
            while (done < blockSize) {
                const auto r = PBGZ_READ(m_inFd,
                                         item->data.data() + done,
                                         blockSize - done);
                if (r < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    releaseItem(item);
                    throw std::runtime_error("failed to read input: " + m_name);
                }
                if (r == 0) {
                    releaseItem(item);
                    throw std::runtime_error("input is not gzip/BGZF data: " + m_name);
                }
                done += static_cast<size_t>(r);
            }

            const uint8_t* tail = item->data.data() + blockSize - 4;
            const size_t outSize = static_cast<size_t>(tail[0])
                                   | (static_cast<size_t>(tail[1]) << 8)
                                   | (static_cast<size_t>(tail[2]) << 16)
                                   | (static_cast<size_t>(tail[3]) << 24);
            if (outSize > BGZF_PARALLEL_MAX_PAYLOAD) {
                releaseItem(item);
                throw std::runtime_error("decompression failed: " + m_name);
            }
            if ((m_maxOutputSize != 0)
                && ((totalOutput > m_maxOutputSize)
                    || (outSize > m_maxOutputSize - totalOutput))) {
                releaseItem(item);
                throw std::runtime_error(
                    "decompressed output exceeds the configured limit: " + m_name);
            }
            totalOutput += outSize;

            item->size = blockSize;
            item->outSize = outSize;
            item->index = index++;

            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_pending.push_back(item);
                m_totalBlocks = index;
            }
            m_workCv.notify_one();
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_inputDone = true;
        }
        m_workCv.notify_all();
    }

    void
    workerLoop()
    {
        libdeflate_decompressor* decompressor = libdeflate_alloc_decompressor();
        if (decompressor == nullptr) {
            setError("failed to allocate decompressor: " + m_name);
            return;
        }

        try {
            for (;;) {
                WorkItem* item = popWork();
                if (item == nullptr) {
                    break;
                }
                if (!waitForSlot(item->index)) {
                    releaseItem(item);
                    break;
                }

                Slot& slot = m_slots[item->index % m_slotCount];
                size_t actualOut = 0;
                const auto result = libdeflate_gzip_decompress(decompressor,
                                                               item->data.data(),
                                                               item->size,
                                                               slot.data.data(),
                                                               slot.data.size(),
                                                               &actualOut);
                if (result != LIBDEFLATE_SUCCESS || actualOut != item->outSize) {
                    releaseItem(item);
                    setError("decompression failed: " + m_name);
                    break;
                }

                bool nextInLine = false;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    slot.size = actualOut;
                    slot.ready = true;
                    nextInLine = (item->index == m_writeIndex);
                }
                releaseItem(item);

                if (nextInLine) {
                    std::lock_guard<std::mutex> writeLock(m_writeMutex);
                    drainReadySlots();
                }
            }
        } catch (const std::exception& error) {
            setError(error.what());
        } catch (...) {
            setError("decompression failed: " + m_name);
        }
        libdeflate_free_decompressor(decompressor);
    }

    int m_inFd;
    int m_outFd;
    std::string m_name;
    size_t m_maxOutputSize;

    size_t m_workerCount{ 1 };
    size_t m_slotCount{ 4 };
    std::vector<std::unique_ptr<WorkItem>> m_items;
    std::vector<Slot> m_slots;

    std::mutex m_mutex;
    std::mutex m_writeMutex;
    std::condition_variable m_workCv;
    std::condition_variable m_itemCv;
    std::condition_variable m_slotCv;

    std::deque<WorkItem*> m_freeItems;
    std::deque<WorkItem*> m_pending;

    uint64_t m_totalBlocks{ 0 };
    uint64_t m_writeIndex{ 0 };
    bool m_inputDone{ false };
    bool m_abort{ false };
    std::string m_error;
};

}  // namespace detail
}  // namespace pbgz
