// Secure, atomic output-file creation, secure input opening, and lightweight
// stream adapters used by both the compressor and the decompressor.
#pragma once

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <fcntl.h>
    #include <io.h>
    #include <sys/stat.h>
    #define PBGZ_READ _read
    #define PBGZ_WRITE _write
    #define PBGZ_CLOSE _close
#else
    #include <fcntl.h>
    #include <signal.h>
    #include <sys/stat.h>
    #include <unistd.h>
    #define PBGZ_READ ::read
    #define PBGZ_WRITE ::write
    #define PBGZ_CLOSE ::close
#endif

namespace pbgz
{
// ---------------------------------------------------------------------------
// Output handling
// ---------------------------------------------------------------------------

struct OutputHandle
{
    int fd{ -1 };
    bool isStdout{ false };
    bool force{ false };
    bool sync{ true };
    std::string finalPath;
    std::string tempPath;
};

#if !defined(_WIN32)
// Best-effort cleanup of the currently active temporary file if the process is
// interrupted.  Only async-signal-safe functions are used in the handler.
inline char g_active_temp_path[4096];
inline volatile sig_atomic_t g_active_temp_path_valid = 0;

extern "C" inline void
pbgz_signal_handler(int signum)
{
    if (g_active_temp_path_valid != 0) {
        (void)::unlink(g_active_temp_path);
    }
    ::signal(signum, SIG_DFL);
    ::raise(signum);
    ::_exit(128 + signum);
}
#endif

inline void
install_signal_handlers()
{
#if !defined(_WIN32)
    struct sigaction action{};
    action.sa_handler = pbgz_signal_handler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESETHAND;
    for (const int signalNumber : { SIGINT, SIGTERM, SIGHUP }) {
        (void)::sigaction(signalNumber, &action, nullptr);
    }
    // Make broken pipes a normal write error instead of an unclean kill so the
    // temporary output is still removed by the exception path.
    struct sigaction ignore{};
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    (void)::sigaction(SIGPIPE, &ignore, nullptr);
#endif
}

inline void
register_active_temp(const std::string& path)
{
#if !defined(_WIN32)
    g_active_temp_path_valid = 0;
    if (!path.empty() && (path.size() < sizeof(g_active_temp_path))) {
        std::memcpy(g_active_temp_path, path.c_str(), path.size() + 1);
        g_active_temp_path_valid = 1;
    }
#else
    (void)path;
#endif
}

inline void
unregister_active_temp()
{
#if !defined(_WIN32)
    g_active_temp_path_valid = 0;
#endif
}

#if !defined(_WIN32)
static inline mode_t
query_umask()
{
    // Reading the umask through /proc avoids the process-global umask(2) race.
    #if defined(__linux__)
    if (FILE* file = std::fopen("/proc/self/status", "r")) {
        char line[256];
        while (std::fgets(line, sizeof(line), file) != nullptr) {
            if (std::strncmp(line, "Umask:", 6) == 0) {
                unsigned value = 0;
                if (std::sscanf(line + 6, "%o", &value) == 1) {
                    std::fclose(file);
                    return static_cast<mode_t>(value);
                }
            }
        }
        std::fclose(file);
    }
    #endif
    const mode_t mask = ::umask(0);
    ::umask(mask);
    return mask;
}

inline mode_t
current_umask()
{
    // The umask does not change during a CLI run, so query it only once.
    static const mode_t mask = query_umask();
    return mask;
}
#endif

inline void
sync_parent_directory(const std::string& path)
{
#if !defined(_WIN32)
    // fsync the file itself is not enough: the rename/link also needs to be
    // durable, which requires syncing the containing directory.
    const std::filesystem::path parent = std::filesystem::path(path).parent_path();
    const std::string directory = parent.empty() ? std::string(".") : parent.string();
    int flags = O_RDONLY;
    #ifdef O_DIRECTORY
    flags |= O_DIRECTORY;
    #endif
    const int fd = ::open(directory.c_str(), flags);
    if (fd >= 0) {
        (void)::fsync(fd);
        ::close(fd);
    }
#else
    (void)path;
#endif
}

#if defined(_WIN32)
inline std::string
random_temp_suffix()
{
    std::random_device device;
    std::mt19937_64 generator(device());
    static const char hex[] = "0123456789abcdef";
    const uint64_t value = generator();
    std::string suffix;
    suffix.reserve(16);
    for (int i = 0; i < 16; ++i) {
        suffix.push_back(hex[(value >> (i * 4)) & 0xFU]);
    }
    return suffix;
}
#endif

// std::filesystem reports a missing path with different error categories on
// different platforms: generic_category(ENOENT) on POSIX/MinGW-GCC and
// system_category(ERROR_FILE_NOT_FOUND) on Windows libc++.  Treat both as
// "the destination does not exist yet".
inline bool
is_missing_path_error(const std::error_code& error)
{
    if (!error) {
        return false;
    }
    if (error == std::errc::no_such_file_or_directory) {
        return true;
    }
#if defined(_WIN32)
    if (error.category() == std::system_category()) {
        return (error.value() == ERROR_FILE_NOT_FOUND)
            || (error.value() == ERROR_PATH_NOT_FOUND);
    }
#endif
    return false;
}

inline OutputHandle
open_output_secure(const std::string& path, bool force, bool sync = true)
{
    OutputHandle handle;
    handle.sync = sync;
    if (path.empty()) {
        handle.isStdout = true;
#if defined(_WIN32)
        handle.fd = _fileno(stdout);
#else
        handle.fd = ::fileno(stdout);
#endif
        static bool stdoutBufferConfigured = false;
        if (!stdoutBufferConfigured) {
            // Optional performance tuning; default stdio buffering is fine.
            (void)std::setvbuf(stdout, nullptr, _IOFBF, 1U << 20);
            stdoutBufferConfigured = true;
        }
        return handle;
    }

    handle.force = force;
    handle.finalPath = path;

    std::error_code statusError;
    const auto status = std::filesystem::symlink_status(path, statusError);
    if (statusError && !is_missing_path_error(statusError)) {
        throw std::runtime_error("cannot inspect output '" + path + "': " + statusError.message());
    }
    if (!statusError && std::filesystem::exists(status)) {
        if (std::filesystem::is_directory(status)) {
            throw std::runtime_error("output is a directory: " + path);
        }
        if (!force) {
            throw std::runtime_error("output exists: " + path + " (use -f)");
        }
    }

#if defined(_WIN32)
    for (int attempt = 0; attempt < 32; ++attempt) {
        const std::string candidate = path + ".tmp." + random_temp_suffix();
        handle.fd = _open(candidate.c_str(),
                          _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT,
                          _S_IREAD | _S_IWRITE);
        if (handle.fd >= 0) {
            handle.tempPath = candidate;
            break;
        }
        if (errno != EEXIST) {
            throw std::runtime_error(
                "cannot create temporary output: " + std::string(std::strerror(errno)));
        }
    }
    if (handle.fd < 0) {
        throw std::runtime_error("cannot create temporary output near: " + path);
    }
#else
    std::string temporary = path + ".tmp.XXXXXX";
    std::vector<char> temporaryBuffer(temporary.begin(), temporary.end());
    temporaryBuffer.push_back('\0');
    handle.fd = ::mkstemp(temporaryBuffer.data());
    if (handle.fd < 0) {
        throw std::runtime_error(
            "cannot create temporary output: " + std::string(std::strerror(errno)));
    }
    handle.tempPath = temporaryBuffer.data();

    const mode_t mask = current_umask();
    (void)::fchmod(handle.fd, static_cast<mode_t>(0666 & ~mask));
#endif

    return handle;
}

inline FILE*
output_stream(OutputHandle& handle)
{
    if (handle.isStdout) {
        return stdout;
    }
    if (handle.fd < 0) {
        throw std::runtime_error("output file descriptor is not open");
    }
#if defined(_WIN32)
    FILE* file = _fdopen(handle.fd, "wb");
#else
    FILE* file = ::fdopen(handle.fd, "wb");
#endif
    if (file == nullptr) {
        PBGZ_CLOSE(handle.fd);
        handle.fd = -1;
        throw std::runtime_error("cannot open output stream");
    }
    handle.fd = -1;  // Ownership moved to FILE*.
    // A larger stream buffer avoids extra write() calls for irregular block
    // sizes.  glibc already bypasses small buffers for large writes, so this is
    // mainly a low-risk micro-optimization.
    (void)std::setvbuf(file, nullptr, _IOFBF, 1U << 20);
    register_active_temp(handle.tempPath);
    return file;
}

inline void
sync_output_fd(int fd)
{
    if (fd < 0) {
        return;
    }
#if defined(_WIN32)
    (void)_commit(fd);
#else
    (void)::fsync(fd);
#endif
}

inline void
finish_output(FILE*& file, const OutputHandle& handle)
{
    if (file == nullptr) {
        return;
    }
    if (std::fflush(file) != 0) {
        throw std::runtime_error("failed to flush output");
    }
    if (!handle.isStdout) {
        if (handle.sync) {
#if defined(_WIN32)
            sync_output_fd(_fileno(file));
#else
            sync_output_fd(::fileno(file));
#endif
        }
        FILE* closed = file;
        file = nullptr;
        if (std::fclose(closed) != 0) {
            throw std::runtime_error("failed to close output");
        }
    }
}

inline void
close_output(OutputHandle& handle)
{
    if ((handle.fd >= 0) && !handle.isStdout) {
        PBGZ_CLOSE(handle.fd);
        handle.fd = -1;
    }
}

inline void
abort_output(OutputHandle& handle)
{
    close_output(handle);
    unregister_active_temp();
    if (!handle.tempPath.empty()) {
        std::error_code error;
        std::filesystem::remove(handle.tempPath, error);
        handle.tempPath.clear();
    }
}

inline void
commit_output(OutputHandle& handle)
{
    if (handle.isStdout || handle.tempPath.empty()) {
        return;
    }

    std::error_code error;
    if (!handle.force) {
        std::error_code statusError;
        const auto status = std::filesystem::symlink_status(handle.finalPath, statusError);
        if (!statusError && std::filesystem::exists(status)) {
            abort_output(handle);
            throw std::runtime_error("output exists: " + handle.finalPath + " (use -f)");
        }
        // A missing destination is not an error for an atomic, no-replace
        // commit; other status errors are worth reporting.
        if (statusError && !is_missing_path_error(statusError)) {
            abort_output(handle);
            throw std::runtime_error(
                "cannot inspect output '" + handle.finalPath + "': " + statusError.message());
        }
    }

#if defined(_WIN32)
    // MoveFileEx without REPLACE_EXISTING is a no-overwrite commit; with it the
    // replacement is a single filesystem operation instead of remove+rename.
    DWORD flags = MOVEFILE_WRITE_THROUGH;
    if (handle.force) {
        flags |= MOVEFILE_REPLACE_EXISTING;
    }
    if (!MoveFileExA(handle.tempPath.c_str(), handle.finalPath.c_str(), flags)) {
        error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
    }
#else
    if (handle.force) {
        if (::rename(handle.tempPath.c_str(), handle.finalPath.c_str()) != 0) {
            error = std::error_code(errno, std::generic_category());
        }
    } else {
        // link() provides an atomic no-replace commit on POSIX filesystems.
        if (::link(handle.tempPath.c_str(), handle.finalPath.c_str()) != 0) {
            error = std::error_code(errno, std::generic_category());
        } else {
            (void)::unlink(handle.tempPath.c_str());
        }
    }
#endif

    if (error) {
        abort_output(handle);
        throw std::runtime_error(
            "cannot commit output '" + handle.finalPath + "': " + error.message());
    }
    if (handle.sync) {
        sync_parent_directory(handle.finalPath);
    }
    unregister_active_temp();
    handle.tempPath.clear();
}


// ---------------------------------------------------------------------------
// Input handling
// ---------------------------------------------------------------------------

class InputHandle
{
public:
    InputHandle() = default;
    explicit InputHandle(int fd) : m_fd(fd) {}

