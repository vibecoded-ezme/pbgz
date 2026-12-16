// pbgz: decompression.  Single-threaded generic gzip uses ISA-L (when
// available) or libdeflate/zlib-ng; parallel BGZF uses one libdeflate call per
// independent block, and parallel generic gzip uses rapidgzip's reader.
#pragma once

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
    #include <io.h>
    #define PBGZ_DUP _dup
    #define PBGZ_FILENO _fileno
    #define PBGZ_CLOSE_FD _close
#else
    #include <unistd.h>
    #define PBGZ_DUP dup
    #define PBGZ_FILENO fileno
    #define PBGZ_CLOSE_FD close
#endif

#if defined(PBGZ_WITH_ISAL)
    #include <igzip_lib.h>
#endif

#include <zlib.h>
#include <libdeflate.h>
#include "rapidgzip.hpp"
#include <filereader/Standard.hpp>

#include "pbgz_bgzf_parallel.hpp"
#include "pbgz_io.hpp"
#include "pidb.h"

namespace pbgz
{
namespace detail
{
inline void
copy_gzip_stream(gzFile gzip,
                 FILE* output,
                 const std::string& name,
                 size_t maxOutputSize = 0)
{
    if (gzip == nullptr) {
        throw std::runtime_error("cannot open gzip input: " + name);
    }

    std::vector<char> buffer;
    try {
        buffer.resize(1U << 20);
    } catch (...) {
        gzclose(gzip);
        throw;
    }
    // Optional; zlib-ng falls back to its default internal buffer on failure.
    (void)gzbuffer(gzip, static_cast<unsigned>(buffer.size()));

    bool checkedFormat = false;
    size_t totalOutput = 0;
    while (true) {
        const int bytes = gzread(gzip, buffer.data(), static_cast<unsigned>(buffer.size()));
        if ((bytes >= 0) && !checkedFormat) {
            checkedFormat = true;
            if (gzdirect(gzip) != 0) {
                gzclose(gzip);
                throw std::runtime_error("input is not gzip/BGZF data: " + name);
            }
        }
        if (bytes < 0) {
            int errorCode = Z_OK;
            const char* rawMessage = gzerror(gzip, &errorCode);
            const std::string message = rawMessage != nullptr ? rawMessage : name;
            gzclose(gzip);
            throw std::runtime_error("decompression failed: " + message);
        }
        if (bytes == 0) {
            break;
        }
        const auto toWrite = static_cast<size_t>(bytes);
        if ((maxOutputSize != 0)
            && ((totalOutput > maxOutputSize) || (toWrite > maxOutputSize - totalOutput))) {
            gzclose(gzip);
            throw std::runtime_error("decompressed output exceeds the configured limit: " + name);
        }
        totalOutput += toWrite;
        if (std::fwrite(buffer.data(), 1, toWrite, output)
            != static_cast<size_t>(bytes)) {
            gzclose(gzip);
            throw std::runtime_error("failed to write decompressed output");
        }
    }
    gzclose(gzip);
}

inline void
copy_bgzf_libdeflate(int fd,
                     FILE* output,
                     const std::string& name,
                     size_t maxOutputSize = 0)
{
    auto* decompressor = libdeflate_alloc_decompressor();
    if (decompressor == nullptr) {
        throw std::runtime_error("failed to allocate decompressor: " + name);
    }

    try {
        unsigned char outbuf[65536];
        size_t totalOutput = 0;

        for (;;) {
            unsigned char header[18];
            size_t got = 0;
            while (got < 18) {
                ssize_t r = PBGZ_READ(fd, header + got, 18 - got);
                if (r < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    throw std::runtime_error("failed to read input: " + name);
                }
                if (r == 0) {
                    if (got == 0) {
                        libdeflate_free_decompressor(decompressor);
                        return;
                    }
                    throw std::runtime_error("input is not gzip/BGZF data: " + name);
                }
                got += static_cast<size_t>(r);
            }

            if (header[0] != 0x1f || header[1] != 0x8b || header[2] != 0x08
                || header[3] != 0x04) {
                throw std::runtime_error("input is not gzip/BGZF data: " + name);
            }
            const uint16_t xlen = static_cast<uint16_t>(header[10])
                                  | (static_cast<uint16_t>(header[11]) << 8);
            if (xlen < 6 || header[12] != 66 || header[13] != 67
                || header[14] != 2 || header[15] != 0) {
                throw std::runtime_error("input is not gzip/BGZF data: " + name);
            }
            const uint16_t bsize = static_cast<uint16_t>(header[16])
                                   | (static_cast<uint16_t>(header[17]) << 8);
            if (bsize < 18 + 8 - 1) {
                throw std::runtime_error("input is not gzip/BGZF data: " + name);
            }

            const size_t blockSize = static_cast<size_t>(bsize) + 1;
            if (blockSize > 65536) {
                throw std::runtime_error("input is not gzip/BGZF data: " + name);
            }

            std::vector<unsigned char> block(blockSize);
            std::memcpy(block.data(), header, 18);

            size_t done = 18;
            while (done < blockSize) {
                ssize_t r = PBGZ_READ(fd, block.data() + done, blockSize - done);
                if (r < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    throw std::runtime_error("failed to read input: " + name);
                }
                if (r == 0) {
                    throw std::runtime_error("input is not gzip/BGZF data: " + name);
                }
                done += static_cast<size_t>(r);
            }

            size_t actualIn = 0;
            size_t actualOut = 0;
            const auto result = libdeflate_gzip_decompress_ex(
                decompressor,
                block.data(),
                blockSize,
                outbuf,
                sizeof(outbuf),
                &actualIn,
                &actualOut);

            if (result != LIBDEFLATE_SUCCESS) {
                throw std::runtime_error("decompression failed: " + name);
            }
            if (actualIn != blockSize) {
                throw std::runtime_error("input is not gzip/BGZF data: " + name);
            }

            if ((maxOutputSize != 0)
                && ((totalOutput > maxOutputSize)
                    || (actualOut > maxOutputSize - totalOutput))) {
                throw std::runtime_error(
                    "decompressed output exceeds the configured limit: " + name);
            }
            if (std::fwrite(outbuf, 1, actualOut, output) != actualOut) {
                throw std::runtime_error("failed to write decompressed output");
            }
            totalOutput += actualOut;
        }

        libdeflate_free_decompressor(decompressor);
    } catch (...) {
        libdeflate_free_decompressor(decompressor);
        throw;
    }
}

inline void
copy_gzip_libdeflate(int fd,
                     FILE* output,
                     const std::string& name,
                     size_t maxOutputSize = 0)
{
#if defined(_WIN32)
    const long long fileSize = _lseeki64(fd, 0, SEEK_END);
    if (fileSize < 0) {
        throw std::runtime_error("failed to read input: " + name);
    }
    (void)_lseeki64(fd, 0, SEEK_SET);
#else
    const off_t fileSize = ::lseek(fd, 0, SEEK_END);
    if (fileSize < 0) {
        throw std::runtime_error("failed to read input: " + name);
    }
    (void)::lseek(fd, 0, SEEK_SET);
#endif

    if (fileSize < 20) {
        throw std::runtime_error("input is not gzip/BGZF data: " + name);
    }

    std::vector<unsigned char> compressed(static_cast<size_t>(fileSize));
    size_t readDone = 0;
    while (readDone < static_cast<size_t>(fileSize)) {
        const auto r = PBGZ_READ(fd, compressed.data() + readDone,
                                 static_cast<size_t>(fileSize) - readDone);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw std::runtime_error("failed to read input: " + name);
        }
        if (r == 0) {
            throw std::runtime_error("failed to read input: " + name);
        }
        readDone += static_cast<size_t>(r);
    }

