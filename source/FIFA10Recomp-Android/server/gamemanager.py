"""GameManager (component 0x0004) for the FIFA 10 revival server: matchmaking + game setup.

Command ids (BlazeSDK 2.7 order, confirmed: 0x0D startMatchmaking, 0x0E cancelMatchmaking):
  0x01 createGame 0x02 destroyGame 0x03 advanceGameState 0x04 setGameSettings
  0x05 setPlayerCapacity 0x07 setGameAttributes 0x08 setPlayerAttributes 0x09 joinGame
  0x0B removePlayer 0x0D startMatchmaking 0x0E cancelMatchmaking 0x0F finalizeGameCreation
  0x1A updateGameSession 0x1D updateMeshConnection (later ones: guesses until seen)
Notifications (ids from the client's dispatcher sub_82DA5DC0, classes via tools_dispatch.py):
  0x0A matchmaking finished {FIT, GID, MAXF, MSID, RSLT, USID}      (sub_82D9A1C8)
  0x14 game setup {GAME ReplicatedGameData, MMID, PROS list<player>} (sub_82D980E0)
  0x64 game state change, 0x73 game session updated {GID, XNNC, XSES} (sub_82D97850)
ReplicatedGameData (sub_82D96F20): ADMN list, ATTR map, CAP list, CRIT map, GID u32, GNAM, GPVH u64,
  GSET enum(u32), GSID u32, GSTA i32, GVER i32, HNET union, HSES u32, IGNO bool, MATR map, MCAP u16,
  NQOS struct, NTOP i32, PHST{HPID u32, HSLT u8}, PSAS, QCAP u16, THST{HPID, HSLT}, UUID, VOIP i32,
  VSTR, XNNC blob, XSES blob
ReplicatedGamePlayer (sub_82D96C20): BLOB blob, EXID u64, GID u32, LOC u32, NAME, NQOS struct,
  PATT map, PID u32, PNET union, SID u8, SLOT i32, STAT i32, UID u32
"""

from __future__ import annotations

import itertools
import uuid

from heat import (T_INT8, T_INT32, T_STRING, T_STRUCT, T_UINT8, T_UINT16, T_UINT32, T_UINT64, T_BLOB,
                  Field, List, Map, Union, decode_fields)

GM = 0x0004
# Enum values read from the game's own TDF enum tables (rdata 82444538 / 82444758 / 824447BC / 82444908):
#   GameState: NEW_STATE 0, INITIALIZING 1, PRE_GAME 130, IN_GAME 131, POST_GAME 4, MIGRATING 5,
#              DESTRUCTING 6, RESETABLE 7, REPLAY_SETUP 8
#   PlayerState: RESERVED 0, QUEUED 1, ACTIVE_CONNECTING 2, ACTIVE_MIGRATING 3, ACTIVE_CONNECTED 4,
#                ACTIVE_KICK_PENDING 5
#   PlayerNetConnectionStatus: DISCONNECTED 0, ESTABLISHING_CONNECTION 1, CONNECTED 2
#   PlayerRemovedReason: PLAYER_JOIN_TIMEOUT 0, PLAYER_CONN_LOST 1, BLAZESERVER_CONN_LOST 2,
#     MIGRATION_FAILED 3, GAME_DESTROYED 4, GAME_ENDED 5, PLAYER_LEFT 6, GROUP_LEFT 7, PLAYER_KICKED 8
# Notification payloads (member visitors found from the dispatcher's inline vtables):
#   0x1E NotifyPlayerJoinCompleted {GID, PID}          0x28 NotifyPlayerRemoved {CNTX u16, GID, PID, REAS}
#   0x50 NotifyGameAttribChange {ATTR, GID}            0x5A NotifyPlayerAttribChange {ATTR, GID, PID}
#   0x5F NotifyPlayerCustomDataChange {CDAT, GID, PID} 0x64 NotifyGameStateChange {GID, GSTA}
#   0x71 NotifyGameReportingIdChange {GID, GRID}       0x74 NotifyGamePlayerStateChange {GID, PID, STAT}
GS_INITIALIZING, GS_PRE_GAME, GS_IN_GAME = 1, 130, 131
PS_ACTIVE_CONNECTING, PS_ACTIVE_CONNECTED = 2, 4
NET_CONNECTED = 2
REAS_BLAZESERVER_CONN_LOST, REAS_PLAYER_LEFT = 2, 6
MM_CREATED_GAME, MM_JOINED_NEW_GAME = 0, 1

