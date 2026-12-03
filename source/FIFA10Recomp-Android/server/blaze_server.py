"""FIFA 10 (Xbox 360) Blaze revival server — work in progress.

Run:   python server/blaze_server.py [--host 127.0.0.1] [--blaze-port 10041]
Game:  game/run.ps1 -Online -NetLog -Gamertag <name>

- Redirector on TCP 42100: answers Redirector.getServerInstance with this server's address.
- Blaze server on TCP 10041: logs every request (decoded heat TDF) and answers the commands
  implemented in HANDLERS. Anything else gets an empty reply so we can see what comes next.
Logs: server/logs/blaze_<time>.log
"""

from __future__ import annotations

import argparse
import asyncio
import datetime
import os
import socket
import struct
import sys

# (the launcher runs this with its bundled embeddable Python, whose ._pth file leaves the script's own
# folder off the import path: heat, relay and gamemanager live here)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from heat import (MSG_ERROR, MSG_NOTIFY, MSG_REPLY, MSG_REQUEST, MSG_TYPE_MASK, msg_number, Field, List, Map, Packet, T_STRING, T_STRUCT, T_INT8, T_INT32, T_INT64, T_UINT64, T_UINT16,
                  T_UINT32, Union, decode_fields, encode_message, pretty, read_packet)

LOG_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "logs")

# Component ids (Blaze conventions; FIFA 10 confirmed: 5 = Redirector).
COMPONENTS = {
    0x0001: "Authentication", 0x0004: "GameManager", 0x0005: "Redirector", 0x0007: "Stats",
    0x0009: "Util", 0x000A: "CensusData", 0x000B: "Clubs", 0x000C: "GameReporting?",
    0x000D: "League?", 0x000E: "Mail?", 0x000F: "Messaging", 0x0010: "Locker?", 0x0011: "Rooms?",
    0x0012: "Tournaments?", 0x0013: "CommerceInfo?", 0x0019: "Registration?",
    0x0801: "OSDKSettings", 0x7802: "UserSessions",
}
MSG_TYPES = {MSG_REQUEST: "request", MSG_REPLY: "reply", MSG_NOTIFY: "notify", MSG_ERROR: "error"}


class Log:
    def __init__(self):
        os.makedirs(LOG_DIR, exist_ok=True)
        self.path = os.path.join(LOG_DIR, f"blaze_{datetime.datetime.now():%Y%m%d_%H%M%S}.log")
        self.f = open(self.path, "w", encoding="utf-8")

    def __call__(self, msg: str):
        line = f"[{datetime.datetime.now():%H:%M:%S.%f}"[:-3] + f"] {msg}"
        print(line, flush=True)
        self.f.write(line + "\n")
        self.f.flush()


log = Log()


def describe(pkt: Packet, direction: str, peer: str) -> str:
    comp = COMPONENTS.get(pkt.component, "?")
    head = (f"{direction} {peer} {comp}({pkt.component:#06x}) cmd={pkt.command:#06x} "
            f"{MSG_TYPES.get(pkt.msg_type & MSG_TYPE_MASK, hex(pkt.msg_type))} id={msg_number(pkt)} err={pkt.error:#x} "
            f"len={len(pkt.payload)}")
    if not pkt.payload:
        return head
    raw = "\n    raw: " + pkt.payload.hex(" ") if direction == "<-" else ""
    try:
        fields, _ = decode_fields(pkt.payload)
        return head + "\n" + pretty(fields, 4) + raw
    except Exception as e:  # keep the raw bytes when decoding fails
        return head + f"\n    (decode failed: {e}) {pkt.payload.hex(' ')}"


# ----------------------------------------------------------------------------- handlers

class Session:
    def __init__(self, server: "BlazeServer", writer: asyncio.StreamWriter):
        self.server = server
        self.writer = writer
        self.peer = "%s:%d" % writer.get_extra_info("peername")[:2]
        self.local_ip = writer.get_extra_info("sockname")[0]
        self.user_id, self.gamertag, self.xuid = 0, "", 0
        self.pnet = None      # network address union from startMatchmaking (PNET)
        self.game = None
        self.closed = False

    def reply(self, req: Packet, fields: dict | None = None, error: int = 0):
        payload = encode_message(fields) if fields else b""
        mtype = (MSG_ERROR if error else MSG_REPLY) | (req.msg_type & ~MSG_TYPE_MASK & 0xFFFF)   # (message number's high bits)
        pkt = Packet(req.component, req.command, error, mtype, req.msg_id, payload)
        log(describe(pkt, "->", self.peer))
        self.writer.write(pkt.encode())

    def notify(self, component: int, command: int, fields: dict | None = None):
        payload = encode_message(fields) if fields else b""
        pkt = Packet(component, command, 0, MSG_NOTIFY, 0, payload)
        log(describe(pkt, "->", self.peer))
        self.writer.write(pkt.encode())