    ~InputHandle() { reset(); }

    InputHandle(const InputHandle&) = delete;
    InputHandle& operator=(const InputHandle&) = delete;

    InputHandle(InputHandle&& other) noexcept : m_fd(other.m_fd) { other.m_fd = -1; }

    InputHandle&
    operator=(InputHandle&& other) noexcept
    {
        if (this != &other) {
            reset();
            m_fd = other.m_fd;
            other.m_fd = -1;
        }
        return *this;
    }

    int fd() const noexcept { return m_fd; }

    void
    reset() noexcept
    {
        if (m_fd >= 0) {
            PBGZ_CLOSE(m_fd);
            m_fd = -1;
        }
    }

private:
    int m_fd{ -1 };
};

// Open an input without following symlinks and verify that it is a regular
// file.  Callers must use the returned descriptor instead of reopening the
// path, otherwise the symlink check becomes a TOCTOU race.
inline InputHandle
open_input_secure(const std::string& path)
{
#if defined(_WIN32)
    const HANDLE handle = CreateFileA(path.c_str(),
                                      GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr,
                                      OPEN_EXISTING,
                                      FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN,
                                      nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        throw std::runtime_error(
            "cannot open " + path + " (error " + std::to_string(GetLastError()) + ")");
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info)
        || ((info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0)) {
        CloseHandle(handle);
        throw std::runtime_error(path + ": not a regular file (symlinks are not followed)");
    }
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(handle);
        throw std::runtime_error("cannot use input handle: " + path);
    }
    return InputHandle(fd);
#else
    int flags = O_RDONLY;
    #ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
    #endif
    #ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
    #endif
    const int fd = ::open(path.c_str(), flags);
    if (fd < 0) {
        if (errno == ELOOP) {
            throw std::runtime_error(path + ": not a regular file (symlinks are not followed)");
        }
        throw std::runtime_error("cannot open " + path + ": " + std::strerror(errno));
    }
    struct stat status{};
    if ((::fstat(fd, &status) != 0) || !S_ISREG(status.st_mode)) {
        ::close(fd);
        throw std::runtime_error(path + ": not a regular file");
    }
    #if defined(__linux__)
    (void)::posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
    #endif
    return InputHandle(fd);
#endif
}