_ids = itertools.count(1)


def _find(fields, tag):
    for t, _, v in fields:
        if t == tag:
            return v
    return None


def _rule_attrs(fields) -> dict:
    """Game attributes from the matchmaking rules: CRIT.RLST[i] = {NAME, THLD, VALU list<string>}.
    The host's lobby reads e.g. fifaHalfLength / fifaTeamLevel from the game's ATTR map."""
    attrs = {}
    crit = _find(fields, "CRIT") or []
    for item in _find(crit, "RLST") or []:
        rule = item[2]
        name, vals = _find(rule, "NAME"), _find(rule, "VALU") or []
        if name:
            attrs[name] = vals[0][2] if vals else "0"
    return attrs


def _pnet(fields) -> Union | None:
    """Rebuilds the PNET union (index 0: VALU{XDDR blob, XUID u64}) from a decoded request."""
    for t, tname, v in fields:
        if t == "PNET" and tname.startswith("union[") and v:
            valu = v[0][2]
            xddr = bytes.fromhex(_find(valu, "XDDR") or "")
            xuid = _find(valu, "XUID") or 0
            return Union(0, {"XDDR": xddr, "XUID": Field(T_UINT64, xuid)})
    return None


class Game:
    def __init__(self, players: list, req_fields):
        self.gid = next(_ids)
        self.players = players          # sessions, host first
        self.uuid = str(uuid.uuid4())
        self.state = GS_INITIALIZING
        self.gset = _find(req_fields, "GSET") or 0
        self.ntop = _find(req_fields, "NTOP") or 0x82
        self.vstr = _find(req_fields, "GVER") or ""
        self.attrs = _rule_attrs(req_fields)
        self.xnnc = b""
        self.xses = b""
        self.joined: set[int] = set()   # user ids whose peer links are up (join completed)

    def host(self):
        return self.players[0]

    def live(self) -> list:
        return [p for p in self.players if not p.closed]

    def has(self, uid) -> bool:
        return any(p.user_id == uid for p in self.players)

    def data(self) -> dict:
        h = self.host()
        host_info = {"HPID": Field(T_UINT32, h.user_id), "HSLT": Field(T_UINT8, 0)}
        return {
            "ADMN": List(T_UINT32, [h.user_id]),
            "ATTR": Map(T_STRING, T_STRING, self.attrs),
            "CAP": List(T_UINT16, [len(self.players), 0]),
            "GID": Field(T_UINT32, self.gid),
            "GNAM": f"{h.gamertag}'s game",
            "GSET": Field(T_UINT32, self.gset),
            "GSID": Field(T_UINT32, self.gid),
            "GSTA": Field(T_INT32, self.state),
            "GVER": Field(T_INT32, 1),
            "HNET": h.pnet,
            "IGNO": Field(T_INT8, 1),
            "MCAP": Field(T_UINT16, len(self.players)),
            "NTOP": Field(T_INT32, self.ntop),
            "PHST": host_info,
            "QCAP": Field(T_UINT16, 0),
            "THST": dict(host_info),
            "UUID": self.uuid,
            "VOIP": Field(T_INT32, 2),
            "VSTR": self.vstr,
            "XNNC": self.xnnc,
            "XSES": self.xses,
        }

    def roster(self) -> List:
        out = []
        for slot, p in enumerate(self.players):
            out.append({
                "EXID": Field(T_UINT64, p.xuid),
                "GID": Field(T_UINT32, self.gid),
                "LOC": Field(T_UINT32, 0x656E5553),
                "NAME": p.gamertag,
                "PID": Field(T_UINT32, p.user_id),
                "PNET": p.pnet,
                "SID": Field(T_UINT8, slot),
                "SLOT": Field(T_INT32, 0),
                "STAT": Field(T_INT32, PS_ACTIVE_CONNECTING),
                "UID": Field(T_UINT32, p.user_id),
            })
        return List(T_STRUCT, out)


