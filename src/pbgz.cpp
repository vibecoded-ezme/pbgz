// pbgz: parallel BGZF (libdeflate) compression and rapidgzip decompression.
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "pbgz_version.h"
#include "pbgz_compressor.hpp"
#include "pbgz_decompressor.hpp"
#include "pbgz_io.hpp"

#ifdef _WIN32
    #include <fcntl.h>
    #include <io.h>
#endif

#if defined(PBGZ_HAS_PTHREAD_SETATTR_DEFAULT_NP)
    #include <pthread.h>
#endif

namespace
{
struct Options
{
    bool decompress{ false };
    bool compress{ false };
    bool toStdout{ false };
    bool keep{ false };
    bool force{ false };
    bool sync{ true };
    bool help{ false };
    bool version{ false };
    int level{ 6 };
    size_t threads{ 0 };
    size_t blockKiB{ 1024 };
    bool blockSizeSet{ false };
    size_t maxOutputSize{ 0 };
    std::vector<std::string> files;
};

bool
ends_with(const std::string& value, const std::string& suffix)
{
    return value.size() >= suffix.size()
        && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string
decompressed_name(const std::string& input)
{
    for (const auto* suffix : { ".bgzf", ".bgz", ".gz" }) {
        if (ends_with(input, suffix)) {
            return input.substr(0, input.size() - std::string(suffix).size());
        }
    }
    return input + ".out";
}

bool
is_regular_file(const std::string& path)
{
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    return !error && std::filesystem::is_regular_file(status);
}

void
remove_input(const std::string& path)
{
    std::error_code error;
    std::filesystem::remove(path, error);
    if (error) {
        std::cerr << "pbgz: warning: could not remove " << path
                  << ": " << error.message() << "\n";
    }
}

void
remove_input_if_safe(const std::string& path,
                     const pbgz::FileSnapshot& snapshot,
                     bool unchanged)
{
    if (!unchanged) {
        std::cerr << "pbgz: warning: not removing " << path
                  << " because it changed while it was being processed\n";
        return;
    }
    if (!pbgz::path_refers_to_snapshot(path, snapshot)) {
        std::cerr << "pbgz: warning: not removing " << path
                  << " because the path no longer refers to the input file\n";
        return;
    }
    remove_input(path);
}

void
set_binary_stdio()
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
}

void
configure_thread_stack()
{
#if defined(PBGZ_HAS_PTHREAD_SETATTR_DEFAULT_NP)
    // musl defaults to a 128 KiB thread stack, which is too small for
    // rapidgzip's decoder workers (glibc already defaults to 8 MiB).
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) {
        return;
    }
    if (pthread_attr_setstacksize(&attributes, 8U << 20) == 0) {
        (void)pthread_setattr_default_np(&attributes);
    }
    (void)pthread_attr_destroy(&attributes);
#endif
}

void
print_help()
{
    std::cout <<
        "pbgz - parallel BGZF compression and decompression\n"
        "\n"
        "Usage: pbgz [options] [files]\n"
        "\n"
        "  -0 .. -12           Compression level, directly libdeflate's level (default -6)\n"
        "  -d, --decompress    Decompress\n"
        "  -z, --compress      Compress (default)\n"
        "  -c, --stdout        Write to stdout and keep input files\n"
        "  -k, --keep          Keep input files\n"
        "  -f, --force         Overwrite output files\n"
        "  -T, --threads N     Worker threads, 0..64, 0 = all cores (default)\n"
        "  -b, --block-size N  Generic gzip chunk size in KiB (default auto, max 16384)\n"
        "  -M, --max-output-size N  Maximum decompressed bytes (0 = unlimited)\n"
        "      --no-sync       Skip fsync of the output and its directory (faster, less durable)\n"
        "  -h, --help          Print this help and quit\n"
        "  -V, --version       Print version and quit\n"
        "\n"
        "With no files, pbgz reads stdin and writes stdout.  Parallel\n"
        "decompression needs a seekable file, so stdin decompression uses one thread.\n"
        "Parallel decompression starts at 1 MiB for BGZF and at max(4 MiB, 4 x block size)\n"
        "for generic gzip.\n";
}

bool
parse_unsigned(const std::string& text, size_t& value)
{
    if (text.empty()
        || !std::isdigit(static_cast<unsigned char>(text.front()))) {
        return false;
    }
    errno = 0;
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(text.c_str(), &end, 10);
    if ((errno != 0) || (end == text.c_str()) || (*end != '\0') || (parsed > SIZE_MAX)) {
        return false;
    }
    value = static_cast<size_t>(parsed);
    return true;
}

