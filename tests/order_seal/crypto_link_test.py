"""Link a legacy crypto test with its CMake source group, without Qt or Monero."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
cmake = (root / "tests/CMakeLists.txt").read_text()
group = re.search(r"set\(neroshop_crypto_src\s+([^)]+)\)", cmake).group(1)
sources = group.replace("${NEROSHOP_CORE_SRC_DIR}", "src/core").split()
with tempfile.TemporaryDirectory() as temp:
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-DFMT_HEADER_ONLY",
                    "-Iexternal/json/single_include", "-Iexternal/fmt/include",
                    *shlex.split(os.environ.get("CXXFLAGS", "")),
                    "tests/sign_verify_test.cpp", *sources, "-lcrypto",
                    "-o", str(Path(temp) / "sign_verify_test")], cwd=root, check=True)
