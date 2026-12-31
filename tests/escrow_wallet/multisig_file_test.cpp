// multisig_file_test <empty work directory>
// Checks the escrow wallet file on its own, without monero. Exit code 0: all passed.

#include "core/wallet/monero/multisig_file.hpp"

#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>

namespace fs = std::filesystem;
using neroshop::MultisigFile;
using neroshop::MultisigFileError;

namespace {

void check(bool ok, const std::string& what) {
    if(!ok) throw std::runtime_error("CHECK FAILED: " + what);
    std::cout << "  ok: " << what << std::endl;
}

void fails(const std::string& code, const std::string& what, const std::function<void()>& action) {
    std::string got = "no error";
    try { action(); } catch(const MultisigFileError& error) { got = error.what(); }
    check(got == code, what + " [" + got + "]");
}

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void spit(const fs::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << data;
}

void run(const fs::path& directory) {
    const fs::path path = directory / "a" / fs::u8path("b\xc3\xa9") / "order.escrow"; // non-ASCII directory
    const std::string name = path.u8string();
    const std::string binary("\0\n\r\xff keys", 9);
    check(!MultisigFile::exists(name), "nothing there at first");
    {
        MultisigFile file(name);
        fails("file_missing", "reading before the first write", [&] { file.read(); });
        file.write({ binary, "" });
        check(MultisigFile::exists(name), "the file exists");
        check(file.read().keys == binary && file.read().cache.empty(), "binary and empty parts come back unchanged");
        file.write({ "second", std::string(3000000, 'x') });
        check(file.read().keys == "second" && file.read().cache.size() == 3000000, "a second write replaces the first");
        check(!fs::exists(name + ".new"), "no temporary file is left");
        fails("file_in_use", "a second user of the same file", [&] { MultisigFile other(name); });
    }
    MultisigFile file(name);
    check(file.read().keys == "second", "free again after closing");

    spit(fs::u8path(name + ".new"), "half written before a crash");
    check(file.read().keys == "second", "a crash during a write keeps the old contents");
    file.write({ "third", "cache" });
    check(file.read().keys == "third", "and the next write works");

    const std::string good = slurp(path);
    for(size_t size : { size_t(0), size_t(10), good.size() / 2, good.size() - 1 }) {
        spit(path, good.substr(0, size));
        fails("file_damaged", "cut to " + std::to_string(size) + " bytes", [&] { file.read(); });
    }
    for(size_t at : { size_t(0), size_t(26), good.size() / 2, good.size() - 1 }) {
        std::string bad = good;
        bad[at] ^= 1;
        spit(path, bad);
        fails("file_damaged", "one bit changed at " + std::to_string(at), [&] { file.read(); });
    }
    spit(path, good + "x");
    fails("file_damaged", "one byte too many", [&] { file.read(); });
    spit(path, good);
    check(file.read().cache == "cache", "control: the original bytes are fine");

#if !defined(_WIN32)
    const auto mode = [](const fs::path& p) { return static_cast<unsigned>(fs::status(p).permissions()) & 0777; };
    file.write({ "k", "c" });
    check(mode(path) == 0600 && mode(name + ".lock") == 0600, "files are readable by the owner only");
    check(mode(path.parent_path()) == 0700 && mode(directory / "a") == 0700, "so are the new directories");
    fs::permissions(path, fs::perms(0644));
    file.read();
    check(mode(path) == 0600, "loose permissions are tightened");
    fs::permissions(path.parent_path(), fs::perms(0500));
    bool writable = true; // root ignores permissions
    { std::ofstream probe(path.parent_path() / "probe"); writable = static_cast<bool>(probe); }
    if(!writable) fails("file_write_failed", "a failed write is reported", [&] { file.write({ "lost", "" }); });
    fs::permissions(path.parent_path(), fs::perms(0700));
    check(file.read().keys == "k", "and the old contents are still there");
    fs::create_symlink(path, directory / "link");
    MultisigFile link((directory / "link").u8string());
    fails("file_read_failed", "symbolic links are not followed", [&] { link.read(); });
#endif
}

}

int main(int argc, char** argv) {
    if(argc != 2) { std::cerr << "usage: multisig_file_test <empty work directory>\n"; return 2; }
    try {
        run(fs::u8path(argv[1]));
        std::cout << "RESULT multisig_file PASS" << std::endl;
        return 0;
    } catch(const std::exception& error) {
        std::cout << "RESULT multisig_file FAIL " << error.what() << std::endl;
        return 1;
    }
}