bool
is_level_option(const std::string& arg, int& level)
{
    if ((arg.size() < 2) || (arg[0] != '-')) {
        return false;
    }
    for (size_t i = 1; i < arg.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(arg[i]))) {
            return false;
        }
    }
    errno = 0;
    char* end = nullptr;
    const long parsed = std::strtol(arg.c_str() + 1, &end, 10);
    if ((errno != 0) || (end == arg.c_str() + 1) || (*end != '\0')
        || (parsed < 0) || (parsed > 12)) {
        return false;
    }
    level = static_cast<int>(parsed);
    return true;
}

bool
parse_options(int argc, char** argv, Options& options, std::string& error)
{
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];

        if (arg == "--") {
            for (++i; i < argc; ++i) {
                options.files.emplace_back(argv[i]);
            }
            break;
        }

        if (arg.size() > 2 && arg[0] == '-' && arg[1] == '-') {
            std::string name = arg.substr(2);
            std::string value;
            bool hasValue = false;
            const auto equals = name.find('=');
            if (equals != std::string::npos) {
                value = name.substr(equals + 1);
                name = name.substr(0, equals);
                hasValue = true;
            }

            if (name == "decompress") {
                options.decompress = true;
            } else if (name == "compress") {
                options.compress = true;
            } else if (name == "stdout") {
                options.toStdout = true;
            } else if (name == "keep") {
                options.keep = true;
            } else if (name == "force") {
                options.force = true;
            } else if (name == "no-sync") {
                options.sync = false;
            } else if (name == "sync") {
                options.sync = true;
            } else if (name == "help") {
                options.help = true;
            } else if (name == "version") {
                options.version = true;
            } else if ((name == "threads") || (name == "block-size")
                       || (name == "max-output-size")) {
                if (!hasValue) {
                    if (++i >= argc) {
                        error = "--" + name + " requires a value";
                        return false;
                    }
                    value = argv[i];
                }
                size_t parsed = 0;
                if (!parse_unsigned(value, parsed)) {
                    error = "invalid value for --" + name + ": " + value;
                    return false;
                }
                if (name == "threads") {
                    options.threads = parsed;
                } else if (name == "block-size") {
                    options.blockKiB = parsed;
                    options.blockSizeSet = true;
                } else {
                    options.maxOutputSize = parsed;
                }
            } else {
                error = "unknown option: " + arg;
                return false;
            }
            continue;
        }

        if (arg.size() > 1 && arg[0] == '-') {
            int level = 0;
            if (is_level_option(arg, level)) {
                options.level = level;
                continue;
            }

            for (size_t j = 1; j < arg.size(); ++j) {
                const char option = arg[j];
                switch (option) {
                case 'd': options.decompress = true; break;
                case 'z': options.compress = true; break;
                case 'c': options.toStdout = true; break;
                case 'k': options.keep = true; break;
                case 'f': options.force = true; break;
                case 'h': options.help = true; break;
                case 'V': options.version = true; break;
                case 'T':
                case 'b':
                case 'M': {
                    std::string value;
                    if (j + 1 < arg.size()) {
                        value = arg.substr(j + 1);
                        j = arg.size();
                    } else {
                        if (++i >= argc) {
                            error = std::string("option -") + option + " requires a value";
                            return false;
                        }
                        value = argv[i];
                    }
                    size_t parsed = 0;
                    if (!parse_unsigned(value, parsed)) {
                        error = std::string("invalid value for -") + option + ": " + value;
                        return false;
                    }
                    if (option == 'T') {
                        options.threads = parsed;
                    } else if (option == 'b') {
                        options.blockKiB = parsed;
                        options.blockSizeSet = true;
                    } else {
                        options.maxOutputSize = parsed;
                    }
                    break;
                }
                default:
                    error = std::string("unknown option: -") + option;
                    return false;
                }
            }
            continue;
        }

        options.files.emplace_back(arg);
    }

    if (options.decompress && options.compress) {
        error = "-d and -z are mutually exclusive";
        return false;
    }
    return true;
}
}  // namespace


