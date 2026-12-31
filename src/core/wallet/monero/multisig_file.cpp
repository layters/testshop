#include "multisig_file.hpp"

#include <openssl/evp.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace neroshop {

namespace {

namespace fs = std::filesystem;

const std::string file_magic = "neroshop escrow wallet 1\n";
constexpr size_t checksum_size = 32;
constexpr uint64_t max_file_size = 1ull << 30;

fs::path with_suffix(fs::path path, const char * suffix) { path += suffix; return path; }

std::string checksum(const std::string& data) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if(EVP_Digest(data.data(), data.size(), digest, &length, EVP_sha256(), nullptr) != 1 || length != checksum_size) {
        throw MultisigFileError("file_write_failed");
    }
    return std::string(reinterpret_cast<const char *>(digest), length);
}

void put_size(std::string& out, uint64_t size) {
    for(int shift = 0; shift < 64; shift += 8) out += static_cast<char>((size >> shift) & 0xff);
}

std::string take_block(const std::string& in, size_t& at, size_t end) {
    if(end - at < 8) throw MultisigFileError("file_damaged");
    uint64_t size = 0;
    for(int i = 7; i >= 0; --i) size = size << 8 | static_cast<unsigned char>(in[at + i]);
    at += 8;
    if(size > end - at) throw MultisigFileError("file_damaged");
    std::string block = in.substr(at, static_cast<size_t>(size));
    at += static_cast<size_t>(size);
    return block;
}

#if defined(_WIN32)

struct Handle {
    HANDLE value;
    ~Handle() { close(); }
    bool valid() const { return value != INVALID_HANDLE_VALUE; }
    bool close() {
        if(!valid()) return true;
        const bool ok = CloseHandle(value) != 0;
        value = INVALID_HANDLE_VALUE;
        return ok;
    }
};

// Windows keeps the access rights of the user profile directory
void make_directories(const fs::path& directory) { std::error_code error; fs::create_directories(directory, error); }

std::string read_all(const fs::path& path) {
    Handle file { CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr) };
    if(!file.valid()) throw MultisigFileError(GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? "file_missing" : "file_read_failed");
    LARGE_INTEGER size;
    if(!GetFileSizeEx(file.value, &size)) throw MultisigFileError("file_read_failed");
    if(static_cast<uint64_t>(size.QuadPart) > max_file_size) throw MultisigFileError("file_damaged");
    std::string data(static_cast<size_t>(size.QuadPart), '\0');
    for(size_t done = 0; done < data.size();) {
        DWORD count = 0;
        if(!ReadFile(file.value, &data[done], static_cast<DWORD>(data.size() - done), &count, nullptr) || count == 0) throw MultisigFileError("file_read_failed");
        done += count;
    }
    return data;
}

void write_all(const fs::path& path, const std::string& data) {
    const fs::path temporary = with_suffix(path, ".new");
    {
        Handle file { CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr) };
        if(!file.valid()) throw MultisigFileError("file_write_failed");
        for(size_t done = 0; done < data.size();) {
            DWORD count = 0;
            if(!WriteFile(file.value, data.data() + done, static_cast<DWORD>(data.size() - done), &count, nullptr) || count == 0) throw MultisigFileError("file_write_failed");
            done += count;
        }
        if(!FlushFileBuffers(file.value) || !file.close()) throw MultisigFileError("file_write_failed");
    }
    if(!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) throw MultisigFileError("file_write_failed");
}

#else

struct Descriptor {
    int value;
    ~Descriptor() { if(value >= 0) ::close(value); }
    bool close() { const int fd = value; value = -1; return ::close(fd) == 0; }
};

void make_directories(const fs::path& directory) {
    if(directory.empty() || fs::exists(directory)) return;
    make_directories(directory.parent_path());
    if(::mkdir(directory.c_str(), S_IRWXU) != 0 && errno != EEXIST) throw MultisigFileError("file_write_failed");
}

bool flush_to_disk(int fd) {
#if defined(F_FULLFSYNC)
    if(::fcntl(fd, F_FULLFSYNC) == 0) return true; // fsync() alone does not reach the disk on macOS
#endif
    return ::fsync(fd) == 0;
}