def redirector_get_server_instance(s: Session, req: Packet):
    # Address the client should use for the Blaze server: --public-ip when set (server behind a
    # router: remote players reach it through the public address), else the address this client
    # used to reach the redirector (works for localhost and LAN).
    # Players on this PC or the LAN get the local address (many routers cannot loop back to
    # their own public IP).
    import ipaddress
    peer_ip = s.peer.rsplit(":", 1)[0]
    local_client = ipaddress.ip_address(peer_ip).is_private or ipaddress.ip_address(peer_ip).is_loopback
    local = s.local_ip if s.local_ip != "0.0.0.0" else "127.0.0.1"
    ip = s.server.public_ip if (s.server.public_ip and not local_client) else local
    if not local_client and not s.server.public_ip:
        # (the recomp's client then connects to the address it dialled instead)
        log(f"[redirector] {peer_ip} is outside this network but no --public-ip was given: "
            f"redirecting it to {local}, which it can only reach through its own fix-up")
    ip_int = struct.unpack(">I", socket.inet_aton(ip))[0]
    s.reply(req, {
        "ADDR": Union(0, {"HOST": ip, "IP": Field(T_UINT32, ip_int),
                          "PORT": Field(T_UINT16, s.server.blaze_port)}),
        "SECU": Field(T_INT8, 0),
        "XDNS": Field(T_UINT32, 0),
    })


def util_pre_auth(s: Session, req: Packet):
    # PreAuthResponse (sub_82D7E158): CIDS list, CONF struct, QOSS struct, SVER string.
    s.reply(req, {
        "CONF": {},
        "QOSS": {},
        "SVER": "Blaze 2.7.2.0 (FIFA 10 revival)",
    })


# Util fetchClientConfig (0x0009/0x0001) {CFID} -> FetchConfigResponse {CONF map<string,string>}.
# OSDK_ROSTER drives online "Downloading squads": RosterManagerConcrete (sub_8297CDA8) reads
# ROSTER_URL / ROSTER_VER and checks whether that roster is installed. With no reply it retries
# forever; the game-side hook Fix_RosterIsCurrent then reports the disc roster as current.
CLIENT_CONFIGS = {
    "OSDK_ROSTER": {"ROSTER_URL": "", "ROSTER_VER": "0", "ROSTER_LKR": "", "URL": "", "CRC": "0"},
}


def util_fetch_client_config(s: Session, req: Packet):
    fields, _ = decode_fields(req.payload)
    cfid = _find(fields, "CFID") or ""
    if cfid in CLIENT_CONFIGS:
        s.reply(req, {"CONF": Map(T_STRING, T_STRING, CLIENT_CONFIGS[cfid])})
    else:
        s.reply(req)  # unchanged: the other OSDK_* configs were fine with an empty reply


def _find(fields, tag):
    for t, _, v in fields:
        if t == tag:
            return v
    return None


_next_uid = [1000]
_uids: dict[int, int] = {}


