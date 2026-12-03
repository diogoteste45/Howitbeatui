# FIFA 10 online revival — research notes

Working notes for building a Blaze server for the FIFA 10 (Xbox 360) recomp.
All addresses are in `fifadllzf.xex` (image base 0x82300000) unless stated.

## How to capture

1. `python server/capture.py` (listens on 127.0.0.1: 42127-42130, 10041, 10071, 80, 443; logs to `server/logs/`)
2. `game/run.ps1 -Online -NetLog -Gamertag <name>`
   - `-Online` → `--online_enabled=true --online_server_ip=<Server> --user_gamertag=<name>`
   - `-NetLog` → `--net_packet_log=true` and `FIFA10_PROBES=1` (game-side probes → `probe_trace.log`)
3. Logs: `game/out/build/release/run.log`, `probe_trace.log`, `server/logs/capture_*.log`

## Findings

### Startup sequence (2026-11-10)
1. `XOnlineGetServiceInfo(0x45410004)` (XLIVEBASE 0x58007) → SDK answers `online_server_ip:42127`.
2. `XNetConnect` to that address → CONNECTED.
3. **XLIVEBASE 0x0005000E** (async), sent by `sub_83159318` (request type 0x604) from the DirtySock
   NetConn auth step `sub_82C2B618`:
   - request, 20 bytes, little-endian: XUID (8) | machine id (4) | 0x000000FA | title id 0x454108BC
   - result buffer 1502 bytes (alloc tag 'ncon'); caller expects ERROR_IO_PENDING then success
   - FIFA 09 never sends it. Looks like an Xbox LIVE auth-token request whose token Blaze login
     consumes (game strings: AUTH_ERR_INVALID_TOKEN, "The supplied auth token was invalid").
   - SDK now answers success with an empty (zeroed) result → NetConn should reach '+onl'.
4. After that: still **no socket / DNS / connect** — the game shows "Unable to connect to the EA
   servers" (title screen auto-login and the online menu).

### FIRST BLAZE PACKET (2026-11-10 20:39) — plaintext, TCP 127.0.0.1:42100
After LoadIspAccountInfo got a country (0x5000E result byte +56 = 103 "us"), LoginStateConnect
ran and the game connected to **TCP 42100** (redirector) and sent, unencrypted:

```
00 B6 00 05 00 01 00 00 00 00 00 00   header: len=0xB6, component=5 (Redirector),
                                       command=1 (getServerInstance), err=0, type=0 (request), id=0
8B392B 18 "2.7.2.0"            BSDK  (Blaze SDK 2.7.2.0)
8B4A6D 1F 15 "Sep  5 2009 05:53:50"  BTIM
8ECBB4 17 "FIFA10"             CLNT
8F3AF5 18 "FIFA360"            CSKU
8F6972 12 "1"                  CVER
93392B 18 "7.5.4.0"            DSDK  (DirtySDK)
96ED80 16 "stest"              ENV
9B0A64 D0 01 / DA1B35 00 ...   (two more fields, to decode)
9F4867 1B "FifaTester"         GTAG
E35A64 98 B13EBABEBABEBABE 00  (XUID)
B2F8C0 74 "enUS"               (locale)
BA1B65 1F 0F "fifa-2010-xbl2"  NAME
C2C874 16 "Xenon"              PLAT
C32BE6 1E "xbox360Secure"      PROF
```
TDF (Blaze 2 compact form): tag = 3 bytes (4 chars x 6 bits, +0x20); then a type/length byte:
high nibble = type (1 = string), low nibble = length if < 0xF, else 0xF + varint length.
The game waits ~10 s for a reply, then closes. Next: answer getServerInstance with this server's
address and implement the Blaze handshake.

### Blaze server status (2026-11-10 21:05) — `server/blaze_server.py`, codec `server/heat.py`
Heat TDF format fully worked out (see heat.py docstring; decoder vtable 0x8242E0C8, encoder
0x8242E130). Lists: header size nibble = number of dimensions (1), varint count, one element type
byte (read before the first element), elements; **empty lists are omitted** by the encoder. Map
details still to confirm from real data.
Header: len u16, component u16, command u16, error u16, type u16 (0 req, 0x1000 reply,
0x2000 notify, 0x3000 error), id u16.