std::string read_all(const fs::path& path) {
    Descriptor file { ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW) };
    if(file.value < 0) throw MultisigFileError(errno == ENOENT ? "file_missing" : "file_read_failed");
    struct stat info;
    if(::fstat(file.value, &info) != 0 || !S_ISREG(info.st_mode)) throw MultisigFileError("file_read_failed");
    if(static_cast<uint64_t>(info.st_size) > max_file_size) throw MultisigFileError("file_damaged");
    if(info.st_mode & (S_IRWXG | S_IRWXO)) ::fchmod(file.value, S_IRUSR | S_IWUSR);
    std::string data(static_cast<size_t>(info.st_size), '\0');
    for(size_t done = 0; done < data.size();) {
        const ssize_t count = ::read(file.value, &data[done], data.size() - done);
        if(count < 0 && errno == EINTR) continue;
        if(count <= 0) throw MultisigFileError("file_read_failed");
        done += static_cast<size_t>(count);
    }
    return data;
}

void write_all(const fs::path& path, const std::string& data) {
    const fs::path temporary = with_suffix(path, ".new");
    ::unlink(temporary.c_str()); // left over from a crash
    {
        Descriptor file { ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR) };
        if(file.value < 0) throw MultisigFileError("file_write_failed");
        for(size_t done = 0; done < data.size();) {
            const ssize_t count = ::write(file.value, data.data() + done, data.size() - done);
            if(count < 0 && errno == EINTR) continue;
            if(count <= 0) throw MultisigFileError("file_write_failed");
            done += static_cast<size_t>(count);
        }
        if(!flush_to_disk(file.value) || !file.close()) throw MultisigFileError("file_write_failed");
    }
    if(::rename(temporary.c_str(), path.c_str()) != 0) throw MultisigFileError("file_write_failed");
    // the new name has to survive a power cut too
    const fs::path parent = path.has_parent_path() ? path.parent_path() : fs::path(".");
    Descriptor directory { ::open(parent.c_str(), O_RDONLY | O_CLOEXEC) };
    if(directory.value < 0 || !flush_to_disk(directory.value)) throw MultisigFileError("file_write_failed");
}

#endif

}
//-----------------------------------------------------------------------------
MultisigFile::MultisigFile(const std::string& path) : path(fs::u8path(path)) {
    const fs::path lock_path = with_suffix(this->path, ".lock");
    try { make_directories(this->path.parent_path()); } catch(const fs::filesystem_error&) { throw MultisigFileError("file_write_failed"); }
#if defined(_WIN32)
    HANDLE handle = CreateFileW(lock_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if(handle == INVALID_HANDLE_VALUE) throw MultisigFileError(GetLastError() == ERROR_SHARING_VIOLATION ? "file_in_use" : "file_write_failed");
    lock = handle;
#else
    lock = ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR);
    if(lock < 0) throw MultisigFileError("file_write_failed");
    if(::flock(lock, LOCK_EX | LOCK_NB) != 0) {
        const bool in_use = errno == EWOULDBLOCK;
        ::close(lock);
        throw MultisigFileError(in_use ? "file_in_use" : "file_write_failed");
    }
#endif
}
//-----------------------------------------------------------------------------
// The lock file stays: removing it would let two programs lock two different files
MultisigFile::~MultisigFile() {
#if defined(_WIN32)
    CloseHandle(lock);
#else
    ::close(lock);
#endif
}
//-----------------------------------------------------------------------------
bool MultisigFile::exists(const std::string& path) {
    std::error_code error;
    return fs::exists(fs::symlink_status(fs::u8path(path), error));
}
//-----------------------------------------------------------------------------
MultisigFile::Contents MultisigFile::read() const {
    const std::string data = read_all(path);
    if(data.size() < file_magic.size() + checksum_size || data.compare(0, file_magic.size(), file_magic) != 0) throw MultisigFileError("file_damaged");
    const size_t end = data.size() - checksum_size;
    if(checksum(data.substr(0, end)) != data.substr(end)) throw MultisigFileError("file_damaged");
    size_t at = file_magic.size();
    Contents contents;
    contents.keys = take_block(data, at, end);
    contents.cache = take_block(data, at, end);
    if(at != end) throw MultisigFileError("file_damaged");
    return contents;
}
//-----------------------------------------------------------------------------
void MultisigFile::write(const Contents& contents) {
    std::string data = file_magic;
    put_size(data, contents.keys.size());
    data += contents.keys;
    put_size(data, contents.cache.size());
    data += contents.cache;
    data += checksum(data);
    write_all(path, data);
}

}
