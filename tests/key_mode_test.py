"""Run from the repo root. A saved private key is readable by its owner only. POSIX only."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

if os.name != "posix":
    raise SystemExit("key_mode_test: skipped, POSIX file modes only")

source = Path("src/core/crypto/rsa.cpp").read_text().replace("\r\n", "\n")
function = re.search(r"^bool rsa_save_private_key\(.*?^}", source, re.M | re.S).group()
program = r"""
#include <cassert>
#include <filesystem>
#include <string>
#include <system_error>
#include <sys/stat.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
namespace neroshop { void log_error(const std::string&) {} void log_info(const std::string&) {} }
""" + function + r"""
int main() {
    umask(022); // the usual default, which leaves new files readable by everyone
    EVP_PKEY * key = EVP_RSA_gen(2048);
    assert(key && rsa_save_private_key(key, "account.key"));
    struct stat info {};
    assert(stat("account.key", &info) == 0 && info.st_size > 0);
    assert((info.st_mode & 0777) == 0600);
    EVP_PKEY_free(key);
}
"""
prefix = os.getenv("OPENSSL_PREFIX")
flags = ["-I" + prefix + "/include", "-L" + prefix + "/lib"] if prefix else []
with tempfile.TemporaryDirectory() as temp:
    (Path(temp) / "test.cpp").write_text(program)
    subprocess.run(["c++", "-std=c++17", "test.cpp", *flags, "-lcrypto", "-o", "test"], cwd=temp, check=True)
    subprocess.run([str(Path(temp) / "test")], cwd=temp, check=True)
print("key_mode_test: ok")