    if (compressed[0] != 0x1f || compressed[1] != 0x8b) {
        throw std::runtime_error("input is not gzip/BGZF data: " + name);
    }

    auto* decompressor = libdeflate_alloc_decompressor();
    if (decompressor == nullptr) {
        throw std::runtime_error("failed to allocate decompressor: " + name);
    }

    try {
        const unsigned char* inPtr = compressed.data();
        size_t inRemaining = compressed.size();

        size_t uncompressedSize =
            static_cast<size_t>(compressed[compressed.size() - 4])
            | (static_cast<size_t>(compressed[compressed.size() - 3]) << 8)
            | (static_cast<size_t>(compressed[compressed.size() - 2]) << 16)
            | (static_cast<size_t>(compressed[compressed.size() - 1]) << 24);
        if (uncompressedSize == 0) {
            uncompressedSize = 1;
        }

        size_t maxUncompressedSize = uncompressedSize;
        if (compressed.size() <= PTRDIFF_MAX / 1032) {
            maxUncompressedSize = compressed.size() * 1032;
        } else {
            maxUncompressedSize = PTRDIFF_MAX;
        }
        if (uncompressedSize > maxUncompressedSize) {
            uncompressedSize = maxUncompressedSize;
        }

        std::vector<unsigned char> outbuf;
        size_t totalOutput = 0;

        while (inRemaining != 0) {
            if (outbuf.empty()) {
                outbuf.resize(uncompressedSize);
            }

            size_t actualIn = 0;
            size_t actualOut = 0;
            const auto result = libdeflate_gzip_decompress_ex(
                decompressor,
                inPtr,
                inRemaining,
                outbuf.data(),
                outbuf.size(),
                &actualIn,
                &actualOut);

            if (result == LIBDEFLATE_INSUFFICIENT_SPACE) {
                if (outbuf.size() >= maxUncompressedSize) {
                    throw std::runtime_error(
                        "decompressed output exceeds the configured limit: " + name);
                }
                size_t nextSize = outbuf.size() * 2;
                if (nextSize > maxUncompressedSize) {
                    nextSize = maxUncompressedSize;
                }
                if (nextSize <= outbuf.size()) {
                    throw std::runtime_error(
                        "decompressed output exceeds the configured limit: " + name);
                }
                outbuf.resize(nextSize);
                continue;
            }

            if (result != LIBDEFLATE_SUCCESS) {
                throw std::runtime_error("decompression failed: " + name);
            }
            if (actualIn == 0 || actualIn > inRemaining
                || actualOut > outbuf.size()) {
                throw std::runtime_error("decompression failed: " + name);
            }

            if ((maxOutputSize != 0)
                && ((totalOutput > maxOutputSize)
                    || (actualOut > maxOutputSize - totalOutput))) {
                throw std::runtime_error(
                    "decompressed output exceeds the configured limit: " + name);
            }
            if (std::fwrite(outbuf.data(), 1, actualOut, output) != actualOut) {
                throw std::runtime_error("failed to write decompressed output");
            }
            totalOutput += actualOut;

            inPtr += actualIn;
            inRemaining -= actualIn;
        }

        libdeflate_free_decompressor(decompressor);
    } catch (...) {
        libdeflate_free_decompressor(decompressor);
        throw;
    }
}

#if defined(PBGZ_WITH_ISAL)
// Streaming single-threaded gzip decompression with ISA-L.  Memory use is
// constant, so unlike the whole-file libdeflate path it works for inputs of
// any size, and it handles concatenated gzip members.
inline void
copy_gzip_isal(int fd,
               FILE* output,
               const std::string& name,
               size_t maxOutputSize = 0)
{
    struct inflate_state state;
    isal_inflate_init(&state);
    state.crc_flag = ISAL_GZIP;

    std::vector<uint8_t> input;
    std::vector<uint8_t> out;
    try {
        input.resize(1U << 20);
        out.resize(1U << 20);
    } catch (...) {
        throw std::runtime_error("failed to allocate decompression buffers: " + name);
    }

    bool sawEndOfFile = false;
    bool sawCompleteMember = false;
    bool memberInProgress = true;
    size_t totalOutput = 0;

    for (;;) {
        if (state.avail_in == 0 && !sawEndOfFile) {
            int r = 0;
            do {
                r = static_cast<int>(PBGZ_READ(fd, input.data(), input.size()));
            } while (r < 0 && errno == EINTR);
            if (r < 0) {
                throw std::runtime_error("failed to read input: " + name);
            }
            if (r == 0) {
                sawEndOfFile = true;
            }
            state.next_in = input.data();
            state.avail_in = static_cast<uint32_t>(r);
        }

        if (state.avail_in == 0 && sawEndOfFile) {
            if (!memberInProgress) {
                // The input ended exactly at a member boundary.
                break;
            }
            throw std::runtime_error((sawCompleteMember || (totalOutput != 0))
                                         ? "decompression failed: " + name
                                         : "input is not gzip/BGZF data: " + name);
        }

        memberInProgress = true;
        state.next_out = out.data();
        state.avail_out = static_cast<uint32_t>(out.size());
        const int result = isal_inflate(&state);
        const size_t produced = out.size() - state.avail_out;

        if (result < 0 || result == ISAL_NEED_DICT) {
            if (!sawCompleteMember && (totalOutput == 0)
                && (result == ISAL_INVALID_WRAPPER
                    || result == ISAL_UNSUPPORTED_METHOD)) {
                throw std::runtime_error("input is not gzip/BGZF data: " + name);
            }
            throw std::runtime_error("decompression failed: " + name);
        }

        if ((maxOutputSize != 0)
            && ((totalOutput > maxOutputSize)
                || (produced > maxOutputSize - totalOutput))) {
            throw std::runtime_error(
                "decompressed output exceeds the configured limit: " + name);
        }
        if (produced != 0) {
            totalOutput += produced;
            if (std::fwrite(out.data(), 1, produced, output) != produced) {
                throw std::runtime_error("failed to write decompressed output");
            }
        }

        if (state.block_state == ISAL_BLOCK_FINISH) {
            // Concatenated members are allowed: start the next gzip stream.
            sawCompleteMember = true;
            memberInProgress = false;
            isal_inflate_reset(&state);
            state.crc_flag = ISAL_GZIP;
            continue;
        }
    }
}
#endif

inline bool
is_bgzf(int fd)
{
    uint8_t header[18];
#if defined(_WIN32)
    const long saved = _lseek(fd, 0, SEEK_CUR);
    _lseek(fd, 0, SEEK_SET);
    const int r = _read(fd, header, 18);
    _lseek(fd, saved, SEEK_SET);
#else
    const off_t saved = ::lseek(fd, 0, SEEK_CUR);
    ::lseek(fd, 0, SEEK_SET);
    const ssize_t r = ::read(fd, header, 18);
    ::lseek(fd, saved, SEEK_SET);
#endif
    if (r != 18) {
        return false;
    }
    if (header[0] != 0x1f || header[1] != 0x8b || header[2] != 0x08
        || header[3] != 0x04) {
        return false;
    }
    const uint16_t xlen = static_cast<uint16_t>(header[10])
                          | (static_cast<uint16_t>(header[11]) << 8);
    if (xlen < 6) {
        return false;
    }
    if (header[12] != 66 || header[13] != 67 || header[14] != 2
        || header[15] != 0) {
        return false;
    }
    const uint16_t bsize = static_cast<uint16_t>(header[16])
                           | (static_cast<uint16_t>(header[17]) << 8);
    if (bsize < 18 + 8 - 1) {
        return false;
    }
    return true;
}


// ---------------------------------------------------------------------------
// pidb pigz -i GZIP backend
// ---------------------------------------------------------------------------

struct PidbDecodeState
{
    libdeflate_decompressor* decompressor{ nullptr };
};

inline int
pidb_worker_init(void** state, uint32_t workerIndex, void* userdata)
{
    (void)workerIndex;
    (void)userdata;
    auto* s = new (std::nothrow) PidbDecodeState();
    if (s == nullptr) {
        return -1;
    }
    s->decompressor = libdeflate_alloc_decompressor();
    if (s->decompressor == nullptr) {
        delete s;
        return -2;
    }
    *state = s;
    return 0;
}

inline void
pidb_worker_free(void* state, uint32_t workerIndex, void* userdata)
{
    (void)workerIndex;
    (void)userdata;
    auto* s = static_cast<PidbDecodeState*>(state);
    if (s != nullptr) {
        if (s->decompressor != nullptr) {
            libdeflate_free_decompressor(s->decompressor);
        }
        delete s;
    }
}

inline int
pidb_inflate_ex(
    const void* input,
    size_t inputSize,
    void* output,
    size_t outputCapacity,
    size_t* actualInput,
    size_t* actualOutput,
    uint64_t blockIndex,
    void* workerState,
    void* userdata)
{
    (void)blockIndex;
    (void)userdata;
    auto* s = static_cast<PidbDecodeState*>(workerState);
    if (s == nullptr || s->decompressor == nullptr) {
        return 1;
    }
    size_t actualIn = 0;
    size_t actualOut = 0;
    const enum libdeflate_result result = libdeflate_deflate_decompress_ex(
        s->decompressor, input, inputSize, output, outputCapacity,
        &actualIn, &actualOut);
    if (result == LIBDEFLATE_INSUFFICIENT_SPACE) {
        return PIDB_BACKEND_INSUFFICIENT_OUTPUT;
    }
    if (result != LIBDEFLATE_SUCCESS) {
        return static_cast<int>(result);
    }
    *actualInput = actualIn;
    *actualOutput = actualOut;
    return 0;
}

inline int
pidb_inflate_exact(
    const void* input,
    size_t inputSize,
    void* output,
    size_t outputSize,
    size_t* actualOutput,
    void* workerState,
    void* userdata)
{
    size_t actualIn = 0;
    size_t actualOut = 0;
    const int result = pidb_inflate_ex(
        input, inputSize, output, outputSize, &actualIn, &actualOut,
        0, workerState, userdata);
    if (result != 0 || actualIn != inputSize || actualOut != outputSize) {
        return result != 0 ? result : 100;
    }
    *actualOutput = actualOut;
    return 0;
}

inline uint32_t
pidb_crc32(uint32_t crc, const void* data, size_t size, void* userdata)
{
    (void)userdata;
    return libdeflate_crc32(crc, data, size);
}

inline pidb_backend
pidb_libdeflate_backend()
{
    pidb_backend backend{};
    backend.capabilities = static_cast<uint32_t>(
        PIDB_BACKEND_CAP_INFLATE
        | PIDB_BACKEND_CAP_INFLATE_EX
        | PIDB_BACKEND_CAP_CRC32
        | PIDB_BACKEND_CAP_WORKER_STATE);
    backend.inflate = pidb_inflate_exact;
    backend.inflate_ex = pidb_inflate_ex;
    backend.worker_init = pidb_worker_init;
    backend.worker_free = pidb_worker_free;
    backend.crc32 = pidb_crc32;
    backend.userdata = nullptr;
    return backend;
}

inline void
seek_fd_start(int fd)
{
#if defined(_WIN32)
    (void)_lseeki64(fd, 0, SEEK_SET);
#else
    (void)::lseek(fd, 0, SEEK_SET);
#endif
}

// Scan a seekable descriptor for the pigz -i synchronization marker. This is
// only a fast format hint: the pidb GZIP adapter performs full validation.
inline bool
is_pigz_independent_fd(int fd, size_t fileSize)
{
    static const uint8_t marker[9] = {
        0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0x00, 0xff, 0xff
    };
    constexpr size_t BUFFER_SIZE = 256U * 1024U;
    std::vector<uint8_t> buffer(BUFFER_SIZE + 8);
    size_t carry = 0;
    size_t total = 0;
    seek_fd_start(fd);
    while (total < fileSize) {
        size_t want = std::min(BUFFER_SIZE, fileSize - total);
        uint8_t* target = buffer.data() + carry;
        size_t got = 0;
        while (got < want) {
            const auto n = PBGZ_READ(fd, target + got, want - got);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                seek_fd_start(fd);
                return false;
            }
            if (n == 0) {
                break;
            }
            got += static_cast<size_t>(n);
        }
        if (got == 0) {
            break;
        }
        const size_t available = carry + got;
        const uint8_t* data = buffer.data();
        size_t scan = 0;
        while (scan + 9 <= available) {
            const uint8_t* hit = static_cast<const uint8_t*>(
                std::memchr(data + scan, 0, available - 9 - scan + 1));
            if (hit == nullptr) {
                break;
            }
            const size_t pos = static_cast<size_t>(hit - data);
            if (std::memcmp(hit, marker, 9) == 0) {
                seek_fd_start(fd);
                return true;
            }
            scan = pos + 1;
        }
        carry = std::min<size_t>(available, 8);
        std::memmove(buffer.data(), buffer.data() + (available - carry), carry);
        total += got;
    }
    seek_fd_start(fd);
    return false;
}