int
main(int argc, char** argv)
{
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    set_binary_stdio();
    configure_thread_stack();
    pbgz::install_signal_handlers();

    Options options;
    std::string error;
    if (!parse_options(argc, argv, options, error)) {
        std::cerr << "pbgz: " << error << "\nTry `pbgz --help`.\n";
        return 1;
    }
    if (options.help) {
        print_help();
        return 0;
    }
    if (options.version) {
        std::cout << "pbgz " << PBGZ_VERSION << "\n";
        return 0;
    }

    if (options.threads > pbgz::MAX_THREADS) {
        std::cerr << "pbgz: -T must be between 0 and " << pbgz::MAX_THREADS << "\n";
        return 1;
    }
    if (options.blockKiB > (16U * 1024U)) {
        std::cerr << "pbgz: -b must not exceed 16384 KiB (16 MiB)\n";
        return 1;
    }
    if (options.blockKiB > std::numeric_limits<size_t>::max() / 1024) {
        std::cerr << "pbgz: -b value is too large\n";
        return 1;
    }
    const size_t chunkSize = std::max<size_t>(1, options.blockKiB) * 1024;
    const bool useStdin = options.files.empty()
                          || ((options.files.size() == 1) && (options.files.front() == "-"));
    if (!useStdin) {
        for (const auto& file : options.files) {
            if (file == "-") {
                std::cerr << "pbgz: '-' must be the only input\n";
                return 1;
            }
        }
    }

    try {
        if (options.decompress) {
            pbgz::Decompressor decompressor(options.threads, chunkSize, options.maxOutputSize, options.sync, options.blockSizeSet);
            if (useStdin) {
                if (options.threads > 1) {
                    std::cerr << "pbgz: stdin is not seekable; using one thread.\n";
                }
                decompressor.decompress_stdin();
                return 0;
            }
            for (const auto& input : options.files) {
                if (!is_regular_file(input)) {
                    std::cerr << "pbgz: " << input << ": not a regular file (symlinks are not followed)\n";
                    return 1;
                }
                std::string output;
                if (!options.toStdout) {
                    output = decompressed_name(input);
                    if (output.empty()) {
                        std::cerr << "pbgz: cannot derive an output name from " << input << "\n";
                        return 1;
                    }
                }
                const auto check = decompressor.decompress_file(input, output, options.force);
                if (!options.keep && !options.toStdout) {
                    remove_input_if_safe(input, check.snapshot, check.unchanged);
                }
            }
            return 0;
        }

        pbgz::ParallelBgzfCompressor compressor(options.threads, options.level);
        if (useStdin) {
            auto output = pbgz::open_output_secure("", false, options.sync);
            FILE* file = pbgz::output_stream(output);
            try {
                const int stdinFd = PBGZ_DUP(PBGZ_FILENO(stdin));
                if (stdinFd < 0) {
                    throw std::runtime_error("cannot duplicate stdin");
                }
                pbgz::InputHandle stdinHandle(stdinFd);
                pbgz::FdInputStreamBuf inputBuffer(stdinHandle.fd());
                std::istream inputStream(&inputBuffer);
                pbgz::FileStreamBuf buffer(file);
                std::ostream stream(&buffer);
                compressor.compress_stream(&inputStream, &stream);
                pbgz::finish_output(file, output);
                pbgz::commit_output(output);
            } catch (...) {
                if (!output.isStdout && file != nullptr) {
                    std::fclose(file);
                    file = nullptr;
                }
                pbgz::abort_output(output);
                throw;
            }
            return 0;
        }
        for (const auto& input : options.files) {
            if (!is_regular_file(input)) {
                std::cerr << "pbgz: " << input << ": not a regular file (symlinks are not followed)\n";
                return 1;
            }
            pbgz::InputHandle inputHandle = pbgz::open_input_secure(input);
            const pbgz::FileSnapshot snapshot = pbgz::file_snapshot(inputHandle.fd());
            pbgz::FdInputStreamBuf inputBuffer(inputHandle.fd());
            std::istream in(&inputBuffer);

            const std::string output = options.toStdout ? std::string() : (input + ".gz");
            auto outputHandle = pbgz::open_output_secure(output, options.force, options.sync);
            FILE* outputFile = pbgz::output_stream(outputHandle);
            pbgz::FileStreamBuf outputBuffer(outputFile);
            std::ostream stream(&outputBuffer);
            try {
                compressor.compress_stream(&in, &stream);
                if (pbgz::file_snapshot_changed(inputHandle.fd(), snapshot)) {
                    throw std::runtime_error(input + ": input changed while it was being read");
                }
                pbgz::finish_output(outputFile, outputHandle);
                pbgz::commit_output(outputHandle);
            } catch (...) {
                if (!outputHandle.isStdout && outputFile != nullptr) {
                    std::fclose(outputFile);
                    outputFile = nullptr;
                }
                pbgz::abort_output(outputHandle);
                throw;
            }
            inputHandle.reset();
            if (!options.keep && !options.toStdout) {
                remove_input_if_safe(input, snapshot, true);
            }
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "pbgz: " << error.what() << "\n";
        return 1;
    }
}
