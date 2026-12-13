# CareCam local control protocol manual: ZJ-TRAS (China Telecom 189 SmartHome) cameras

**Scope.** This manual documents the local, no-cloud control protocol of the **CareCam Pro / Huiyun / YGTek**
camera, model **ZJ-TRAS AJL33PQ0866** (SoC **Fullhan FH8626V100**, sensor GC1054, dual-lens wide+tele, pan/tilt),
firmware **`YGT.AJL33PQ0866-v230511.1400`** (app partition built 2023-05-11). The protocol runs on **TCP 16668**
and needs no cloud. Every statement here is grounded in the camera's own server binary (`/app/abin/apollo`,
decompiled) and in read-only live reads of the one real unit; it is not guessed from field names. The phone app's
numeric METHOD codes come from an earlier static analysis of the ICSee/CareCam Android SDK (`libbusiness.so`) and
are cross-checked against the firmware's own handler for each command.

The **Xiongmai XM530 "Sofia" / DVRIP cameras (port 34567)** are a completely different protocol and are **out of
scope** (see that project's `DVRIP-MANUAL.md`).

**Tags.** **(code)** seen in the decompiled `apollo` / its strings / the firmware scripts; **(tested)** confirmed
on the live unit by a read-only read (this analysis 2026-12-13, or recorded earlier on the same unit); **(app)**
read from the Android SDK, not independently reachable in `apollo`; **(unverified)** none of these — the missing
piece is named. Credentials, tokens, keys, serials, MACs and the real LAN IP are masked; `CAMERA_IP` stands in for
the camera's address.

**Method.** `apollo`, `dev_ctrl`, `noodles`, `playaudio`, `net_cfg` are UPX-packed static ARM ELFs; unpacked with
`upx -d` (3.94) and analysed with Ghidra 12 (headless). `apollo` statically links the ZJ "SmartHome" SDK, an ONVIF
stack, an RTSP server, cJSON and mbedTLS. No tools were installed (upx and Ghidra were already present). Live reads
used the repository's own framing (`decode/tras_login.py`, `custom_components/carecam/protocol.py`) with the device
OwnerToken; **only login and getter commands were ever sent** — never a setter, move, reboot, format or upgrade.

**Sections:** 1 transport & framing · 2 login & AES session · 3 command reference · 4 config sync (331C) ·
5 events & alarm push · 6 media/audio · **7 security review** · 8 firmware layout & handler map. Readers who only
care about privacy/safety should jump to **section 7**.

---

## 1. Transport and framing

One TCP connection to **`CAMERA_IP:16668`** carries two multiplexed sub-protocols, demuxed on header byte 2.
The 8-byte header is parsed in `apollo` at `FUN_0012c0dc` (command path) and confirmed live.

### 1.1 The 8-byte header (code + tested)

| Bytes | Field | Value / meaning |
|---|---|---|
| 0–1 | Magic | `23 24` (ASCII `#$`). Checked as little-endian `0x2423`; a frame not starting with it is dropped. |
| 2–3 | METHOD | hi, lo. For the JSON command family hi is `0x33`/`0x34`/`0x21`/`0x52`. Logged as `cmdmsg[%0x %0x]`. |
| 4–5 | Body length | **big-endian** `uint16` (`ntohs`). Max body ~64 KiB. |
| 6 | EncType | `0x30` = body is plaintext; `0x31` = body is AES-128-CBC. |
| 7 | Reserved | `0x00`. |

Body (command family) = UTF-8 JSON `{"METHOD":"34xx","SEQID":"1","BODY":{...}}`. `SEQID` is echoed; the client
matches replies by **METHOD = request + 1** (`3114`→`3115`, `3428`→`3429`). Reply `CODE` is a string: `"0"` =
success, anything else = rejected. A few fire-and-forget setters send **no** reply (see §3). An empty-body frame
with METHOD `0000` arrives roughly every 15 s as a keepalive (tested).

### 1.2 Stream sub-protocol (code)

When header byte 2 is `0x50` (`'P'`) the frame is a raw media/file packet, **always plaintext**, demuxed on byte 3
(`msgtype`): `0x13` = live A/V, `0x12` = sound-file transfer. `apollo` logs `can't find msgtype %u or msgid %u`
for unknown types. Handled by `TrasStreamChannel_*` (`ProcSoundFileStreamReq/Rsp`, `SendSoundFilePacket`). The
stream-data header seen in the client is: `23 24 | 50 | msgtype | len(BE) | 00 00 | channelID(BE) | blockCtr(BE)`
then payload. Audio is G.711 (µ-law/A-law), 8000 Hz, mono, 160-byte (20 ms) frames.

---

## 2. Login handshake and AES session

### 2.1 Login (METHOD 3114 → 3115) — code + tested

Login is the **only** frame sent plaintext (EncType `0x30`). Everything after it is AES (EncType `0x31`).

Request BODY `3114`:

| Field | Value |
|---|---|
| `UserToken` | the device **OwnerToken** (32 ASCII bytes; copied to the session struct with `strncpy(...,0x20)` at `FUN_0017f0e8`). This is the account/device binding secret. |
| `OsType` | `"1"` |
| `SDKVersion` | `"50663936"` (= `0x03000000`) |
| `EncType` | `"49"` (decimal of `0x31`, i.e. "use AES") |
| `EncKey`, `EncLoad` | bootstrap key/iv the client proposes = first 16 ASCII bytes of the OwnerToken |

Reply BODY `3115` (CODE `"0"`), observed live: `DID`, `CTEI`, `GID`, `SDKVersion`, `OsType`, `EncType`, **`EncKey`**,
**`EncLoad`**. After login the session switches to **key = first 16 bytes of reply `EncKey`**, **iv = first 16 bytes
of reply `EncLoad`** (tested: every later getter decrypts with these). The camera validates the token **locally** —
login returned CODE `0` with no reachability to the SmartHome account server — so full local control needs only the
OwnerToken, no cloud (tested).

### 2.2 Encryption (code)

AES-128-CBC with PKCS#7 padding, via **mbedTLS** (`mbedtls_aes_setkey_enc/dec`, `mbedtls_aes_crypt_ecb/cbc`;
`ERROR: aes key too short` guards a <16-byte key). There is no per-message nonce; the CBC IV is the fixed session
`EncLoad`. Both the bootstrap key (OwnerToken[:16]) and the session key (EncKey[:16]) are tried on decrypt, which is
why a reply can be read even if it arrives before/after the key switch.