def auth_xbox_login(s: Session, req: Packet):
    # Request: GTAG string, XUID uint64. Reply (sub_82DB2748): RSLT int32, SESS SessionInfo
    # (sub_82DB1568: BUID uint32, KEY string, MAIL string, PDTL PersonaDetails, UID int64);
    # PersonaDetails (sub_82DB1400): DSNM string, LAST uint32, PID int64, XREF uint64, XTYP int32.
    fields, _ = decode_fields(req.payload)
    gtag = _find(fields, "GTAG") or "Player"
    xuid = _find(fields, "XUID") or 0
    uid = _uids.setdefault(xuid, _next_uid[0])
    if uid == _next_uid[0]:
        _next_uid[0] += 1
    s.user_id, s.gamertag, s.xuid = uid, gtag, xuid
    now = int(datetime.datetime.now().timestamp())
    s.reply(req, {
        "RSLT": Field(T_INT32, 0),
        "SESS": {
            "BUID": Field(T_UINT32, uid),
            "KEY": f"fifa10-session-{uid}",
            "MAIL": f"{gtag.lower()}@fifa10.revival",
            "PDTL": {
                "DSNM": gtag,
                "LAST": Field(T_UINT32, now),
                "PID": Field(T_INT64, uid),
                "XREF": Field(T_UINT64, xuid),
                "XTYP": Field(T_INT32, 1),
            },
            "UID": Field(T_INT64, uid),
        },
    })
    # UserSessions notifications for the local user (the client waits for these before it
    # reports "authenticated"; LoginStateLogin times out after 30 s otherwise).
    # 2 = user added: UserIdentification (sub_82DCC2C0): ALOC uint32, EXBB blob, EXID uint64,
    #     ID uint32, NAME string, PID string.
    s.notify(0x7802, 0x0002, {
        "ALOC": Field(T_UINT32, 0x656E5553),  # 'enUS'
        "EXBB": b"",
        "EXID": Field(T_UINT64, xuid),
        "ID": Field(T_UINT32, uid),
        "NAME": gtag,
    })
    # 1 = extended data update (sub_82DCC708): DATA struct, USID uint32.
    s.notify(0x7802, 0x0001, {"DATA": {}, "USID": Field(T_UINT32, uid)})


# OSDK settings (component 0x0801: 1 = fetchSettings, 2 = fetchSettingsGroups).
# An empty reply crashes the client: it looks up setting "O_TKfilter" in group "O_SG_TCKR" and
# dereferences null (sub_829042C8); an error reply makes it log out. Reply class sub_82D82F98:
#   LSIN list<struct> at +8  - processed as setting groups {ID, LSET list<string>, LVWS list<view>}
#   LSST list<struct> at +52
# Whether LSIN also carries the int setting definitions (IntSetting sub_82D82AD8: DEF int32,
# HLAB, ID, LABL, LOCF enum, MPVL map, TOGG enum) is not settled, so both commands get the same
# reply and LSIN holds both group elements and int-setting elements: the decoder skips tags a
# class does not have, so each element decodes under either interpretation.
SETTING_GROUPS = {
    "O_SG_USER": ["O_PRIV", "O_LANG", "O_MAXP", "O_MINP", "O_MDNF", "O_SLEV", "O_GMOD", "O_HVIA",
                  "O_RNKG", "O_SISK", "O_RBSL", "O_HMSL", "O_FWD_EMAIL", "O_SPAMPART", "O_MYT",
                  "O_OPT", "O_V_ROOM", "O_RTP", "O_PRS", "O_TELEMETRY", "O_SPNS", "O_SPAMEA",
                  "O_EGstat"],
    "O_SG_TCKR": ["O_TKfilter", "O_TKfriend", "O_TKsport"],
    # Quick messages: the match lobby looks up O_QMSG0.. (built at runtime as "O_QMSG%d") and
    # dereferences them without a null check (sub_836C8098, crash 2026-11-10 22:00).
    "O_SG_QMSG": [f"O_QMSG{i}" for i in range(16)],
    "O_SG_SYSS": [],
    "O_SG_LCKR": ["O_L3_FNAME", "O_L3_FUDATE", "O_L3_FRATNG", "O_L3_FDWNLS"],
    "O_SG_NRAD": ["O_NetRadio"],
}


# Settings with string values (LSST, StringSetting sub_82D828A0). O_TKfilter must be one: the
# ticker loader (sub_82961830) writes "%d,%d" (O_TKfriend, O_TKsport) into it through the string
# setter; as an int setting that call reads a null string buffer (crash 2026-11-10 21:18).
QUICK_MESSAGES = ["Good luck!", "Have fun!", "Ready?", "Let's go!", "Nice goal!", "Unlucky!",
                  "Well played!", "Great save!", "Sorry!", "Thanks!", "Lag...", "Rematch?",
                  "Good game!", "One more?", "See you!", "Bye!"]
STRING_SETTINGS = {"O_TKfilter": "0,0", **{f"O_QMSG{i}": m for i, m in enumerate(QUICK_MESSAGES)}}  # O_LANG is an int setting: as a string the
# criteria builder (sub_82CEAC50) calls the string class method with a null source (crash 21:20)


