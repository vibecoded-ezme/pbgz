// pbgz: decompression.  Single-threaded paths use zlib-ng's gzip stream API;
// parallel file decompression uses rapidgzip's parallel reader.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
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

#include <zlib.h>
#include "rapidgzip.hpp"
#include <filereader/Standard.hpp>

#include "pbgz_io.hpp"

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
        buffer.resize(4U << 20);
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

}  // namespace detail


class Decompressor
{
public:
    explicit
    Decompressor(size_t threads = 1,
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
            gzFile gzip = gzdopen(inputFd, "rb");
            if (gzip == nullptr) {
                PBGZ_CLOSE_FD(inputFd);
                throw std::runtime_error("cannot open gzip stream for stdin");
            }

            detail::copy_gzip_stream(gzip, file, "stdin", m_maxOutputSize);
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

        // BGZF decompresses better with smaller chunks; auto-select a smaller
        // default for BGZF unless the user explicitly chose one.
        size_t effectiveChunkSize = m_chunkSize;
        if (!m_chunkSizeExplicit && isBgzf) {
            effectiveChunkSize = 256U * 1024U;
        }

        bool useParallel = m_threads > 1;
        if (useParallel) {
            const size_t fourMiB = 4U << 20;
            const size_t scaledThreshold =
                (effectiveChunkSize > (std::numeric_limits<size_t>::max() / 4))
                    ? std::numeric_limits<size_t>::max()
                    : effectiveChunkSize * 4;
            const size_t threshold = std::max(fourMiB, scaledThreshold);
            if (result.snapshot.valid && (result.snapshot.size < threshold)) {
                useParallel = false;
            }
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