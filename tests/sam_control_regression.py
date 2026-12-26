#!/usr/bin/env python3
"""Control-socket and datagram regressions against a scripted SAM router.

Run: python3 tests/sam_control_regression.py
Needs Python 3.8+, g++ and OpenSSL headers. TCP port 7656 and UDP port 7655
must be free. No live router or I2P network is used.
"""
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
DESTINATION = 'A' * 516
PRIVATE = 'A' * 884
HELLO = 'HELLO REPLY RESULT=OK VERSION=3.3\n'


class Router:
    """One TCP connection, plus the listener and the SAM UDP port."""

    def __init__(self, listener, udp):
        self.connection = listener.accept()[0]
        self.connection.settimeout(5)
        self.lines = self.connection.makefile('rb')
        self.listener = listener
        self.udp = udp
        self.client_port = None

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.lines.close()
        self.connection.close()

    def send(self, text):
        self.connection.sendall(text.encode())

    def expect(self, line):
        actual = self.lines.readline().decode().rstrip('\n')
        assert actual == line, f'expected {line!r}, got {actual!r}'

    def expect_datagram(self, destination, payload):
        assert self.udp.recv(65536) == f'3.0 control {destination}\n'.encode() + payload

    def expect_close(self):
        rest = self.lines.read()
        assert rest == b'', f'unexpected control traffic: {rest!r}'

    def open_session(self, before_status=lambda: None):
        self.expect_create(f'SESSION STATUS RESULT=OK DESTINATION={PRIVATE}\n', before_status)

    def expect_create(self, status, before_status=lambda: None):
        assert self.lines.readline().startswith(b'HELLO VERSION ')
        self.send(HELLO)
        self.expect('DEST GENERATE SIGNATURE_TYPE=7')
        self.send(f'DEST REPLY PUB={DESTINATION} PRIV={PRIVATE}\n')
        create = self.lines.readline().decode()
        assert create.startswith('SESSION CREATE STYLE=DATAGRAM '), create
        self.client_port = int(create.split(' PORT=')[1].split()[0])
        before_status()
        self.send(status)

    def accept_lookup(self, name='peer.b32.i2p'):
        """Lookups must not use the control connection: i2pd only handles the
        first of several commands that are waiting on a connection."""
        lookup = Router(self.listener, self.udp)
        assert lookup.lines.readline().startswith(b'HELLO VERSION ')
        lookup.send(HELLO)
        line = lookup.lines.readline().decode().rstrip('\n')
        lookup.name = line[len('NAMING LOOKUP NAME='):]
        assert line.startswith('NAMING LOOKUP NAME='), line
        assert name is None or lookup.name == name, line
        return lookup

    def found(self, destination='QUFB'):
        self.send(f'NAMING REPLY RESULT=OK NAME={self.name} VALUE={destination}\n')
        self.expect_close()

    def expect_no_connection(self):
        self.listener.settimeout(0.3)
        try:
            self.listener.accept()
        except socket.timeout:
            return
        raise AssertionError('unexpected connection')


def ping(router):
    router.open_session()
    router.send('PING 1766500000000\n')
    router.expect('PONG 1766500000000')
    router.send('PI')  # one line split over several TCP segments
    time.sleep(0.1)
    router.send('NG two words\r')
    time.sleep(0.1)
    router.send('\nPING\nPONG stray\nPING 4\n')  # several lines in one segment
    router.expect('PONG two words')
    router.expect('PONG')
    router.expect('PONG 4')


def ping_during_create(router):
    def before_status():
        router.send('PING early\n')
        router.expect('PONG early')
    router.open_session(before_status)


def lookup(router):
    router.open_session()
    with router.accept_lookup() as query:
        router.send('PING 1\n')  # must be answered while the lookup is pending
        router.expect('PONG 1')
        query.send('NAMING REPLY RESULT=OK NAME=peer.b32.i2p VA')
        time.sleep(0.1)
        query.send('LUE=QUFB\n')
        query.expect_close()
    router.expect_datagram('QUFB', b'first')
    router.expect_datagram('QUFB', b'\0\n\xff')  # resolved from the cache
    router.expect_datagram('QUFB', b'base64 is sent as is')
    router.expect_datagram('QkJC', b'known sender')
    router.expect_close()
    router.expect_no_connection()


def lookup_failure(router):
    router.open_session()
    with router.accept_lookup() as query:
        query.send('NAMING REPLY RESULT=KEY_NOT_FOUND NAME=peer.b32.i2p MESSAGE="not found"\n')
        query.expect_close()
    with router.accept_lookup():
        pass  # closed without an answer
    with router.accept_lookup() as query:
        query.found()
    router.expect_datagram('QUFB', b'retry')
    router.expect_close()


def late_peer(router):
    """The peer was started after us, so the router does not find it at first."""
    router.open_session()
    with router.accept_lookup() as query:
        query.send('NAMING REPLY RESULT=KEY_NOT_FOUND NAME=peer.b32.i2p\n')
        query.expect_close()
        started = time.monotonic()
    router.send('PING 1\n')  # must be answered while waiting for the next attempt
    router.expect('PONG 1')
    router.listener.settimeout(25)
    with router.accept_lookup() as query:
        # Java I2P stops looking up a key after 3 failures in 2 minutes
        assert time.monotonic() - started > 15, 'retried too fast'
        query.found()
    router.expect_datagram('QUFB', b'hello')
    router.expect_close()