def osdk_fetch_settings(s: Session, req: Packet):
    # fetchSettings reply (sub_82D82F98): LSIN list<IntSetting>, LSST list<StringSetting>.
    names = [n for lst in SETTING_GROUPS.values() for n in lst]
    ints = [{"DEF": Field(T_INT32, 0), "HLAB": n, "ID": n, "LABL": n}
            for n in names if n not in STRING_SETTINGS]
    strings = [{"DEF": v, "HLAB": n, "ID": n, "LABL": n} for n, v in STRING_SETTINGS.items()]
    s.reply(req, {"LSIN": List(T_STRUCT, ints), "LSST": List(T_STRUCT, strings)})


# Views per group. The client looks settings up through views, e.g. sub_829063C8 does
# O_SG_USER -> view "UACCT" -> settings O_SPAMEA / O_SPAMPART (crash 21:27 without views).
# View item (LVDS element): ID = setting id, TOGG = flags (bit 0 / bit 1 applied by the client).
SETTING_VIEWS = {"O_SG_USER": ["MUPSET", "INV", "UGEN", "UACCT", "ULCKR"]}


def _group(gid: str, names: list) -> dict:
    views = [{"ID": vid, "LVDS": List(T_STRUCT, [{"ID": n, "TOGG": Field(T_UINT32, 3)} for n in names])}
             for vid in SETTING_VIEWS.get(gid, [])]
    return {"ID": gid, "LSET": List(T_STRING, names), "LVWS": List(T_STRUCT, views)}


def osdk_fetch_settings_groups(s: Session, req: Packet):
    # fetchSettingsGroups reply (sub_82D83018): LGRP list<Group>; Group (sub_82D82ED0):
    # ID string, LSET list<string> (setting ids), LVWS list<View{ID, LVDS list<item>}>.
    groups = [_group(gid, names) for gid, names in SETTING_GROUPS.items()]
    s.reply(req, {"LGRP": List(T_STRUCT, groups)})


# Component 0x0045 = Dynamic Messaging (EA's in-game messages/ads; "DestroyDynamicMessaging").
# Classes (fifadllzf visit functions): config sub_82D7BFA0 {CDRD, CERD, CMDI, CMMC: uint16},
# getMessages request sub_82D7BA38 {LCAL, MODE ("FREEROAM", ...), PLAT, TITL, TOKN, USID},
# reply sub_82D7BEC0 {ENUM int8, MSGS list<Message sub_82D7BD48 {DATA, HINT, IMGS list<{DATA, DURN}>,
# MUID, TEXT list, TITL, TYPE}>}.
#
# 0x0045/2 (once, at sign-in) fetches the config. CDRD is the delay in seconds before the client asks
# for messages again (measured: CDRD=7 -> one getMessages every 7 s). The empty reply this server used
# to send made it 0, so the client asked ~30 times a second for as long as it was signed in, and
# leaving online play ("Quit to Arena") waited forever, until the connection dropped. There are no
# messages to give, so: once at sign-in, then hourly. (CERD, CMDI, CMMC: other delays/limits, not
# needed while there are no messages; non-zero to be safe.) Env FIFA10_DM_CONFIG="a,b,c,d" overrides.
DM_CONFIG = (3600, 3600, 30, 10)


def dm_config(s: Session, req: Packet):
    vals = os.environ.get("FIFA10_DM_CONFIG")
    a, b, c, d = (int(v) for v in vals.split(",")) if vals else DM_CONFIG
    s.reply(req, {"CDRD": Field(T_UINT16, a), "CERD": Field(T_UINT16, b), "CMDI": Field(T_UINT16, c),
                  "CMMC": Field(T_UINT16, d)})


ERROR_REPLY: set = set()
ERR_SYSTEM = 0x0001


HANDLERS = {
    (0x0005, 0x0001): redirector_get_server_instance,
    (0x0009, 0x0007): util_pre_auth,
    (0x0009, 0x0001): util_fetch_client_config,
    (0x0001, 0x00AA): auth_xbox_login,
    (0x0801, 0x0001): osdk_fetch_settings,
    (0x0801, 0x0002): osdk_fetch_settings_groups,
    (0x0045, 0x0002): dm_config,
}


import gamemanager  # noqa: E402  (matchmaking / game setup, component 0x0004)

