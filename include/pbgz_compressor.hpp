// pbgz: parallel BGZF compressor using libdeflate.
//
// The BGZF block layout follows the SAM/BAM specification:
//   gzip header (18 B, FEXTRA with the BC subfield) | raw deflate | CRC32 | ISIZE
// BSIZE is the total block size minus one.  The uncompressed block payload is
// limited to 65280 bytes so that the worst case (stored block) still fits in
// the 65536-byte BGZF limit.
#pragma once

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <istream>
#include <limits>
#include <mutex>
#include <new>
#include <ostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <malloc.h>
#else
    #include <cstdlib>
    #include <unistd.h>
#endif

#include <libdeflate.h>

namespace pbgz
{
static constexpr size_t MAX_THREADS = 64;
static constexpr size_t BGZF_BLOCK_DATA_SIZE = 65280;  // 0xFF00
static constexpr size_t BGZF_HEADER_SIZE = 18;
static constexpr size_t BGZF_FOOTER_SIZE = 8;
static constexpr size_t BGZF_MAX_BLOCK_SIZE = 65536;
static constexpr size_t BGZF_MAX_PAYLOAD =
    BGZF_MAX_BLOCK_SIZE - BGZF_HEADER_SIZE - BGZF_FOOTER_SIZE;

static const uint8_t BGZF_EOF_MARKER[28] = {
    0x1f, 0x8b, 0x08, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff,
    0x06, 0x00, 0x42, 0x43, 0x02, 0x00, 0x1b, 0x00, 0x03, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

inline void
put_u16(uint8_t* dst, uint16_t value)
{
    dst[0] = static_cast<uint8_t>(value & 0xffU);
    dst[1] = static_cast<uint8_t>((value >> 8U) & 0xffU);
}

inline void
put_u32(uint8_t* dst, uint32_t value)
{
    dst[0] = static_cast<uint8_t>(value & 0xffU);
    dst[1] = static_cast<uint8_t>((value >> 8U) & 0xffU);
    dst[2] = static_cast<uint8_t>((value >> 16U) & 0xffU);
    dst[3] = static_cast<uint8_t>((value >> 24U) & 0xffU);
}

// libdeflate does not expose its compressor size.  These are deliberately
// conservative upper bounds used only to avoid an accidental OOM when many
// high-level workers are requested.
inline size_t
estimate_compressor_memory(int level)
{
    if (level >= 10) {
        return size_t(64) << 20;
    }
    return size_t(1) << 20;
}

inline size_t
available_memory_bytes()
{
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status)) {
        return static_cast<size_t>(status.ullAvailPhys);
    }
    return 0;
#else
    long pages = 0;
    const long pageSize = ::sysconf(_SC_PAGE_SIZE);
    #if defined(_SC_AVPHYS_PAGES)
    pages = ::sysconf(_SC_AVPHYS_PAGES);
    #endif
    #if defined(_SC_PHYS_PAGES)
    if (pages <= 0) {
        pages = ::sysconf(_SC_PHYS_PAGES);
    }
    #endif
    if ((pages <= 0) || (pageSize <= 0)) {
        return 0;
    }
    const auto pagesSize = static_cast<size_t>(pages);
    const auto pageSizeSize = static_cast<size_t>(pageSize);
    if (pagesSize > std::numeric_limits<size_t>::max() / pageSizeSize) {
        return 0;
    }
    return pagesSize * pageSizeSize;
#endif
}

class AlignedBuffer
{
public:
    AlignedBuffer() = default;

    explicit
    AlignedBuffer(size_t size) :
        m_size(size)
    {
#if defined(_WIN32)
        m_data = static_cast<uint8_t*>(_aligned_malloc(size, 64));
#else
        void* pointer = nullptr;
        if (posix_memalign(&pointer, 64, size) != 0) {
            pointer = nullptr;
        }
        m_data = static_cast<uint8_t*>(pointer);
#endif
        if (m_data == nullptr) {
            throw std::bad_alloc();
        }
    }

    ~AlignedBuffer()
    {
        if (m_data != nullptr) {
#if defined(_WIN32)
            _aligned_free(m_data);
#else
            std::free(m_data);
#endif
        }
    }

    AlignedBuffer(const AlignedBuffer&) = delete;
    AlignedBuffer& operator=(const AlignedBuffer&) = delete;

    AlignedBuffer(AlignedBuffer&& other) noexcept :
        m_data(other.m_data), m_size(other.m_size)
    {
        other.m_data = nullptr;
        other.m_size = 0;
    }

