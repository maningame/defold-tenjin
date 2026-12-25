#!/usr/bin/env python3
"""A port that never finishes a connection: the listen queue is full, so the kernel drops every SYN. For the test of
closing the app while it connects (test/e2e.sh).

    python3 tools/stalled_port.py <port>
"""
import socket
import sys
import time

address = ("127.0.0.1", int(sys.argv[1]))
server = socket.socket()
server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
server.bind(address)
server.listen(0)
clients = []

for _ in range(4):
    client = socket.socket()
    client.setblocking(False)
    client.connect_ex(address)
    clients.append(client)

print("ready", flush=True)
time.sleep(60)