inline bool
read_all_fd(int fd, size_t fileSize, std::vector<uint8_t>& data)
{
    data.resize(fileSize);
    seek_fd_start(fd);
    size_t done = 0;
    while (done < fileSize) {
        const auto n = PBGZ_READ(fd, data.data() + done, fileSize - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            seek_fd_start(fd);
            return false;
        }
        if (n == 0) {
            seek_fd_start(fd);
            return false;
        }
        done += static_cast<size_t>(n);
    }
    seek_fd_start(fd);
    return true;
}

struct PidbGzipInput
{
    bool applicable{ false };
    std::vector<uint8_t> data;
};

inline PidbGzipInput
load_pidb_gzip_input(int fd, size_t fileSize)
{
    constexpr uint64_t maxPidbInput = 512ULL << 20;
    PidbGzipInput result;
    if (fileSize == 0 || fileSize > maxPidbInput) {
        return result;
    }
    try {
        if (!read_all_fd(fd, fileSize, result.data)) {
            return PidbGzipInput{};
        }
    } catch (const std::bad_alloc&) {
        return PidbGzipInput{};
    }
    static const uint8_t marker[9] = {
        0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0x00, 0xff, 0xff
    };
    bool foundMarker = false;
    size_t scan = 0;
    while (scan + 9 <= result.data.size()) {
        const uint8_t* hit = static_cast<const uint8_t*>(
            std::memchr(result.data.data() + scan, 0,
                        result.data.size() - 9 - scan + 1));
        if (hit == nullptr) {
            break;
        }
        const size_t pos = static_cast<size_t>(hit - result.data.data());
        if (std::memcmp(hit, marker, 9) == 0) {
            foundMarker = true;
            break;
        }
        scan = pos + 1;
    }
    if (!foundMarker) {
        return PidbGzipInput{};
    }
    result.applicable = true;
    return result;
}

