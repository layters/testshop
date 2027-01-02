"""Run the DHT request and reply paths offline with protoc and libprotobuf."""
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
protocol = root / "src/core/protocol"
node = (protocol / "p2p/node.cpp").read_text()
rpc = (protocol / "rpc/protobuf.cpp").read_text()


def function(source, name):
    return re.search(r"^\S[^\n]* " + name + r"\([^\n]*\n.*?^}", source, re.M | re.S).group()


# Use the same methods as the daemon without starting its network or wallet.
methods = ["send_put", "send_ping", "send_get", "send_find_node", "send_get_providers",
           "add_provider", "remove_provider", "get_providers", "handle_tor_message",
           "handle_reticulum_message"]
for name in ["handle_reply", "ping_peer"]:
    if "Node::" + name + "(" in node:
        methods.append(name)

with tempfile.TemporaryDirectory() as tmp:
    build = Path(tmp)
    subprocess.run([os.getenv("PROTOC", "protoc"), "-I", root / "proto", "--cpp_out=" + tmp,
                    root / "proto/message.proto"], check=True, timeout=10)
    (build / "methods.inc").write_text(
        "namespace rpc {\n" + function(rpc, "protobuf_process") + "\n}\n" +
        "\n".join(function(node, "Node::" + name) for name in methods))
    flags = ["-lprotobuf"]
    if shutil.which("pkg-config"):
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "protobuf"], text=True, timeout=10))
    exe = build / "replies"
    subprocess.run([os.getenv("CXX", "c++"), "-std=c++17", "-pthread", "-DNEROSHOP_USE_PROTOBUF",
                    "-I", build, "-I", protocol, root / "tests/protobuf_replies_test.cpp",
                    build / "message.pb.cc", *flags, "-o", exe], check=True, timeout=90)
    raise SystemExit(subprocess.run([exe], timeout=10).returncode)
