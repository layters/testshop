"""Offline C++17 checks. Add --negative to run the negative controls."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--negative", action="store_true")
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
header = Path("core/market/image_transfer.hpp")
dispatcher = Path("core/protocol/rpc/image_rpc.hpp")
router = (root / "src" / dispatcher).read_text()
source = (root / "src" / header).read_text()
cases = [
    ("first-block-only", "std::string bytes;\n    bytes.reserve(r.manifest.size);",
     "return get(0);\n    std::string bytes;", ["large", "offline"]),
    ("skip-piece-check", "if (crypto::sha3_256(bytes.substr(checked, length)) != r.manifest.pieces[index]) return {};",
     "", ["corrupt"]),
    ("retry-missing", "if (reply.size() != (n + 2) / 3 * 4) return {};",
     "if (reply.size() != (n + 2) / 3 * 4) return get(bytes.size());", ["disconnect", "legacy", "offline"]),
    ("reuse-assembly", "std::string bytes;\n    bytes.reserve(r.manifest.size);",
     "static std::string bytes;\n    bytes.reserve(r.manifest.size);", ["repeat"]),
    ("charge-queue-time", "std::min({limit, deadline + delay, ready + transfer_timeout})",
     "std::min(deadline, queued + transfer_timeout)", ["queue"]),
    ("retry-provider", "!tried.insert(peer.address).second", "false", ["legacy", "offline"]),
]

with tempfile.TemporaryDirectory(dir=root) as d:
    path = Path(d)
    os.environ.update(TMPDIR=d, CLANG_MODULE_CACHE_PATH=str(path / "cache"))
    nice = ["nice", "-n", "15"]
    cxx = [*nice, os.getenv("CXX", "c++"), "-std=c++17", "-O0", "-pthread",
           "-DFMT_HEADER_ONLY", "-I", d, "-I", root / "src", "-I", root / "src/core/market",
           "-isystem", root / "external/json/single_include", "-isystem", root / "external/fmt/include"]
    libs = ["-lcrypto", "-lz"]
    if "OPENSSL_PREFIX" in os.environ:
        prefix = Path(os.environ["OPENSSL_PREFIX"])
        cxx.extend(["-I", prefix / "include"])
        libs.insert(0, "-L" + str(prefix / "lib"))

    def run(*command, **kwargs):
        return subprocess.run(command, cwd=d, timeout=60, **kwargs)

    for obj in ["tools/base64", "crypto/sha3"]:
        run(*cxx, "-c", root / f"src/core/{obj}.cpp", "-o", f"{Path(obj).name}.o", check=True)

    # Compile the real expiry check without the unrelated Boost date arithmetic.
    timestamps = (root / "src/core/tools/timestamp.cpp").read_text()
    begin = timestamps.index("bool is_expired(")
    expiry = timestamps[begin:timestamps.index("\n}", begin) + 2]
    (path / "expiry.cpp").write_text("#include <iomanip>\n#include <sstream>\n#include <ctime>\n"
                                     "namespace neroshop::timestamp {\n" + expiry + "\n}\n")
    run(*cxx, "-c", "expiry.cpp", check=True)

    def build(test):
        run(*cxx, root / "tests" / test, "base64.o", "sha3.o", "expiry.o", *libs, "-o", "probe", check=True)

    # Exercise the actual send and wait paths without linking the wallet or daemon.
    node = (root / "src/core/protocol/p2p/node.cpp").read_text()
    def method(start):
        begin = node.index(start)
        return node[begin:node.index("\n}", begin) + 2] + "\n"

    (path / "image_query.inc").write_text(method("static constexpr std::chrono::seconds TOR_SILENCE_LIMIT")
                                         + method("std::optional<std::string> Node::send_get_image(")
                                         + method("void Node::drop_tor_peer("))
    reader = method("void Node::run_tor()")
    loop = reader[reader.index("// --- Step 2: Start main loop"):]
    (path / "tor_reader.inc").write_text(
        method("void Node::drop_tor_peer(")
        + "void Node::run_tor() { TorFrames frames; TorUploads uploads(1); ThreadPool bulk(1), pool(1); int listen_fd = wake[0];\n"
        + loop)
    for test in ("images/tor_reader", "image_validation", "images/transfer", "images/receive", "images/image_rpc",
                 "images/image_query", "images/socketpair"):
        build(test + ".cpp")
        fixture = [Path(test).name] if test in ("images/transfer", "images/image_rpc") else []
        run(*nice, "./probe", *fixture, check=True)
    if not args.negative:
        raise SystemExit(0)

    # Change only disposable copies. Compilation errors and timeouts are not negative controls.
    (path / header).parent.mkdir(parents=True)
    (path / dispatcher).parent.mkdir(parents=True)
    (path / "core/protocol/p2p").symlink_to(root / "src/core/protocol/p2p", target_is_directory=True)
    timeouts = header.with_name("image_timeouts.hpp")
    (path / timeouts).symlink_to(root / "src" / timeouts)
    for name, needle, mutation, matches in cases:
        if source.count(needle) + router.count(needle) != 1:
            raise SystemExit(f"{name}: update the mutation for this new source")
        (path / header).write_text(source.replace(needle, mutation))
        (path / dispatcher).write_text(router.replace(needle, mutation))
        build("images/socketpair.cpp")
        for case in matches:
            result = run(*nice, "./probe", case, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            print(f"{name}/{case} (exit {result.returncode})\n{result.stdout}", flush=True)
            if result.returncode != 1 or "FAIL " not in result.stdout:
                raise SystemExit(f"{name}/{case} did not fail as expected")
