"""Run from the repo root. The daemon log records who sent a frame and its size, not its content."""
from pathlib import Path
import re

node = Path("src/core/protocol/p2p/node.cpp").read_text()
lines = re.findall(r'^[ \t]*log_info\("RECEIVED from .*$', node, re.M)
assert lines
for line in lines:
    arguments = line.split('",', 1)[1].strip().removesuffix(");")
    values = [a.strip() for a in arguments.split(",")]
    assert values[0] in ("sender_ip", "sender_onion") and values[1:] == ["sender_port", "message.size()"], line.strip()
print("frame_log_test: ok")