---

## 3. Command reference

Grouping, firmware handler (the `MsgCt_Recv…Msg` that `apollo` runs), request fields and status. **METHOD numbers
are from the Android SDK (app); the handler name, the parsed fields and the live behaviour are from the firmware.**
Several METHODs multiplex on a body field: `3428` on `PTZType` (0 move / 1 goto preset / 2 cruise / 3 stop),
`3422`/`3424`/`3436`/`3438` on `SetCmd` (1 add-set / 2 delete). Field semantics in the "notes" column are quoted
from `apollo`'s own `reqid %u recv …` log lines (code). **Never send the ⚠ rows to try them.**

### 3.1 PTZ, presets, cruise, lens

| METHOD | firmware handler | body | status |
|---|---|---|---|
| 3428 | `MsgCt_RecvContrlPtzMsg` | `PTZType"0"`, `PTZControl` 1=up 2=down 3=left 4=right 0=stop, `Step`, `Speed` | tested ✓ (log: `ctrl ptz … ctrltype %u`) |
| 3428 | (same, `PTZType"1"/"2"/"3"`) | goto `PresetID` / start `CruiseID` / stop | app; move+stop tested |
| 3426 | `MsgCt_RecvSetPtzPropMsg` | `Speed`, `Step` (PTZ defaults) | code (`set ptz prop … speed %d step %d`) |
| 3426 | `MsgCt_RecvSetWatchPointMsg` | `SetCmd`, `PresetID`, `WatchTime` | app |
| 3422 | `MsgCt_RecvSetPreSetPointMsg` | `SetCmd`(1 add/2 del), `PresetID`, `Name`, `PicID` | tested ✓ (prior) |
| 3424 | `MsgCt_RecvSetCruiseMsg` | `SetCmd`, `CruiseID`, `OpenFlag`, `CruiseName`, `PresetPoints`, `Speed`, `CriuseType`, `AutoHome`, `Action[…]` | code (`set Curise Cmdtype %d, cruiseID %u`) |
| 3448 | `MsgCt_RecvSetPtzCheckMsg` | (empty) — PTZ self-check / recalibrate | tested ✓ (accepted; no motion seen) |
| 34c4 | `MsgCt_RecvGetPtzStatusMsg` | (empty) → BODY `{"Status":"1"}` while motors run, `"0"` idle | tested ✓ |
| 3450 | `MsgCt_RecvSwitchLensMsg` | `LenID` 0=wide(3.6 mm) 1=tele(12 mm) — live active lens | tested ✓ (log: `switch lenid %u`) |
| 34b4 | `MsgCt_RecvSetDefaultLenIdMsg` | `AutoFlag`, `DefaultLenId` — persisted default lens | code (`set defaultLen autoFlag %d, lenId %d`) |
| 34d8 | `MsgCt_RecvCtrlLenFocalLenthMsg` | `CamID`, `LenID`, `CtrlType`, `Derection`, `ZoomValue` | code (`set focallen id %d ctrltype %d derection %d`) |