struct PidbStreamSink
{
    int fd{ -1 };
    size_t maxOutputSize{ 0 };
    size_t totalOutput{ 0 };
    bool limitExceeded{ false };
    bool writeFailed{ false };
};

inline int
pidb_stream_write(void* userdata, const void* data, size_t size)
{
    auto* sink = static_cast<PidbStreamSink*>(userdata);
    if ((sink->maxOutputSize != 0)
        && ((sink->totalOutput > sink->maxOutputSize)
            || (size > sink->maxOutputSize - sink->totalOutput))) {
        sink->limitExceeded = true;
        return -1;
    }
    const auto* bytes = static_cast<const unsigned char*>(data);
    size_t done = 0;
    while (done < size) {
        const auto written = PBGZ_WRITE(sink->fd, bytes + done, size - done);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            sink->writeFailed = true;
            return -1;
        }
        if (written == 0) {
            sink->writeFailed = true;
            return -1;
        }
        done += static_cast<size_t>(written);
    }
    sink->totalOutput += size;
    return 0;
}

}  // namespace detail


class Decompressor
{
public:
    explicit
    Decompressor(size_t threads = 0,
                 size_t chunkSize = 1U << 20,
                 size_t maxOutputSize = 0,
                 bool sync = true,
                 bool chunkSizeExplicit = false) :
        m_threads(std::min<size_t>(64,
            threads == 0 ? std::max(1U, std::thread::hardware_concurrency()) : threads)),
        m_chunkSize(chunkSize),
        m_maxOutputSize(maxOutputSize),
        m_sync(sync),
        m_chunkSizeExplicit(chunkSizeExplicit)
    {
    }