struct FileSnapshot
{
    bool valid{ false };
    uint64_t size{ 0 };
    uint64_t inode{ 0 };
    uint64_t device{ 0 };
    int64_t mtimeSeconds{ 0 };
    long mtimeNanoseconds{ 0 };
    int64_t ctimeSeconds{ 0 };
    long ctimeNanoseconds{ 0 };
};

inline FileSnapshot
file_snapshot(int fd)
{
    FileSnapshot snapshot;
    if (fd < 0) {
        return snapshot;
    }
#if defined(_WIN32)
    struct _stat64 status{};
    if (_fstat64(fd, &status) == 0) {
        snapshot.valid = true;
        snapshot.size = static_cast<uint64_t>(status.st_size);
        snapshot.inode = static_cast<uint64_t>(status.st_ino);
        snapshot.device = static_cast<uint64_t>(status.st_dev);
        snapshot.mtimeSeconds = status.st_mtime;
        snapshot.ctimeSeconds = status.st_ctime;
    }
#else
    struct stat status{};
    if (::fstat(fd, &status) == 0) {
        snapshot.valid = true;
        snapshot.size = static_cast<uint64_t>(status.st_size);
        snapshot.inode = static_cast<uint64_t>(status.st_ino);
        snapshot.device = static_cast<uint64_t>(status.st_dev);
    #if defined(__APPLE__)
        snapshot.mtimeSeconds = status.st_mtimespec.tv_sec;
        snapshot.mtimeNanoseconds = status.st_mtimespec.tv_nsec;
        snapshot.ctimeSeconds = status.st_ctimespec.tv_sec;
        snapshot.ctimeNanoseconds = status.st_ctimespec.tv_nsec;
    #else
        snapshot.mtimeSeconds = status.st_mtim.tv_sec;
        snapshot.mtimeNanoseconds = status.st_mtim.tv_nsec;
        snapshot.ctimeSeconds = status.st_ctim.tv_sec;
        snapshot.ctimeNanoseconds = status.st_ctim.tv_nsec;
    #endif
    }
#endif
    return snapshot;
}