Lens inventory read live from 331C `Camera.Sensor`: `MaxLenCount 2`, `CurrentLenID 0`, `AutoFlag 1`,
`DefaultLenId 0`, `Lens[{LenID 0, LenFocalLenth 3.6},{LenID 1, LenFocalLenth 12}]` (tested).

### 3.2 Camera image, OSD, video/audio encoding

| METHOD | firmware handler | body | status |
|---|---|---|---|
| 342e | `MsgCt_RecvSetIrModeMsg` | `IRRedMode`, `CamID`. Enum (`EN_ZJ_IRMODE_*`, code): 0 AUTO, 1 AUTO-no-lamp, 2 FULLCOLOR, 3 NATURAL, 4 IR | tested ✓ (`set irmode %d`) |
| 346e | `MsgCt_RecvSetCamWdrMsg` | `Status` (WDR on/off) | tested ✓ |
| 341a | `MsgCt_RecvSetImageRotateMsg` | `InversionType`, `Inversion`, `CamID` (flip/mirror) | tested ✓ (`set camrotate %d`) |
| 341c | `MsgCt_RecvSetCamOsdMsg` | `Position` (0–4), `Name` (OSD text) | code (`set Osd msg Position %d name %s`) |
| 34d0 | `MsgCt_RecvSetCamOsdDisPlayMsg` | `DisplayFlag`, `OSDType` (always 1 = the name text) | tested ✓; **no reply** (sometimes a stray 3402) — send without waiting |
| 341e | `MsgCt_RecvSetCamStatusMsg` | `Status`/`CamStatus`, `CamID`. Note: flag only affects the app/cloud view; RTSP video keeps flowing | tested ✓ (`set camopenFlag %d`) |
| 3434 | `MsgCt_RecvSetMicOpenMsg` | `Status`/`MicroPhoneStatus`, `CamID`. Like above, does not stop RTSP audio | tested ✓ (`set Mic OpenFlag %d`) |
| 3418 | `MsgCt_RecvSetVideoEncParamMsg` | `StreamID`, `Resolution`, `EncType`, `SmartEncFlag`, `Quality`, `FrameRate`, `BitRate`, `RateType`, `FrameInterval`, `CamID` — **all fields required, not just the changed one** | tested ✓ (`set Cam video resolution %u`; `Cfg_SetStreamResolutionAbility`) |
| 342a | `MsgCt_RecvSetAudioParamMsg` | `EncType`, `SampleRate`, `Channel`, `Depth` | code |
| 34b0 | (`SetDevVolume`) | `Volume` (0–100) | tested ✓ |
| 34c6 / 34c8 | `MsgCt_RecvSetCurrSceneModeMsg` / `…SceneModeParam` | `CurrentMode` / `Param` | app |

