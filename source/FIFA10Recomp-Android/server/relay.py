"""Match-traffic relay (UDP, default port 3658) for players who can't reach each other directly.

The game client (SDK xam_net.cpp, --online_relay=host:port) gives every player a virtual address
10.x.y.z and sends packets for a 10.x address to the relay, wrapped in a 16-byte header:

    'R' 'L' 1 type | src_vip(4) src_port(2) | dst_vip(4) dst_port(2) | payload
    type 1 = game data, 2 = "this game port lives here" (sent when a socket is bound),
    7/8 = optional direct-path control (not used: clients then simply stay on the relay)

The relay learns the internet address each (vip, game port) sends from and forwards type-1
packets unchanged to the destination's address; the receiver unwraps the header itself. Because
each player only ever sends to the relay, no player needs any port forwarding except the host.
"""

from __future__ import annotations

import asyncio
import json
import socket
import time

HDR = 16


def _ip(b: bytes) -> str:
    return socket.inet_ntoa(b)


STATUS_QUERY = b"RLQ?"     # launcher -> server: who is playing? (Discord status)
STATUS_REPLY = b"RLQS"     # server -> launcher: STATUS_REPLY + JSON (blaze_server.server_status)


class RelayProtocol(asyncio.DatagramProtocol):
    def __init__(self, log, status=None):
        self.log = log
        self.status = status
        self.routes: dict[tuple[bytes, int], tuple[str, int]] = {}   # (vip, game port) -> address
        self.last_seen: dict[tuple[bytes, int], float] = {}
        self.logged: set = set()
        self.forwarded = 0
        self.dropped = 0
        self.transport = None

    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data: bytes, addr):
        if data[:4] == STATUS_QUERY:
            if self.status:
                try:
                    self.transport.sendto(STATUS_REPLY + json.dumps(self.status()).encode("utf-8"), addr)
                except Exception as e:  # never let a status request hurt the relay
                    self.log(f"[relay] status query failed: {e}")
            return
        if len(data) < HDR or data[0:3] != b"RL\x01":
            return
        kind = data[3]
        src = (data[4:8], int.from_bytes(data[8:10], "big"))
        if kind in (1, 2):
            if self.routes.get(src) != addr:
                self.log(f"[relay] {_ip(src[0])}:{src[1]} is at {addr[0]}:{addr[1]}")
            self.routes[src] = addr
            self.last_seen[src] = time.monotonic()
        if kind != 1:
            return
        dst = (data[10:14], int.from_bytes(data[14:16], "big"))
        target = self.routes.get(dst)
        if target is None:
            # the destination socket has not announced itself yet: any socket of that player
            for (vip, _port), a in self.routes.items():
                if vip == dst[0]:
                    target = a
                    break
        if target is None:
            self.dropped += 1
            if dst not in self.logged:
                self.logged.add(dst)
                self.log(f"[relay] no route yet to {_ip(dst[0])}:{dst[1]} (from {_ip(src[0])}:{src[1]})")
            return
        self.transport.sendto(data, target)
        self.forwarded += 1
        key = (src, dst)
        if key not in self.logged:
            self.logged.add(key)
            self.log(f"[relay] forwarding {_ip(src[0])}:{src[1]} -> {_ip(dst[0])}:{dst[1]} ({target[0]}:{target[1]})")


async def start_relay(host: str, port: int, log, status=None):
    loop = asyncio.get_running_loop()
    transport, proto = await loop.create_datagram_endpoint(lambda: RelayProtocol(log, status), local_addr=(host, port))
    log(f"match relay listening on {host}:{port} (UDP)")

    async def stats():
        while True:
            await asyncio.sleep(30)
            if proto.forwarded or proto.dropped:
                log(f"[relay] {proto.forwarded} packets forwarded, {proto.dropped} dropped in 30 s")
                proto.forwarded = proto.dropped = 0
    asyncio.get_running_loop().create_task(stats())
    return transport, proto