inline bool
file_snapshot_changed(int fd, const FileSnapshot& before)
{
    const FileSnapshot after = file_snapshot(fd);
    if (!before.valid || !after.valid) {
        return true;
    }
    return (before.size != after.size)
        || (before.inode != after.inode)
        || (before.device != after.device)
        || (before.mtimeSeconds != after.mtimeSeconds)
        || (before.mtimeNanoseconds != after.mtimeNanoseconds)
        || (before.ctimeSeconds != after.ctimeSeconds)
        || (before.ctimeNanoseconds != after.ctimeNanoseconds);
}

// Used before deleting the input: only remove the path if it still refers to
// the inode that was actually read.
inline bool
path_refers_to_snapshot(const std::string& path, const FileSnapshot& snapshot)
{
#if defined(_WIN32)
    (void)path;
    (void)snapshot;
    return true;  // Best effort; Windows file identity handling is weaker.
#else
    if (!snapshot.valid) {
        return false;
    }
    struct stat status{};
    if (::lstat(path.c_str(), &status) != 0) {
        return false;
    }
    if (!S_ISREG(status.st_mode)) {
        return false;
    }
    return (static_cast<uint64_t>(status.st_ino) == snapshot.inode)
        && (static_cast<uint64_t>(status.st_dev) == snapshot.device);
#endif
}