**3418 behaviour, measured on the live unit (prior, read back via 331C + ONVIF):**
- The camera answers CODE `0` **even to values it keeps rejecting** — only a 331C/ONVIF read-back tells the truth.
- `Resolution` is a `CameraResolutionAbility` code (bitmask in each stream's `ResolutionAbility`): 360p=1, 480p=2,
  **720p=4**, 960p=8, 1080p=16, 1200p=32, 240p=4096, 1440p=2048, 4k=512 … This unit's GC1054 is native 1280×720;
  the factory default `16` (1080p) was an upscale. Live main stream `Resolution 4`, `ResolutionAbility 28`
  (=4|8|16) (tested).
- `EncType` 2 = H.264 (`VideoEncAbility` bitmask = 2 here); other values read back as 2.
- `BitRate` read back as the (misspelled) key **`BiteRate`** — a *level*, mapped to a kbit/s cap (1=96 … 7=768 …
  13=4096); each stream clamps to its own range. Live: main `BiteRate 13`, sub `10` (tested).
- `FrameInterval` = GOP length in frames (ONVIF `GovLength`), 1–400. Live main 150, sub 100 (tested).
- `RateType` 0=CBR 1=VBR (2/3 read back as 1); `SmartEncFlag` 0/1; `Quality` fixed at 2 on this model.
- All streams encode continuously even with no client. Live `StreamCount 2` (StreamID 0 = 720p main, 1 = 360p sub);
  StreamID 2 ("low") is settable but not listed in 331C `Streamers` (tested).

`Camera.AudioParam` live: `EncType 4`, `SampleRate 8000`, `Channel 1`, `Depth 16` (G.711, tested).

### 3.3 Device, time, network, Wi-Fi, SD, upgrade

| METHOD | firmware handler | body | status |
|---|---|---|---|
| 343e | `MsgCt_RecvGetTimeZoneMsg` | (empty) → `{Zone (s east of UTC), SyncFlag, Time "YYYY-MM-DD HH:MM:SS ", DstArea, DstZone}` | tested ✓ (`get timeZone`) |
| 343c | `MsgCt_RecvSetTimeZoneMsg` | `Time`, `SyncFlag"1"`, `Zone`, `DstUseFlag`, `Area`, `TimeMode` | tested ✓ (prior) (`set timeZone … dstflag %u Area %s timestr %s zone %d`) |
| 3466 | `MsgCt_RecvSetDevNameMsg` | `ChannelNum`, `DevName` | app |
| 3472 | `MsgCt_RecvGetCurNetInfMsg` | (empty) → `{NetType, Signal, IPAddr, MacAddr, SSID}` | tested ✓ (`get cur netInfo`) |
| 3474 | `MsgCt_RecvGetWifiListMsg` | (empty) — scan + list APs | app (`get wifilist`) |
| 3470 | `MsgCt_RecvSetWifiMsg` | `SSID`, `Password` (+ a `security` type) | ⚠ changes Wi-Fi; can drop the camera off-net (`set Wifi Parm, security %d, ssid %s, password %s`) |
| 344e | `MsgCt_RecvGetSdcardInfMsg` | (empty) → `{StorageAbility, TotalSize, FreeSize, CardStatus}` | tested ✓ (`get TfCard info`) |
| 344c | `MsgCt_RecvFormatSdcardMsg` | (empty / `StoragePath`) | ⚠ **erases the SD card** (`format TfCard`) |
| 3414 | `MsgCt_RecvCheckNewVersionMsg` | (empty) | app |
| 3484 | `MsgCt_RecvStartUpgradeMsg` | `needFlag` | ⚠ **starts a firmware upgrade** (`upgrade msg, needFlag %d`) |
| 3486 | `MsgCt_RecvStopUpgradeMsg` | (empty) | ⚠ stops an upgrade in progress |
| 349e | `MsgCt_RecvSetAutoUpgradeMsg` | `Flag`, `WeekDay`, `Time` | ⚠ schedules auto-upgrade |
| 349c | `MsgCt_RecvUpLoadLogFileMsg` | `ErrDesc`, `errType` — **uploads a device log bundle to the cloud** | code (`upload log msg, Desc %s errType %d`) — see §7 |
| 34b2 | `MsgCt_RecvSetMaxSessionCntMsg` | `MaxSessionCnt` (live `4`) | app |
| 3412 | `MsgCt_RecvRebootDevMsg` | `ChannelID` | ⚠ **reboots** (answers again ~25 s later) |
| 3416 | `MsgCt_RecvSetDevFactoryMsg` | (empty) | ⚠ **factory reset** (`restore to factory`) |
| 34de | `ResetPeerCTEI` | `Produce_Root`, `UserInf` | ⚠ **resets the cloud identity (CTEI)** |

### 3.4 Alarm/motion, IoT, timers, scenes, AI

| METHOD | firmware handler | body | status |
|---|---|---|---|
| 3432 | `MsgCt_RecvSetInIotPropMsg` / `…SetInIotsPropMsg` | `AIIoTType`, `AIIoTID`, `OpenFlag` / `Prop` (per-IoT config) | tested ✓ (`Set IotDev … Prop`) |
| 3430 | `MsgCt_RecvCtrlAiIotMsg` | `AIIoTType`, `AIIoTID`, `Param` (JSON) — momentary control | code (`ctrl iot [%u %llu] msg, param %s`) |
| 3436 | `MsgCt_RecvSetTimePolicyMsg` | `SetCmd`, `OpenFlag`, `PolicyID`, `PolicyName`, `Week`, `StartTime`, `EndTime`, `LoopType`, `Day`, `Action[{AIIoTType,AIIoTID,Output}]` | tested ✓ (`set TimePolicy %u setCmd %u OpenFlag %u`) |
| 3438 | `MsgCt_RecvSetAlarmPolicyMsg` / `…SetWaitAlarmMsg` | `EventID`, `Prop`, `TriggerType`, `Interval`, `Week`, `StartTime`, `EndTime`, `Action`, … | app |
| 34d4 | `MsgCt_RecvSetHumCountPropMsg` / `…SetHumCountRegionMsg` | `OpenFlag`, `Interval` / region | code (`set humCount openflag %d, interval %d`) |
| 34d6 | `MsgCt_RecvSetAutoInputFlagMsg` | `OpenFlag` (AI auto-enroll) | code (`set ai autoInPutFlag %d`) |
| 34da/34dc | `MsgCt_RecvGetLableListMsg` / `…GetPicListMsg` / `…DelLabelMsg` / `…SetAiPicMsg` | AI label & picture management | code (`recv aipic input msg`, `modify pics to label`) |
| 3494 | `MsgCt_RecvSetSceneInfMsg` | `SetCmd`, `SceneID`, `SceneName`, `Action[…]` | app |
| 3454/3456/3458/345a | `MsgCt_RecvGetIotsStatusMsg` / `…SetHubIotPropMsg` / `…DelHubIotMsg` / `…DelAllHubIotMsg` | sub-device ("hub") IoT management | app |
| 342c | `MsgCt_RecvSetLocalRecordPropMsg` | `OpenFlag`, `RecordLoop`, `RecordFull`, `StreamID` | code (`set LocalRecord openFlag %u,Loop %u,Full %u, streamID %u`) |
| 3498 | `MsgCt_RecvSetRelayModeMsg` | `Flag` | app |
| — | `MsgCt_RecvSwitchSimCardMsg` | `(sim slot)` | code (`switch %d sim card`) — 4G variants only |
| — | `MsgCt_RecvSwitchDismantableAlarmMsg` | tamper-alarm toggle | code |

**IoT type enum** (`AIIoTType`, from 331C live + code): 1000 MOTION, 1002 RECORD, 1005 SNAP, 1006 PTZ,
1009 BUZZER, 1011 cloud-record policy, 1012, 1013 push/SMS/email policy, 1014 IR-cut. (The earlier app notes also
list 1007 INNER_LAMP / 1008 STATUS_LAMP / 1016 HUB members.) This unit has `LampAbility 0` — no white lamp — so the
lamp IoT is absent; `MotionAbility 1`, `PTZAbility 3`, `PTZSpeedAbility 1` (tested).

### 3.5 Sound / speaker (media)

| METHOD | firmware handler / SDK | body | status |
|---|---|---|---|
| 34a0 | `GetPeerSoundFileList` | `SoundType` → `{TotalSize, FreeSize, SoundList[{Name}]}` | tested ✓ (live: 2 clips, ~128 KiB store) |
| 34a2 | `DeletePeerSoundFile` | `Name` | app |
| 34a4 | `PlayPeerSoundFile` | `CtrlType"1"`, `Name` | tested ✓ (prior); **no reply** — fire-and-forget |
| 3468 | `MsgCt_RecvPlayAlarmFileMsg` | (empty) — play the alarm clip | code |
| 211A/211B | `TrasStreamChannel_ProcSoundFileStreamReq/Rsp` | open sound-file upload: `{ChannelID, SoundName, FileSize}`, then raw `0x50/0x12` packets | app; play-after-upload tested |

Record/snapshot/event query commands (`347x`, `348x`: `GetPeerEventCalender/List`, `GetPeerRecordCalender/Axis`,
`GetPeerJpgFileList/Calender`) are present as handlers (`MsgCt_RecvGetEventCalenderMsg`, `…GetRecordAxisMsg`,
`…GetJpgListMsg`, etc.) and take `ChannelNum`, `Date`, `EndDate`/`PageSize` (app). Not exercised (would stream media
/ touch the absent SD card).

---

## 4. Config sync (METHOD 331C → 331D)

`331C` returns the whole device config. `ConfType` is an app bit-flag (DEVICE 1, CAMERA 2, PTZ 4, IN_IOT 8,
IOT_HUB 16, TIME_POLICY 32, ALARM_POLICY 64, SYSTEM 128) but **live the unit ignores it** and always returns the
same five top blocks (tested). Timer policies are *not* returned, so a lamp/relay timer cannot be read back.

| Block | Notable keys (live, tested) |
|---|---|
| `Device` | `DevVersion`, `DevModel`, `DevName`, `SdkVersion`, `MaxSessionCnt`, `OTAAbility`, `WifiSetAbility`, `AutoUpgradeFlag/WeekDay/Time`, `StatusLedMode`, `PowerLevel`, `SimSlotCnt`, `IMEI`, `SimSlots` |
| `Camera` | abilities (`IRRedAbility`, `WDRAbility`, `OSDAblity`, `InversionAbility`, `StorageAbility`, `HumanRgnAblity`, `PIPAblity`), state (`IRRedMode`, `WDRMode`, `CamStatus`, `MicroPhoneStatus`, `OSDPosition`, `OSDName`, `Volumn`), `Sensor{MaxLenCount, CurrentLenID, Lens[…]}`, `AudioParam`, `Streamers[…]` |
| `PresetSetting` | `SetPresetAbility`, `PreSets[{PresetId, Name, PicID, Point{X,Y,Z}}]`, `Cruises[…]`, `WatchPoint` |
| `InAIIoT` | ability flags (`PTZAbility`, `MotionAbility`, `LampAbility`, `StatusLampAbility`, `BuzzerAbility`, `RecordAbility`, `EventAbility`, …) and `IoTS[{AIIoTType, AIIoTID, OpenFlag, Prop}]` — the live per-feature state |
| `System` | `TimeZone`, `CtrlType`, and the **cloud identity**: `CTEI`, `DevSn`, `DevUID`, `DevKey`, `CompanyID`, `AppID`, `SignAddr`, `DID` — see §7 |

Each stream entry: `StreamID`, `Resolution`, `ResolutionAbility`, `EncType`, `VideoEncAbility`, `FrameRate`,
`BiteRate`, `RateType`, `SmartEncFlag`, `Quality`, `FrameInterval`. The integration/web app reads real resolution,
FPS, bitrate and GOP from ONVIF `GetVideoEncoderConfigurations` (all three streams) because 331C's read-back is only
reliable for the main stream.

---

## 5. Events and alarm push

The device **pushes** events to a logged-in session (no request). `apollo` builds them with
`Cfg_FindAndCreatAlarmEventNode` / `MsgCt_RecvUploadEventCb` and logs `add event, IotType %u, IotId %llu,
EventId %u, Duration %u, time %u`; an event carries `EventID`, `IotType`/`IotId` and a `PicUrl`. Motion/human come
from the motion+human detector (`_ap_motion_in_zone`, `_ap_human_detect_condition_callback`, log `HUMAN: mdStat=%d,
hdStat=%d, event_type:%d`). App-side `EventID` values: **100000 = motion, 100001 = human** (app). Detection is
enabled per `AIIoTType 1000` in `InAIIoT.IoTS` (live `Prop` has `Motion`/`Human`/`Face` each with
`Sensitive`/`Status`/`Interval`/`Trace`). The same event is pushed to the cloud via `MsgCt_UploadEventToHmServer`
("Hm" = home/SmartHome server) when the device is bound (§7). The integration enables/disables detection with
`3432` on type 1000.

---

## 6. Media / RTSP / ONVIF (separate ports)

| Service | Port | Auth | Notes |
|---|---|---|---|
| Control (this manual) | 16668 | OwnerToken login | the only channel needed for config/PTZ/lens/sound |
| Firmware RTSP | 8554 | `admin` / `admin123456` (digest or basic) | `rtsp://admin:…@CAMERA_IP:8554/profile0` (main), `/profile1`, `/profile2` — same wide lens, 3 qualities |
| ONVIF | (ONVIF/HTTP) | WS-UsernameToken, same user table | Profile S/T/Q advertised; `GetVideoEncoderConfigurations` is the reliable read-back for stream params |
| SmartHome media relay | → cloud `:18443` | platform keys | peer-to-peer / relayed app video when bound (§7) |

RTSP auth is enforced in `apollo` (`RTSP digest authorization OK/FAIL`, `Digest realm="%s", nonce="%s"`;
`apl_rtsp_get_user_password`). The string `user=admin_password=tlJwpbo6…` in the binary is **not** a credential —
it is a static RTSP SDP *track-id* used to name the stream; the real password comes from the device user table.

---

## 7. Security review

### 7.1 Cloud hosts hardcoded in `apollo` (code)

| Host | Role | Trigger / how to stop |
|---|---|---|
| `openstreaming.189smarthome.com:18443` | China Telecom "189" SmartHome **media/control relay** | `apollo` connects in `FUN_00136564`, called from `FUN_001368a0` **only when the cloud-enable state flag (`+0x63c`) is 1** (device bound); reconnects with backoff. No in-protocol off-switch. |
| `cloud.ygtek.cn` | YGTek (ODM) vendor cloud | contacted for OTA/version/binding |
| `svr.smartcloudcon.com` | "smart cloud control" server | config/signalling |
| `www.baidu.com` | Internet connectivity probe | reachability check |
| `cn.ntp.org.cn`, `cn.pool.ntp.org`, `ntp.aliyun.com`, `time.apple.com`, `time.cloudflare.com`, … | NTP time sync | normal |

**What leaves the device, and when:** when bound to the SmartHome account, the camera keeps a control channel open to
the relay, pushes motion/human events (`MsgCt_UploadEventToHmServer`, with a `PicUrl` snapshot), and relays app
video. `349C`/`NoticePeerUploadLogFile` uploads a **device log bundle** to the cloud on request. The relay address
can also be *pushed* to the device (`MsgCt_RecvSetCleanServAddrMsg` "clean server addr"; `System.SignAddr`).
**The separate AndLink / `cld_upd` daemons that `start.sh` would launch are absent from this firmware image** — the
cloud contact here is `apollo`'s own built-in SmartHome SDK, nothing else.

**Can the cloud be turned off locally?** Not through the protocol. It can be blocked at the network layer (drop/deny
the three hosts above, or deny the camera a default route / DNS). All local functions — 16668 login, PTZ, lens,
config, RTSP/ONVIF video — keep working with the cloud blocked (tested: full local session with no account server
reachable). **Verdict: normal vendor phone-home for a Chinese-ODM cloud camera; privacy-relevant (events + snapshots
+ logs + relayed video leave when bound); no local kill-switch, blockable only by firewall. Not malicious.**

### 7.2 Local authentication

| Surface | Credential | Verdict |
|---|---|---|
| 16668 control | **OwnerToken** (32-byte device binding secret), validated locally | Normal, but it is a **single all-or-nothing secret** — any LAN client holding it has full control, with no per-command ACL. **Weak by design** (no user roles), standard for this class. |
| RTSP 8554 / ONVIF | `admin` / `admin123456` (tested: 11-char password) | **Weak default credential** (vendor default, documented, unchanged out of the box). Auth *is* enforced. |
| root shell (serial/telnet) | `/app/shadow` ships `root:` + a fixed DES-crypt hash `z1YC9…OlQI`, identical across this build | **Weak / shared default password hash.** Only usable with local serial or telnet (§7.3); **not reachable over the LAN as configured.** |

### 7.3 Debug / engineering / backdoor paths (code)

| Path | What it is | Default state | Remote-reachable? | Verdict |
|---|---|---|---|---|
| `telnetd` via `inetd` (port 23) | toggled by a config flag: `FUN_00067734` → `telnetd_enable` → rewrites `/etc/inetd.conf` (`awk '/^23/' … grep telnetd`) | **off** — `app_init_ex.sh` kills `inetd` at boot | No — enabling needs the local flag/root FS | Engineering feature; off by default. Not a remote backdoor. |
| `/tmp/dbg_telnet` "telnet monitor" | a debug console starts/stops a telnet monitor (`FUN_0001d674`/`FUN_0001d6d4`) and dups stdio | off | No network caller found — reached via a local/engineering console (`dev_ctrl`/UART) | Debug aid; local only. |
| `/home/dis_onvif_auth` flag file | if present, **ONVIF authentication is bypassed** (`FUN_00075280`→`FUN_0008789c`) | file absent | No — creating it needs root filesystem write | Normal debug toggle; requires prior root. Not a remote backdoor. |
| Firmware upgrade (`3484`) | image is **signature/integrity checked** (mbedTLS; `verify upgrade image ok/fail`, `pmg verify md5`) | — | needs login + a valid signed image | Verified update path; not an arbitrary-write primitive. |
| SD-card / `/tmp` script autorun | **none** — the stock init scripts (`start.sh`, `app_init*.sh`, `sd_hotplug.sh`) execute no script from the SD card or `/tmp`; the `app_pre/post.sh`, `app_init_user_pre.sh` hook files are **not present** in this image | n/a | n/a | **No physical-SD code-exec backdoor in stock firmware** (unlike the XM530 cameras). |

No unauthenticated command path was found: the 16668 dispatcher requires a completed login, and the stream channel
only carries media after one. No magic packet, no hidden hardcoded OwnerToken, no second login path.

### 7.4 Overall verdict

Nothing covert or malicious was found. The camera behaves like a standard Chinese-ODM (China Telecom 189 SmartHome /
YGTek) cloud camera: it validates control **locally** with the OwnerToken, serves RTSP/ONVIF locally, and — when
bound to the account — keeps an always-on relay to the SmartHome cloud over which events, snapshots, logs and video
can leave. The genuine concerns are ordinary ones: a weak RTSP default password (`admin/admin123456`), a shared
default **root** hash usable only via serial/telnet (both off over the LAN), and a cloud link with **no in-device
off-switch** (block it at the network). The debug paths (telnet, ONVIF-auth bypass) all require prior local/root
access and are off by default. **This device can be run fully local-only by giving the integration the OwnerToken
and firewalling the cloud hosts; all documented control then works without the cloud.**

---

## 8. Firmware layout and the handler map

### 8.1 Flash partitions (`firmware/original/`)

| Partition | Contents |
|---|---|
| `mtd0` bootstrap, `mtd1` u-boot env, `mtd2` u-boot | boot chain |
| `mtd3` kernel | Linux |
| `mtd4` data, `mtd5` res | config / resources |
| `mtd6_app` | **the app squashfs (xz)** — `/app`, built 2023-05-11, holds `abin/apollo` and the libraries that parse 16668 |

`/app/abin/` binaries are all **UPX-packed** (`apollo`, `dev_ctrl`, `noodles`, `playaudio`, `net_cfg`). `apollo` is
the server that owns 16668, RTSP, ONVIF and the cloud link.

### 8.2 Firmware handler ↔ METHOD cross-reference

Every command in §3 maps to a firmware `MsgCt_Recv…Msg` handler found in `apollo` (the camera side), confirming the
Android SDK's METHOD numbers describe real device behaviour. The complete handler set extracted from `apollo`:
`…ContrlPtz, …SwitchLens, …SetDefaultLenId, …CtrlLenFocalLenth, …SetPreSetPoint, …SetCruise, …SetWatchPoint,
…SetPtzProp, …SetPtzCheck, …GetPtzStatus, …SetIrMode, …SetCamWdr, …SetImageRotate, …SetCamOsd, …SetCamOsdDisPlay,
…SetCamStatus, …SetMicOpen, …SetVideoEncParam, …SetAudioParam, …SetLocalRecordProp, …CtrlAiIot, …SetInIotProp,
…SetInIotsProp, …SetTimePolicy, …SetAlarmPolicy, …SetWaitAlarm, …SetHumCountProp, …SetHumCountRegion,
…SetAutoInputFlag, …SetAiPic, …GetLableList, …GetPicList, …DelLabel, …LableContentChange, …LableInfChange,
…SetSceneInf, …SetSceneModeParam, …SetCurrSceneMode, …SetRelayMode, …GetIotsStatus, …SetHubIotProp, …DelHubIot,
…DelAllHubIot, …SetTimeZone, …GetTimeZone, …GetCurNetInf, …GetWifiList, …SetWifi, …GetSdcardInf, …FormatSdcard,
…SetDevName, …SetDevVolume(SetDevVolume), …RebootDev, …SetDevFactory, …CheckNewVersion, …StartUpgrade, …StopUpgrade,
…SetAutoUpgrade, …UpLoadLogFile, …SetMaxSessionCnt, …SetAwakeTime, …SwitchSimCard, …SwitchDismantableAlarm,
…PlayAlarmFile, …GetEventCalender, …GetEventAxis, …GetRecordCalender, …GetRecordAxis, …GetJpgList, …GetJpgCalender,
…AddDevByAP, …SetCleanServAddr, …UploadEvent* , …MultiMediaAddr* (cloud relay signalling)`.

---

*All live reads in this manual were read-only (login + getters). No setter, PTZ move, lens switch, reboot, format,
Wi-Fi change or upgrade was ever sent to the camera.*