class Matchmaker:
    def __init__(self, log):
        self.log = log
        self.queue: list = []   # (session, msid, request fields)
        self.games: dict[int, Game] = {}

    # --- requests -----------------------------------------------------------------------------
    def start(self, s, req):
        fields, _ = decode_fields(req.payload)
        s.pnet = _pnet(fields) or s.pnet
        msid = next(_ids)
        s.reply(req, {"MSID": Field(T_UINT32, msid)})
        self.queue = [q for q in self.queue if q[0] is not s and not q[0].closed]
        self.queue.append((s, msid, fields))
        self.log(f"[mm] {s.gamertag} searching (msid {msid}); {len(self.queue)} in queue")
        if len(self.queue) >= 2:
            (a, ma, fa), (b, mb, _) = self.queue[0], self.queue[1]
            self.queue = self.queue[2:]
            self.match(a, ma, b, mb, fa)

    def cancel(self, s, req):
        self.queue = [q for q in self.queue if q[0] is not s]
        s.reply(req)
        self.log(f"[mm] {s.gamertag} cancelled matchmaking")

    def drop(self, s):
        """Client disconnected from the Blaze server: leave the queue, and any game it was in."""
        self.queue = [q for q in self.queue if q[0] is not s]
        g = s.game
        if g and g.has(s.user_id):
            self.remove(g, s.user_id, REAS_BLAZESERVER_CONN_LOST)

    # --- pairing ------------------------------------------------------------------------------
    def match(self, a, ma, b, mb, req_fields):
        g = Game([a, b], req_fields)
        self.games[g.gid] = g
        a.game = b.game = g
        self.log(f"[mm] matched {a.gamertag} (host) vs {b.gamertag} -> game {g.gid}")
        for p, msid, result in ((a, ma, MM_CREATED_GAME), (b, mb, MM_JOINED_NEW_GAME)):
            p.notify(GM, 0x0014, {"GAME": g.data(), "MMID": Field(T_UINT32, msid), "PROS": g.roster()})
            p.notify(GM, 0x000A, {"FIT": Field(T_UINT32, 100), "GID": Field(T_UINT32, g.gid),
                                  "MAXF": Field(T_UINT32, 100), "MSID": Field(T_UINT32, msid),
                                  "RSLT": Field(T_INT32, result), "USID": Field(T_UINT32, p.user_id)})

    # --- in-game updates ------------------------------------------------------------------------
    def finalize(self, s, req):
        """finalizeGameCreation (0x0F) from the host: {GID, XNNC, XSES} (its Xbox session).
        Store it and send it to everyone in the game (notification 0x73 game session updated)."""
        self.update_game_session(s, req)

    def update_game_session(self, s, req):
        """updateGameSession (0x1A, guessed id): host publishes its Xbox session (XNNC/XSES);
        forward it to everyone in the game as notification 0x73."""
        fields, _ = decode_fields(req.payload)
        s.reply(req)
        g = getattr(s, "game", None)
        if not g:
            return
        xnnc, xses = _find(fields, "XNNC"), _find(fields, "XSES")
        g.xnnc = bytes.fromhex(xnnc) if isinstance(xnnc, str) else g.xnnc
        g.xses = bytes.fromhex(xses) if isinstance(xses, str) else g.xses
        for p in g.players:
            p.notify(GM, 0x0073, {"GID": Field(T_UINT32, g.gid), "XNNC": g.xnnc, "XSES": g.xses})

    def advance_state(self, s, req):
        """advanceGameState (0x03): {GID, GSTA}; tell everyone (notification 0x64)."""
        fields, _ = decode_fields(req.payload)
        s.reply(req)
        g = getattr(s, "game", None)
        state = _find(fields, "GSTA")
        if g and state is not None:
            g.state = state
            self.log(f"[game {g.gid}] state -> {state}")
            for p in g.live():
                p.notify(GM, 0x0064, {"GID": Field(T_UINT32, g.gid), "GSTA": Field(T_INT32, state)})

    def update_connection(self, s, req):
        """updateMeshConnection (0x1D) {GID, TARG list<{PID, STAT, ...}>} (also accepts a flat
        {PID, STAT}, in case updatePlayerConnection 0x0A / updateHostConnection 0x10 are used):
        a client reports the state of its peer link to another player. Once a link is CONNECTED,
        both ends count as joined: everyone gets 0x74 (state ACTIVE_CONNECTED) and 0x1E (join
        completed) for each of them, once."""
        fields, _ = decode_fields(req.payload)
        s.reply(req)
        g = s.game
        if not g:
            return
        links = [(_find(it[2], "PID"), _find(it[2], "STAT")) for it in _find(fields, "TARG") or []
                 if it[1] == "struct"]
        if not links and _find(fields, "PID") is not None:
            links = [(_find(fields, "PID"), _find(fields, "STAT"))]
        for pid, stat in links:
            self.log(f"[game {g.gid}] {s.gamertag}: link to player {pid} -> status {stat}")
            if stat == NET_CONNECTED:
                for uid in (s.user_id, pid):
                    self.join_completed(g, uid)

    def join_completed(self, g: Game, uid):
        if uid is None or uid in g.joined or not g.has(uid):
            return
        g.joined.add(uid)
        self.log(f"[game {g.gid}] player {uid} join completed")
        for p in g.live():
            p.notify(GM, 0x0074, {"GID": Field(T_UINT32, g.gid), "PID": Field(T_UINT32, uid),
                                  "STAT": Field(T_INT32, PS_ACTIVE_CONNECTED)})
            p.notify(GM, 0x001E, {"GID": Field(T_UINT32, g.gid), "PID": Field(T_UINT32, uid)})

    def remove_player(self, s, req):
        """removePlayer (0x0B) {BTPL, CNTX, GID, PID, REAS}."""
        fields, _ = decode_fields(req.payload)
        s.reply(req)
        g = self.games.get(_find(fields, "GID")) or s.game
        pid = _find(fields, "PID")
        if g and pid is not None and g.has(pid):
            self.log(f"[game {g.gid}] {s.gamertag} removes player {pid} (reason {_find(fields, 'REAS')})")
            self.remove(g, pid, _find(fields, "REAS") or REAS_PLAYER_LEFT, _find(fields, "CNTX") or 0)

    def remove(self, g: Game, uid, reason, cntx=0):
        """Tells everyone in the game (the removed player too) with 0x28, then forgets the player;
        the game goes away with its last player."""
        for p in g.live():
            p.notify(GM, 0x0028, {"CNTX": Field(T_UINT16, cntx), "GID": Field(T_UINT32, g.gid),
                                  "PID": Field(T_UINT32, uid), "REAS": Field(T_INT32, reason)})
        for p in g.players:
            if p.user_id == uid:
                p.game = None
        g.players = [p for p in g.players if p.user_id != uid]
        g.joined.discard(uid)
        if not g.players:
            self.games.pop(g.gid, None)
            self.log(f"[game {g.gid}] closed")

    def set_game_attributes(self, s, req):
        """setGameAttributes (0x07) {ATTR map, GID} -> 0x50 to everyone."""
        fields, _ = decode_fields(req.payload)
        s.reply(req)
        g = s.game
        attrs = {label[1:-1]: v for label, _, v in _find(fields, "ATTR") or []}
        if g:
            g.attrs.update(attrs)
            for p in g.live():
                p.notify(GM, 0x0050, {"ATTR": Map(T_STRING, T_STRING, attrs), "GID": Field(T_UINT32, g.gid)})

    def set_player_attributes(self, s, req):
        """setPlayerAttributes (0x08) {ATTR map, GID, PID} -> 0x5A to everyone."""
        fields, _ = decode_fields(req.payload)
        s.reply(req)
        g = s.game
        attrs = {label[1:-1]: v for label, _, v in _find(fields, "ATTR") or []}
        pid = _find(fields, "PID") or s.user_id
        if g:
            for p in g.live():
                p.notify(GM, 0x005A, {"ATTR": Map(T_STRING, T_STRING, attrs), "GID": Field(T_UINT32, g.gid),
                                      "PID": Field(T_UINT32, pid)})

    def set_player_custom_data(self, s, req):
        """setPlayerCustomData (0x12) {CDAT blob, GID, PID} -> 0x5F to everyone."""
        fields, _ = decode_fields(req.payload)
        s.reply(req)
        g = s.game
        cdat = _find(fields, "CDAT")
        pid = _find(fields, "PID") or s.user_id
        if g:
            for p in g.live():
                p.notify(GM, 0x005F, {"CDAT": bytes.fromhex(cdat) if isinstance(cdat, str) else b"",
                                      "GID": Field(T_UINT32, g.gid), "PID": Field(T_UINT32, pid)})


def handlers(mm: Matchmaker) -> dict:
    return {
        (GM, 0x000D): mm.start,
        (GM, 0x000E): mm.cancel,
        (GM, 0x000F): mm.finalize,
        (GM, 0x001A): mm.update_game_session,
        (GM, 0x0003): mm.advance_state,
        (GM, 0x0007): mm.set_game_attributes,
        (GM, 0x0008): mm.set_player_attributes,
        (GM, 0x000A): mm.update_connection,
        (GM, 0x000B): mm.remove_player,
        (GM, 0x0010): mm.update_connection,
        (GM, 0x0012): mm.set_player_custom_data,
        (GM, 0x001D): mm.update_connection,
    }