    AlignedBuffer&
    operator=(AlignedBuffer&& other) noexcept
    {
        if (this != &other) {
            if (m_data != nullptr) {
#if defined(_WIN32)
                _aligned_free(m_data);
#else
                std::free(m_data);
#endif
            }
            m_data = other.m_data;
            m_size = other.m_size;
            other.m_data = nullptr;
            other.m_size = 0;
        }
        return *this;
    }

    uint8_t* data() noexcept { return m_data; }
    const uint8_t* data() const noexcept { return m_data; }
    size_t size() const noexcept { return m_size; }

private:
    uint8_t* m_data{ nullptr };
    size_t m_size{ 0 };
};


inline size_t
compress_bgzf_block(const uint8_t* src,
                    size_t         srcSize,
                    uint8_t*       dst,
                    libdeflate_compressor* compressor)
{
    // gzip header with FEXTRA, XLEN=6, subfield "BC" (BGZF), SLEN=2.
    // BSIZE is filled in at offset 16 after the block size is known.
    static const uint8_t header[16] = {
        0x1f, 0x8b, 0x08, 0x04, 0x00, 0x00, 0x00, 0x00,
        0x00, 0xff, 0x06, 0x00, 0x42, 0x43, 0x02, 0x00,
    };
    std::memcpy(dst, header, sizeof(header));

    size_t payloadSize = 0;
    const size_t compressedSize = libdeflate_deflate_compress(
        compressor, src, srcSize, dst + BGZF_HEADER_SIZE, BGZF_MAX_PAYLOAD);

    if (compressedSize > 0) {
        payloadSize = compressedSize;
    } else {
        // Incompressible block: store it as one final uncompressed deflate block.
        if (srcSize > 65535) {
            throw std::runtime_error("BGZF block too large for a stored deflate block");
        }
        dst[BGZF_HEADER_SIZE] = 1;  // BFINAL=1, BTYPE=00
        put_u16(dst + BGZF_HEADER_SIZE + 1, static_cast<uint16_t>(srcSize));
        put_u16(dst + BGZF_HEADER_SIZE + 3, static_cast<uint16_t>(~srcSize));
        std::memcpy(dst + BGZF_HEADER_SIZE + 5, src, srcSize);
        payloadSize = 5 + srcSize;
    }

    const size_t totalSize = BGZF_HEADER_SIZE + payloadSize + BGZF_FOOTER_SIZE;
    if (totalSize > BGZF_MAX_BLOCK_SIZE) {
        throw std::runtime_error("BGZF block exceeds 64 KiB");
    }
    put_u16(dst + 16, static_cast<uint16_t>(totalSize - 1));
    put_u32(dst + BGZF_HEADER_SIZE + payloadSize,
            libdeflate_crc32(0, src, srcSize));
    put_u32(dst + BGZF_HEADER_SIZE + payloadSize + 4,
            static_cast<uint32_t>(srcSize));
    return totalSize;
}


class ParallelBgzfCompressor
{
public:
    explicit
    ParallelBgzfCompressor(size_t threads = 0, int level = 6) :
        m_nThreads(std::min<size_t>(MAX_THREADS,
            threads == 0 ? std::max(1U, std::thread::hardware_concurrency()) : threads)),
        m_level(level)
    {
        if ((level < 0) || (level > 12)) {
            throw std::invalid_argument("libdeflate levels are 0..12");
        }
        if (m_nThreads == 0) {
            throw std::invalid_argument("thread count must be positive");
        }

        // Keep the request from exhausting all memory when many high-level
        // workers are combined with large compression levels.
        const size_t availableMemory = available_memory_bytes();
        if ((availableMemory != 0) && (m_nThreads > 1)) {
            const size_t perWorker = estimate_compressor_memory(level);
            const size_t budget = availableMemory - (availableMemory / 4);
            const size_t slotBytes = BGZF_BLOCK_DATA_SIZE + BGZF_MAX_BLOCK_SIZE;
            const size_t windowForEstimate = (m_nThreads * 2) + 2;
            size_t slotMemory = 0;
            if (windowForEstimate <= std::numeric_limits<size_t>::max() / slotBytes) {
                slotMemory = windowForEstimate * slotBytes;
            }
            size_t maximumThreads = 1;
            if ((perWorker != 0) && (budget > slotMemory)) {
                maximumThreads = (budget - slotMemory) / perWorker;
            }
            maximumThreads = std::max<size_t>(1, maximumThreads);
            if (maximumThreads < m_nThreads) {
                std::fprintf(stderr,
                             "pbgz: limiting threads from %zu to %zu to stay within available memory\n",
                             m_nThreads,
                             maximumThreads);
                m_nThreads = maximumThreads;
            }
        }

        // One extra-ish slot per worker keeps the workers busy while the main
        // thread reads the next block and writes completed blocks.
        m_window = (m_nThreads == 1) ? 1 : (m_nThreads * 2 + 2);
        try {
            m_workerCompressors.resize(m_nThreads, nullptr);
            for (auto& compressor : m_workerCompressors) {
                compressor = libdeflate_alloc_compressor(level);
                if (compressor == nullptr) {
                    throw std::runtime_error("libdeflate_alloc_compressor failed");
                }
            }
            m_slots.resize(m_window);
            for (auto& slot : m_slots) {
                slot.input = AlignedBuffer(BGZF_BLOCK_DATA_SIZE);
                slot.output = AlignedBuffer(BGZF_MAX_BLOCK_SIZE);
            }
        } catch (...) {
            for (auto* compressor : m_workerCompressors) {
                libdeflate_free_compressor(compressor);
            }
            throw;
        }
    }