MATCHMAKER = gamemanager.Matchmaker(log)
SESSIONS: set = set()   # open client connections (redirector + blaze)


def server_status() -> dict:
    """Who is on this server and what they are doing, for the launcher's Discord status (asked over
    the relay port, see relay.py): {"players": [{"name", "state", "vs"}], "max": n}.
    state: "menus", "searching" (Quick Match), "lobby" (matched, setting up) or "match"."""
    searching = {id(q[0]) for q in MATCHMAKER.queue}
    seen, players = set(), []
    for s in list(SESSIONS):
        if s.closed or not s.gamertag or s.gamertag.lower() in seen:
            continue
        seen.add(s.gamertag.lower())
        g, state, vs = s.game, "menus", []
        if g and g.has(s.user_id):
            state = "match" if g.state == gamemanager.GS_IN_GAME else "lobby"
            vs = [p.gamertag for p in g.players if p is not s and p.gamertag]
        elif id(s) in searching:
            state = "searching"
        players.append({"name": s.gamertag, "state": state, "vs": vs})
    return {"players": players, "games": len(MATCHMAKER.games)}
HANDLERS.update(gamemanager.handlers(MATCHMAKER))


# ----------------------------------------------------------------------------- server

class BlazeServer:
    def __init__(self, host: str, redirector_port: int, blaze_port: int, public_ip: str = "", relay_port: int = 3658):
        self.relay_port = relay_port
        self.host = host
        self.public_ip = public_ip
        self.redirector_port = redirector_port
        self.blaze_port = blaze_port

    async def handle(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter, kind: str):
        s = Session(self, writer)
        SESSIONS.add(s)
        log(f"{kind}: connection from {s.peer}")
        buf = bytearray()
        try:
            while True:
                data = await reader.read(65536)
                if not data:
                    break
                buf += data
                while (pkt := read_packet(buf)) is not None:
                    log(describe(pkt, "<-", s.peer))
                    handler = HANDLERS.get((pkt.component, pkt.command))
                    if handler:
                        handler(s, pkt)
                    elif (pkt.component, pkt.command) in ERROR_REPLY:
                        log(f"   (error reply for {COMPONENTS.get(pkt.component, '?')} {pkt.command:#06x})")
                        s.reply(pkt, error=ERR_SYSTEM)
                    elif (pkt.msg_type & MSG_TYPE_MASK) == MSG_REQUEST:
                        log(f"   (unhandled {COMPONENTS.get(pkt.component, '?')} {pkt.command:#06x}: empty reply)")
                        s.reply(pkt)
                    await writer.drain()
        except (ConnectionResetError, asyncio.IncompleteReadError) as e:
            log(f"{kind}: {s.peer} {e}")
        finally:
            s.closed = True
            SESSIONS.discard(s)
            MATCHMAKER.drop(s)
            log(f"{kind}: {s.peer} closed")
            writer.close()

    async def run(self):
        red = await asyncio.start_server(lambda r, w: self.handle(r, w, "redirector"), self.host, self.redirector_port)
        blz = await asyncio.start_server(lambda r, w: self.handle(r, w, "blaze"), self.host, self.blaze_port)
        log(f"log file: {log.path}")
        log(f"redirector listening on {self.host}:{self.redirector_port}, blaze on {self.host}:{self.blaze_port}"
            + (f", advertising {self.public_ip}" if self.public_ip else ""))
        if self.relay_port:
            import relay  # match traffic for players behind routers (see relay.py)
            await relay.start_relay(self.host, self.relay_port, log, status=server_status)
        async with red, blz:
            await asyncio.gather(red.serve_forever(), blz.serve_forever())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="0.0.0.0",
                    help="interface to listen on (0.0.0.0 = all, so other PCs can connect)")
    ap.add_argument("--public-ip", default="",
                    help="address clients should connect to for the Blaze server (set this to "
                         "your public IP when players connect over the internet through a router)")
    ap.add_argument("--redirector-port", type=int, default=42100)
    ap.add_argument("--blaze-port", type=int, default=10041)
    ap.add_argument("--relay-port", type=int, default=3658, help="UDP match relay port (0 = no relay)")
    args = ap.parse_args()
    try:
        asyncio.run(BlazeServer(args.host, args.redirector_port, args.blaze_port, args.public_ip, args.relay_port).run())
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