def late_peer_close(router):
    router.open_session()
    with router.accept_lookup() as query:
        query.send('NAMING REPLY RESULT=KEY_NOT_FOUND NAME=peer.b32.i2p\n')
        query.expect_close()
    router.expect_close()


def lookup_timeout(router):
    router.open_session()
    with router.accept_lookup() as query:
        query.expect_close()  # never answered
    with router.accept_lookup() as query:
        query.found()
    router.expect_close()


def lookup_concurrent(router):
    router.open_session()
    # None is answered before all have arrived, so they must not wait for each other
    queries = [router.accept_lookup(None) for _ in range(16)]
    assert {q.name for q in queries} == {f'peer{i}.b32.i2p' for i in range(16)}
    for query in reversed(queries):
        with query:
            query.found('D' + query.name[4:-8])
    router.expect_close()


def router_exit(router):
    router.open_session()
    with router.accept_lookup() as query:
        router.send('SESSION STATUS RESULT=I2P_ERROR MESSAGE="PONG timeout"\n')
        router.lines.close()
        router.connection.close()
        query.expect_close()


def session_in_use(router):
    """Java I2P refuses the key of a client that was stopped a moment ago."""
    with router:
        router.expect_create('SESSION STATUS RESULT=DUPLICATED_DEST\n')
    for status in ('I2P_ERROR MESSAGE="Disconnected from router while waiting for tunnels: duplicate destination"',
                   f'OK DESTINATION={PRIVATE}'):
        with Router(router.listener, router.udp) as retry:
            assert retry.lines.readline().startswith(b'HELLO VERSION ')
            retry.send(HELLO)
            assert retry.lines.readline().startswith(b'SESSION CREATE STYLE=DATAGRAM ')
            retry.send(f'SESSION STATUS RESULT={status}\n')
            retry.expect_close()


def close_while_pending(router):
    router.open_session()
    with router.accept_lookup() as query:
        router.expect_close()
        query.expect_close()


def large(router):
    router.open_session()
    router.expect_datagram('QUFB', b'ready')
    payload = bytes(i * 7 & 255 for i in range(31744))
    router.udp.sendto(DESTINATION.encode() + b' FROM_PORT=0 TO_PORT=0\n' + payload,
                      ('127.0.0.1', router.client_port))
    router.expect_close()


CASES = {
    'parse': None,
    'ping': ping,
    'ping-during-create': ping_during_create,
    'lookup': lookup,
    'lookup-failure': lookup_failure,
    'late-peer': late_peer,
    'late-peer-close': late_peer_close,
    'lookup-timeout': lookup_timeout,
    'lookup-concurrent': lookup_concurrent,
    'session-in-use': session_in_use,
    'router-exit': router_exit,
    'close-while-pending': close_while_pending,
    'large': large,
}


def run_case(executable, mode, script):
    errors = []
    with socket.socket() as listener, tempfile.TemporaryDirectory() as directory, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind(('127.0.0.1', 7656))
        listener.listen(32)
        udp.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1 << 17)
        udp.bind(('127.0.0.1', 7655))
        listener.settimeout(5)
        udp.settimeout(5)

        def serve():
            try:
                with Router(listener, udp) as router:
                    script(router)
            except Exception as error:
                errors.append(repr(error))

        worker = threading.Thread(target=serve) if script else None
        if worker:
            worker.start()
        result = subprocess.run([str(executable), mode], cwd=directory,
                                capture_output=True, timeout=40)
        if worker:
            worker.join(timeout=30)
            assert not worker.is_alive(), 'mock router did not stop'
        stderr = result.stderr.decode(errors='replace').strip()
        assert not errors, f'{errors} / client: {stderr}'
        assert result.returncode == 0, f'exit status {result.returncode}: {stderr}'
        # A lost session must not go unnoticed, but closing it ourselves is no error
        lost = mode in ('ping', 'ping-during-create', 'router-exit')
        assert ('closed the SAM session' in stderr) == lost, f'client: {stderr}'


def main():
    with tempfile.TemporaryDirectory() as build:
        executable = Path(build) / 'sam-control'
        subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++17', '-pthread',
                        *os.environ.get('CXXFLAGS', '').split(), '-I',
                        str(ROOT / 'src/core/network'),
                        str(ROOT / 'src/core/network/sam_client.cpp'),
                        str(ROOT / 'tests/sam_control_regression.cpp'),
                        *os.environ.get('LDFLAGS', '').split(), '-lcrypto',
                        '-o', str(executable)], check=True)
        failed = 0
        for mode, script in CASES.items():
            try:
                run_case(executable, mode, script)
                print(f'PASS {mode}')
            except Exception as error:
                failed += 1
                print(f'FAIL {mode}: {error}')
        return bool(failed)


if __name__ == '__main__':
    sys.exit(main())