    ~ParallelBgzfCompressor()
    {
        stop_workers();
        for (auto* compressor : m_workerCompressors) {
            libdeflate_free_compressor(compressor);
        }
    }

    ParallelBgzfCompressor(const ParallelBgzfCompressor&) = delete;
    ParallelBgzfCompressor& operator=(const ParallelBgzfCompressor&) = delete;

    void
    compress_stream(std::istream* input, std::ostream* output)
    {
        if (m_nThreads == 1) {
            compress_inline(input, output);
        } else {
            compress_parallel(input, output);
        }
    }

    size_t nThreads() const noexcept { return m_nThreads; }
    int level() const noexcept { return m_level; }

private:
    enum class SlotState
    {
        Free,
        Ready,
        Compressing,
        Done,
    };

    struct Slot
    {
        AlignedBuffer input;
        AlignedBuffer output;
        size_t inputSize{ 0 };
        size_t outputSize{ 0 };
        SlotState state{ SlotState::Free };
    };

    void
    write_eof(std::ostream* output)
    {
        output->write(reinterpret_cast<const char*>(BGZF_EOF_MARKER),
                      sizeof(BGZF_EOF_MARKER));
        output->flush();
        if (!*output) {
            throw std::runtime_error("failed to write BGZF EOF marker");
        }
    }

    void
    compress_inline(std::istream* input, std::ostream* output)
    {
        auto& slot = m_slots.front();
        while (true) {
            input->read(reinterpret_cast<char*>(slot.input.data()), BGZF_BLOCK_DATA_SIZE);
            const auto bytes = static_cast<size_t>(input->gcount());
            if (input->bad()) {
                throw std::runtime_error("failed to read input");
            }
            if (bytes == 0) {
                break;
            }
            const size_t blockSize = compress_bgzf_block(
                reinterpret_cast<const uint8_t*>(slot.input.data()),
                bytes,
                reinterpret_cast<uint8_t*>(slot.output.data()),
                m_workerCompressors.front());
            output->write(reinterpret_cast<const char*>(slot.output.data()),
                          static_cast<std::streamsize>(blockSize));
            if (!*output) {
                throw std::runtime_error("failed to write output");
            }
        }
        write_eof(output);
    }

