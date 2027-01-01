#pragma once

#ifndef MULTISIG_FILE_HPP_NEROSHOP
#define MULTISIG_FILE_HPP_NEROSHOP

// One escrow wallet on disk: the encrypted keys and the encrypted cache of the
// wallet in a single file, so that both always belong to the same moment.
// Knows nothing about Monero. The contents have to be encrypted by the caller.

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace neroshop {

// what() is a fixed code: file_in_use, file_missing, file_damaged, file_read_failed, file_write_failed
struct MultisigFileError : std::runtime_error { using std::runtime_error::runtime_error; };

class MultisigFile {
public:
    struct Contents { std::string keys, cache; };

    // Creates missing directories for the owner only and locks the file for as
    // long as this object lives. Two copies of a multisig wallet at work at the
    // same time could use the same signing nonces, which gives away the key.
    explicit MultisigFile(const std::string& path); // UTF-8
    ~MultisigFile();
    MultisigFile(const MultisigFile&) = delete;
    MultisigFile& operator=(const MultisigFile&) = delete;

    static bool exists(const std::string& path);

    Contents read() const;
    // On disk when this returns. After a crash the file has either the old or the new contents.
    void write(const Contents& contents);
private:
    std::filesystem::path path;
#if defined(_WIN32)
    void * lock = nullptr;
#else
    int lock = -1;
#endif
};

}

#endif
