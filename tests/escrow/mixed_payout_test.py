#!/usr/bin/env python3
"""Run the real session against 98bc8053 in the same output-accounted test chain."""
from pathlib import Path
import os
import re
import shlex
import subprocess
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[2]
BASE = "98bc8053"


def source(ext):
    return subprocess.check_output(
        ["git", "show", f"{BASE}:src/core/market/escrow_session.{ext}"], cwd=ROOT, text=True
    )


def main():
    # Share the interface types and give the old implementation distinct link names.
    declarations = source("hpp").split("class EscrowSession {", 1)[1].split("\n#endif", 1)[0]
    header = '#include "core/market/escrow_session.hpp"\nnamespace neroshop {\nclass EscrowSession {' + declarations
    implementation = source("cpp").replace('"escrow_session.hpp"', '"legacy_escrow_session.hpp"')
    implementation = implementation.replace('"../crypto/sha256.hpp"', '"core/crypto/sha256.hpp"')
    helpers = ("escrow_fee canonical_escrow_terms escrow_terms_hash validate_escrow_terms "
               "encode_escrow_message decode_escrow_message escrow_payouts").split()
    implementation = re.sub(r"\b(" + "|".join(helpers) + r")\b", r"legacy_\1", implementation)
    with TemporaryDirectory(prefix="escrow-mixed-") as directory:
        work = Path(directory)
        (work / "legacy_escrow_session.hpp").write_text(header.replace("EscrowSession", "LegacyEscrowSession"))
        old = work / "legacy_escrow_session.cpp"
        old.write_text(implementation.replace("EscrowSession", "LegacyEscrowSession"))
        executable = work / "mixed_payout"
        subprocess.run([
            *shlex.split(os.environ.get("CXX", "c++")), "-std=c++17", "-O2", "-DFMT_HEADER_ONLY",
            "-DESCROW_TEST_LEGACY", "-Isrc", "-Iexternal/json/single_include", "-Iexternal/fmt/include",
            "-I", work, *shlex.split(os.environ.get("CXXFLAGS", "")),
            "tests/escrow_loss_test.cpp", old, "src/core/market/escrow_session.cpp", "src/core/crypto/sha256.cpp",
            *shlex.split(os.environ.get("LDFLAGS", "")), "-lcrypto", "-o", executable,
        ], cwd=ROOT, check=True)
        subprocess.run([executable, "mixed_version_"], cwd=work, check=True)


if __name__ == "__main__":
    main()