    bool
    read_into_slot(std::istream* input, size_t index)
    {
        auto& slot = m_slots[index];
        input->read(reinterpret_cast<char*>(slot.input.data()), BGZF_BLOCK_DATA_SIZE);
        const auto bytes = static_cast<size_t>(input->gcount());
        if (input->bad()) {
            throw std::runtime_error("failed to read input");
        }
        if (bytes == 0) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_eof = true;
            }
            m_doneCondition.notify_one();
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            slot.inputSize = bytes;
            slot.state = SlotState::Ready;
            m_ready.push_back(index);
            ++m_readCount;
        }
        m_readyCondition.notify_one();
        return true;
    }

    void
    ensure_workers()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_workers.empty()) {
                return;
            }
            m_stop = false;
        }

        std::vector<std::thread> workers;
        workers.reserve(m_nThreads);
        try {
            for (size_t i = 0; i < m_nThreads; ++i) {
                workers.emplace_back([this, i] { worker_loop(i); });
            }
        } catch (...) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_stop = true;
            }
            m_readyCondition.notify_all();
            m_doneCondition.notify_all();
            for (auto& worker : workers) {
                if (worker.joinable()) {
                    worker.join();
                }
            }
            throw;
        }

        std::lock_guard<std::mutex> lock(m_mutex);
        m_workers = std::move(workers);
    }

    void
    stop_workers()
    {
        std::vector<std::thread> workers;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
            m_jobActive = false;
            workers.swap(m_workers);
        }
        m_readyCondition.notify_all();
        m_doneCondition.notify_all();
        for (auto& worker : workers) {
            if (worker.joinable()) {
                worker.join();
            }
        }
    }

    void
    worker_loop(size_t workerIndex)
    {
        while (true) {
            size_t index = 0;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_readyCondition.wait(lock, [this] {
                    return m_stop
                        || (m_jobActive && ((m_error != nullptr) || !m_ready.empty()));
                });
                if (m_stop || (m_error != nullptr)) {
                    return;
                }
                if (!m_jobActive || m_ready.empty()) {
                    continue;
                }
                index = m_ready.front();
                m_ready.pop_front();
                m_slots[index].state = SlotState::Compressing;
            }

            try {
                auto& slot = m_slots[index];
                const size_t blockSize = compress_bgzf_block(
                    reinterpret_cast<const uint8_t*>(slot.input.data()),
                    slot.inputSize,
                    reinterpret_cast<uint8_t*>(slot.output.data()),
                    m_workerCompressors[workerIndex]);
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    slot.outputSize = blockSize;
                    slot.state = SlotState::Done;
                }
                m_doneCondition.notify_one();
            } catch (...) {
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_error = std::current_exception();
                }
                m_readyCondition.notify_all();
                m_doneCondition.notify_all();
                return;
            }
        }
    }

    void
    compress_parallel(std::istream* input, std::ostream* output)
    {
        ensure_workers();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_error = nullptr;
            m_eof = false;
            m_readCount = 0;
            m_jobActive = true;
            m_ready.clear();
            for (auto& slot : m_slots) {
                slot.state = SlotState::Free;
                slot.inputSize = 0;
                slot.outputSize = 0;
            }
        }

        std::exception_ptr localError;
        try {
            for (size_t i = 0; i < m_window; ++i) {
                if (!read_into_slot(input, i)) {
                    break;
                }
            }

            size_t writeIndex = 0;
            while (true) {
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    m_doneCondition.wait(lock, [this, writeIndex] {
                        if (m_error != nullptr) {
                            return true;
                        }
                        if (writeIndex >= m_readCount) {
                            return m_eof;
                        }
                        return m_slots[writeIndex % m_window].state == SlotState::Done;
                    });
                    if ((m_error != nullptr)
                        || ((writeIndex >= m_readCount) && m_eof)) {
                        break;
                    }
                }

                const size_t slotIndex = writeIndex % m_window;
                output->write(reinterpret_cast<const char*>(m_slots[slotIndex].output.data()),
                              static_cast<std::streamsize>(m_slots[slotIndex].outputSize));
                if (!*output) {
                    throw std::runtime_error("failed to write output");
                }

                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_slots[slotIndex].state = SlotState::Free;
                }
                if (!m_eof) {
                    read_into_slot(input, slotIndex);
                }
                ++writeIndex;
            }
        } catch (...) {
            localError = std::current_exception();
        }

        std::exception_ptr fatalError;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            fatalError = m_error;
        }
        if ((localError != nullptr) || (fatalError != nullptr)) {
            stop_workers();
            if (localError != nullptr) {
                std::rethrow_exception(localError);
            }
            std::rethrow_exception(fatalError);
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_jobActive = false;
        }
        m_readyCondition.notify_all();
        m_doneCondition.notify_all();
        write_eof(output);
    }

    size_t m_nThreads;
    size_t m_window{ 0 };
    int m_level;
    std::vector<Slot> m_slots;
    std::vector<libdeflate_compressor*> m_workerCompressors;
    std::vector<std::thread> m_workers;
    std::mutex m_mutex;
    std::condition_variable m_readyCondition;
    std::condition_variable m_doneCondition;
    std::deque<size_t> m_ready;
    size_t m_readCount{ 0 };
    bool m_eof{ false };
    bool m_jobActive{ false };
    bool m_stop{ false };
    std::exception_ptr m_error;
};

}  // namespace pbgz