Working sequence (game logs "LoginStateLogin::Process() - Blaze login succeeded"):
1. Redirector 0x05/0x01 getServerInstance → ADDR union[0] VALU{HOST, IP u32, PORT u16}, SECU int8,
   XDNS u32 → game connects to TCP 10041.
2. Util 0x09/0x07 preAuth (CDAT{LANG,TYPE}, CINF{MAC}, FCCR{CFID}) → {CONF{}, QOSS{}, SVER}.
3. Util 0x09/0x02 ping (every 15 s), 0x09/0x01 fetchClientConfig CFID=OSDK_CORE/CLIENT/NUCLEUS/
   WEBOFFER/EASW (empty reply OK so far).
4. Auth 0x01/0xAA xboxLogin {GTAG, XUID} → {RSLT int32, SESS{BUID u32, KEY, MAIL, PDTL{DSNM, LAST
   u32, PID i64, XREF u64, XTYP i32}, UID i64}} **plus notifications** UserSessions 0x7802/2
   (user added: ALOC u32, EXBB blob, EXID u64, ID u32, NAME, PID string) and 0x7802/1
   (DATA struct, USID u32). Without the notification the login times out after 30 s.
5. Util 0x09/0x08 postAuth (reply TELE{}, TICK{}).
6. Post-login burst: Util 0x05 {CMAC}, 0x45/0x02, UserSessions 0x08 {HWFG}, Messaging 0x0F/0x02
   (subscribe TYPE 'game','room','alrt','club'), CensusData 0x0A/0x01, 0x15/0x0A {UPDT},
   League 0x0D/0x04 {ONLN}, Clubs 0x0B/0x0A28, more configs (OSDK_TICKER, OSDK_SPONSORED_EVENT,
   OSDK_NETRADIO, OSDK_ROSTER), Clubs 0x0B/0x0514 (find clubs), **OSDKSettings 0x0801/1
   fetchSettings, 0x0801/2 fetchSettingsGroups**, Stats 0x07/0x0F.

**OSDKSettings solved (21:30):** fetchSettings (0x0801/1) reply class sub_82D82F98 =
{LSIN list<IntSetting>, LSST list<StringSetting>}; fetchSettingsGroups (0x0801/2) reply class
sub_82D83018 = {LGRP list<Group>}, Group = {ID, LSET list<string>, LVWS list<View{ID, LVDS
list<{ID, TOGG int32}>}>}. O_TKfilter must be a string setting, O_LANG an int setting. Groups and
views needed so far: O_SG_TCKR{O_TKfilter,...}, O_SG_USER with views MUPSET/INV/UGEN/UACCT/ULCKR
(UACCT must contain O_SPAMEA, O_SPAMPART). Name globals: 0x8398B000..0x8398B0F8.

After settings: Util 0x0C, Stats 0x03, Auth 0x1E, Mail 0x0E/0x01 {MSET}, Messaging subscribe
'onlg', Util 0x06, Clubs 0x0640, League 0x0D/0x17, component 0x45/1 (hub content: LCAL, MODE
'FREEROAM', PLAT 'XBL2', TITL, TOKN 'Token_1', USID) → currently error reply.
Then the front end builds the online hub and crashed on the WebOffer promo tile: Title/Text getters
(sub_8294A6F0/A720) return null without a downloaded offer → game fix Fix_WebOfferNullString.

**Previous blocker (solved):** OSDKSettings. Empty success → crash: sub_829042C8 gets settings manager
('stgm'), a group, then setting "O_TKfilter" and calls it without a null check. Error reply → the
game logs out. Need real settings data. Classes: StringSetting sub_82D828A0 {DEF string, HLAB, ID,
LABL, LOCF enum, TOGG enum}; IntSetting sub_82D82AD8 {DEF int32, HLAB, ID, LABL, LOCF, MPVL map,
TOGG}; sub_82D82C48 {DEFS, HLAB, ID, TOGG, VAL}; Group sub_82D82ED0 {ID, LSET list, LVWS list};
View sub_82D82E50 {ID, LVDS list}; sub_82D82F98 {LSIN list, LSST list}. Setting names used by the
game: O_SG_USER/TCKR/QMSG/SYSS/LCKR/NRAD (groups), O_TKfilter/TKfriend/TKsport, O_PRIV, O_LANG, ...