struct InputCheck
{
    bool unchanged{ false };
    FileSnapshot snapshot{};
};

// A read-only stream buffer around an already-open file descriptor.  This
// keeps the input bound to the descriptor that passed the symlink check.
class FdInputStreamBuf : public std::streambuf
{
public:
    explicit
    FdInputStreamBuf(int fd) :
        m_fd(fd),
        m_buffer(1U << 20)
    {
        setg(m_buffer.data(), m_buffer.data(), m_buffer.data());
    }

protected:
    int_type
    underflow() override
    {
        if (gptr() < egptr()) {
            return traits_type::to_int_type(*gptr());
        }
        for (;;) {
            const auto bytes = PBGZ_READ(m_fd, m_buffer.data(), m_buffer.size());
            if (bytes < 0) {
                if (errno == EINTR) {
                    continue;
                }
                throw std::runtime_error(
                    std::string("failed to read input: ") + std::strerror(errno));
            }
            if (bytes == 0) {
                return traits_type::eof();
            }
            setg(m_buffer.data(), m_buffer.data(), m_buffer.data() + bytes);
            return traits_type::to_int_type(*gptr());
        }
    }

    std::streamsize
    xsgetn(char* destination, std::streamsize count) override
    {
        std::streamsize total = 0;

        // Drain anything already inside the internal buffer first.
        const std::streamsize buffered = egptr() - gptr();
        if (buffered > 0) {
            const std::streamsize toCopy = std::min(buffered, count);
            traits_type::copy(destination, gptr(), static_cast<size_t>(toCopy));
            gbump(static_cast<int>(toCopy));
            destination += toCopy;
            total += toCopy;
        }

        if (total == count) {
            return total;
        }

        // For a block-sized read, bypass the internal buffer and read directly
        // into the caller's destination.  This avoids one full copy per block
        // and keeps the main thread ahead of the compression workers.
        constexpr std::streamsize directThreshold = 16 * 1024;
        if ((count - total) >= directThreshold) {
            while (total < count) {
                const auto bytes = PBGZ_READ(
                    m_fd, destination, static_cast<size_t>(count - total));
                if (bytes < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    throw std::runtime_error(
                        std::string("failed to read input: ") + std::strerror(errno));
                }
                if (bytes == 0) {
                    break;
                }
                total += bytes;
                destination += bytes;
            }
            return total;
        }

        // Small read: refill the internal buffer and serve from it.
        while (total < count) {
            const auto bytes = PBGZ_READ(m_fd, m_buffer.data(), m_buffer.size());
            if (bytes < 0) {
                if (errno == EINTR) {
                    continue;
                }
                throw std::runtime_error(
                    std::string("failed to read input: ") + std::strerror(errno));
            }
            if (bytes == 0) {
                break;
            }
            setg(m_buffer.data(), m_buffer.data(), m_buffer.data() + bytes);
            const std::streamsize toCopy = std::min<std::streamsize>(bytes, count - total);
            traits_type::copy(destination, m_buffer.data(), static_cast<size_t>(toCopy));
            gbump(static_cast<int>(toCopy));
            destination += toCopy;
            total += toCopy;
        }
        return total;
    }

private:
    int m_fd;
    std::vector<char> m_buffer;
};


// ---------------------------------------------------------------------------
// Output stream buffer
// ---------------------------------------------------------------------------

class FileStreamBuf : public std::streambuf
{
public:
    explicit
    FileStreamBuf(FILE* file) :
        m_file(file)
    {
    }

protected:
    int
    sync() override
    {
        return std::fflush(m_file) == 0 ? 0 : -1;
    }

    std::streamsize
    xsputn(const char* data, std::streamsize size) override
    {
        return static_cast<std::streamsize>(
            std::fwrite(data, 1, static_cast<size_t>(size), m_file));
    }

    int_type
    overflow(int_type character) override
    {
        if (traits_type::eq_int_type(character, traits_type::eof())) {
            return traits_type::not_eof(character);
        }
        return std::fputc(traits_type::to_char_type(character), m_file) == EOF
                   ? traits_type::eof()
                   : character;
    }

private:
    FILE* m_file;
};

}  // namespace pbgz