    void
    decompress_stdin() const
    {
        auto output = open_output_secure("", false, m_sync);
        FILE* file = output_stream(output);
        try {
            const int inputFd = PBGZ_DUP(PBGZ_FILENO(stdin));
            if (inputFd < 0) {
                throw std::runtime_error("cannot duplicate stdin");
            }
#if defined(PBGZ_WITH_ISAL)
            try {
                detail::copy_gzip_isal(inputFd, file, "stdin", m_maxOutputSize);
            } catch (...) {
                PBGZ_CLOSE_FD(inputFd);
                throw;
            }
            PBGZ_CLOSE_FD(inputFd);
#else
            gzFile gzip = gzdopen(inputFd, "rb");
            if (gzip == nullptr) {
                PBGZ_CLOSE_FD(inputFd);
                throw std::runtime_error("cannot open gzip stream for stdin");
            }

            detail::copy_gzip_stream(gzip, file, "stdin", m_maxOutputSize);
#endif
            finish_output(file, output);
            commit_output(output);
        } catch (...) {
            abort_output(output);
            throw;
        }
    }

    // Returns whether the input was left unchanged while it was read.  The
    // caller must not delete the input unless this is true and the path still
    // refers to the same inode.
    InputCheck
    decompress_file(const std::string& inputPath,
                    const std::string& outputPath,
                    bool               force = false) const
    {
        auto input = open_input_secure(inputPath);
        InputCheck result;
        result.snapshot = file_snapshot(input.fd());

        const bool isBgzf = detail::is_bgzf(input.fd());

        if (!isBgzf && result.snapshot.valid) {
            const size_t inputSize = static_cast<size_t>(result.snapshot.size);
            auto candidate = detail::load_pidb_gzip_input(input.fd(), inputSize);
            if (candidate.applicable) {
                auto output = open_output_secure(outputPath, force, m_sync);
                register_active_temp(output.tempPath);
                pidb_gzip_info info{};
                detail::PidbStreamSink sink;
                sink.fd = output.fd;
                sink.maxOutputSize = m_maxOutputSize;
                pidb_result decode = PIDB_OK;
                {
                    pidb_config config{};
                    config.backend = detail::pidb_libdeflate_backend();
                    config.worker_count = static_cast<uint32_t>(
                        std::min<size_t>(m_threads, 64));
                    decode = pidb_gzip_decompress_stream(
                        &config, candidate.data.data(), candidate.data.size(),
                        detail::pidb_stream_write, &sink, &info);
                    candidate.data.clear();
                    candidate.data.shrink_to_fit();
                }
                if (decode == PIDB_OK) {
                    if (!output.isStdout && m_sync) {
                        sync_output_fd(output.fd);
                    }
                    close_output(output);
                    result.unchanged = !file_snapshot_changed(input.fd(), result.snapshot);
                    input.reset();
                    commit_output(output);
                    return result;
                }
                const bool fallback =
                    decode == PIDB_ERR_GZIP_NOT_INDEPENDENT
                    || decode == PIDB_ERR_GZIP_TRIAL_BUDGET
                    || decode == PIDB_ERR_UNSUPPORTED;
                if (sink.limitExceeded) {
                    abort_output(output);
                    throw std::runtime_error(
                        "decompressed output exceeds the configured limit");
                }
                if (fallback
                    && (sink.totalOutput == 0 || !output.isStdout)) {
                    // Speculative streaming output is discarded before the
                    // general multi-member decoder takes over.
                    abort_output(output);
                } else {
                    abort_output(output);
                    if (sink.writeFailed || decode == PIDB_ERR_OUTPUT) {
                        throw std::runtime_error(
                            "failed to write decompressed output");
                    }
                    throw std::runtime_error(
                        std::string("decompression failed: ")
                        + pidb_strerror(decode));
                }
            }
        }

        // Generic gzip parallel decoding costs more per chunk than sequential
        // decoding (rapidgzip reconstructs the window of every chunk), so it
        // starts paying off only with enough workers.  Its chunk size is
        // scaled with the input: larger chunks amortize that overhead, while
        // small inputs still need enough chunks to fill the pool.
        size_t effectiveChunkSize = m_chunkSize;
        if (!m_chunkSizeExplicit && !isBgzf) {
            const size_t scaled = (result.snapshot.valid ? result.snapshot.size : 0) / 64;
            effectiveChunkSize =
                std::clamp<size_t>(scaled, 1U << 20, 16U << 20);
        }

        bool useParallel = m_threads > 1;
        if (useParallel && !isBgzf && (m_threads <= 2)) {
            useParallel = false;
        }
        if (useParallel) {
            // BGZF blocks are independent and cheap to dispatch, so the native
            // path pays off on much smaller files than rapidgzip's.
            const size_t threshold = isBgzf
                ? (1U << 20)
                : std::max<size_t>(4U << 20, effectiveChunkSize * 4);
            if (result.snapshot.valid && (result.snapshot.size < threshold)) {
                useParallel = false;
            }
        }

        if (useParallel && isBgzf) {
            auto output = open_output_secure(outputPath, force, m_sync);
            register_active_temp(output.tempPath);
            try {
                detail::BgzfParallelDecoder decoder(input.fd(),
                                                    output.fd,
                                                    m_threads,
                                                    inputPath,
                                                    m_maxOutputSize);
                decoder.run();
                if (!output.isStdout && m_sync) {
                    sync_output_fd(output.fd);
                }
                close_output(output);
                result.unchanged = !file_snapshot_changed(input.fd(), result.snapshot);
                input.reset();
                commit_output(output);
            } catch (...) {
                abort_output(output);
                throw;
            }
            return result;
        }

        if (useParallel) {
            auto output = open_output_secure(outputPath, force, m_sync);
            register_active_temp(output.tempPath);
            try {
                std::atomic<size_t> totalOutput{ 0 };
                const auto writeChunk =
                    [fd = output.fd, maxOutputSize = m_maxOutputSize, &totalOutput](
                        const std::shared_ptr<rapidgzip::ChunkData>& chunk,
                        size_t const offset,
                        size_t const size) {
                        // Reserve the output budget before writing so that the
                        // limit is a strict upper bound even with prefetching.
                        size_t current = totalOutput.load(std::memory_order_relaxed);
                        for (;;) {
                            if ((maxOutputSize != 0)
                                && ((current > maxOutputSize)
                                    || (size > maxOutputSize - current))) {
                                throw std::runtime_error(
                                    "decompressed output exceeds the configured limit");
                            }
                            if (totalOutput.compare_exchange_weak(current,
                                                                  current + size,
                                                                  std::memory_order_relaxed)) {
                                break;
                            }
                        }
                        if (rapidgzip::writeAll(chunk, fd, offset, size) != 0) {
                            throw std::runtime_error("failed to write decompressed output");
                        }
                    };
                // rapidgzip invokes the callback on this thread and joins its
                // worker threads from the reader destructor, so throwing here
                // is safe: the reader is destroyed during unwinding before the
                // catch handler closes the output descriptor.
                rapidgzip::ParallelGzipReader<rapidgzip::ChunkData> reader(
                    std::make_unique<rapidgzip::StandardFileReader>(input.fd()),
                    m_threads,
                    effectiveChunkSize);
                reader.setKeepIndex(false);
                reader.read(writeChunk);
                if (!output.isStdout && m_sync) {
                    sync_output_fd(output.fd);
                }
                close_output(output);
                result.unchanged = !file_snapshot_changed(input.fd(), result.snapshot);
                input.reset();
                commit_output(output);
            } catch (...) {
                abort_output(output);
                throw;
            }
            return result;
        }

        auto output = open_output_secure(outputPath, force, m_sync);
        FILE* file = output_stream(output);
        try {
            if (isBgzf) {
                detail::copy_bgzf_libdeflate(input.fd(), file, inputPath, m_maxOutputSize);
            } else {
#if defined(PBGZ_WITH_ISAL)
                if (result.snapshot.valid
                    && result.snapshot.size <= (256ULL << 20)) {
                    detail::copy_gzip_libdeflate(input.fd(), file, inputPath,
                                                 m_maxOutputSize);
                } else {
                    // Constant memory and no size limit, unlike the whole-file
                    // libdeflate path.
                    detail::copy_gzip_isal(input.fd(), file, inputPath,
                                           m_maxOutputSize);
                }
#else
                if (result.snapshot.valid
                    && result.snapshot.size <= (256ULL << 20)) {
                    detail::copy_gzip_libdeflate(input.fd(), file, inputPath,
                                                 m_maxOutputSize);
                } else {
                    const int duplicate = PBGZ_DUP(input.fd());
                    if (duplicate < 0) {
                        throw std::runtime_error("cannot duplicate input descriptor");
                    }
                    gzFile gzip = gzdopen(duplicate, "rb");
                    if (gzip == nullptr) {
                        PBGZ_CLOSE_FD(duplicate);
                        throw std::runtime_error("cannot open input: " + inputPath);
                    }

                    detail::copy_gzip_stream(gzip, file, inputPath, m_maxOutputSize);
                }
#endif
            }
            finish_output(file, output);
            result.unchanged = !file_snapshot_changed(input.fd(), result.snapshot);
            input.reset();
            commit_output(output);
        } catch (...) {
            if (!output.isStdout && file != nullptr) {
                std::fclose(file);
                file = nullptr;
            }
            abort_output(output);
            throw;
        }
        return result;
    }

private:
    size_t m_threads;
    size_t m_chunkSize;
    size_t m_maxOutputSize;
    bool m_sync;
    bool m_chunkSizeExplicit;
};

}  // namespace pbgz