TDF catalogue of 265 classes: `server/fifa10_tdf_catalog.txt` (regenerate with
`server/tools_tdf_catalog.py`; misses some members — check a class with a call-site pairing scan).
Notification dispatchers: UserSessions sub_82D5DC80 (ids 1-4), others listed by searching
"could not handle unknown notification type".

### Login flow as observed with probes (2026-11-10, after the fixes below)
Fixes in the SDK: XLIVEBASE 0x5000E answered (success, empty); `XamUserGetMembershipTierFromXUID`
→ Gold (6); `XamUserGetOnlineCountryFromXUID` → user_country; XConfig user 0x0F → 0.
1. `ConnectionManagerConcrete::Login` → `StartLogin`: Blaze service **"fifa-2010-xbl2"** (r7=1, r8="true").
2. NetConn: '+xbl' → '+onl'.
3. `LoginStateCheckUser::Process`: "All checks passed." (not logged in, nobody else, membership OK,
   not guest, not restricted).
4. `LoginStateIsp::Start` → **flow restarts** at `LoginStateCheckUser::Start`; `LoadConfig` /
   `Connect` never run → "Unable to connect to the EA servers".
   `LoginStateIsp::Process` (sub_82920A40) checks NetConnStatus('plug') and ('conn') and whether
   the user is signed in to LIVE (messages at 0x8238D384..0x8238D608, error code OSDK_SIGNIN_REQUIRED).

Login state classes: vtable slot 2 = Start, 3 = Cancel, 4 = Process, 5 = Cleanup.
CheckUser vt 0x823BB2E0, Isp vt 0x823BB38C (Process sub_82920A40), LoadConfig vt 0x823BB3E0
(Process sub_829A1B60, "Configuration download succeeded"), ShowMaintenance vt 0x823BB62C.

### Probe workflow
Generic probes Probe0..15 (`game/src/probes.cpp`, labels in kNames) placed via
`game/fifadllzf_hooks.toml`; output `probe_trace.log` when FIFA10_PROBES=1 (`run.ps1 -NetLog`).
After editing hooks, **build twice** (codegen rewrites .cpp files after ninja planned the build).

### DirtySock NetConn (`sub_82C2BAD8`, object r31)
- state at +336, status fourcc at +344: '+onl' (online), '+xbl', '-svc', '-gat', '-net' ...
- state 6 → auth step `sub_82C2B618` → on success status '+onl'.

### Blaze login flow (EA "ConnectionManager" / "LoginState*" classes)
| Function | What |
|---|---|
| sub_829541B8 | ConnectionManagerConcrete::StartLogin — "Login started. Server: [%s:%u]" |
| sub_829545A8 | ConnectionManagerConcrete::Login |
| sub_829544A8 | ConnectionManagerConcrete::PerformRetry |
| sub_829B43B8 | ConnectionManagerConcrete::CancelLoginHelper |
| sub_8294C6A8 | LoginStateConnect ctor |
| sub_8294C820 | LoginStateConnect::Process (state at +60; logger object at +12, Log(level, msg) = vtable slot 0) |
| sub_828F2430 | LoginStateConnect::onBlazeStateChange |
| sub_82988190 | LoginStateLogin ctor |

### Blaze components / commands
Full name table extracted to `fifa10_blaze_names.txt` (394 names: components Arson, Authentication
[xboxLogin, expressLogin, login, ...], CensusData, Clubs, CommerceInfo, DynamicMessaging,
UserSessions, GameManager, GameReporting, League, Locker, Mail, Messaging, MyLiveSeason,
OSDKSettings, Playgroups, ProfileAnywhere, Redirector, Registration, Rooms, Stats, Tournaments,
Util, WebofferSurvey).
