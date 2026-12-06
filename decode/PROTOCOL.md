# CareCam Pro / Huiyun / YGTek (ZJ-TRAS "China Telecom SmartHome") — local protocol

Tested live against YGTek AJL33PQ0866 (Fullhan FH8626V100, fw YGT...-v230511.1400),
dual-lens (wide 3.6mm=lens0, tele=lens1), pan/tilt.

## Transport (CONFIRMED live)
- Command channel: TCP 16668. 8-byte header + body.
  header = 23 24 | METHOD_hi METHOD_lo | bodylen(big-endian, 2B) | EncType(0x30 plain / 0x31 AES) | 00
- Login req METHOD 3114 is sent PLAINTEXT (EncType 0x30). Everything else AES-128-CBC.
- AES key = IV = first 16 ASCII bytes of the OwnerToken (from the account/device binding).
  The 3115 reply returns a session EncKey/EncLoad; use first 16 bytes of each as key/iv after login.
- Auth = UserToken = the OwnerToken verbatim. NO CLOUD needed: the device validates it locally.
- Reply METHOD = request+1 (3114->3115, 3428->3429), field CODE "0" = success.
- Video is a SEPARATE media channel; simplest path is the firmware RTSP server:
  rtsp://admin:admin123456@<ip>:8554/profile0 (main) /profile1 /profile2 (same wide lens, 3 qualities).

## Confirmed commands (live)
- 3114/3115 login.
- 3428/3429 PTZ. BODY {"PTZType":"0","PTZControl":"1|2|3|4","Step":"8","Speed":"8"} (values are strings).
  Directions: 1=UP 2=DOWN 3=LEFT 4=RIGHT (only these; no diagonals, no zoom via PTZ).
  Stop: PTZControl "0" observed to stop movement live (CODE 0). The SDK also has a dedicated
  stopCtrlPtz command (Cmd_StopPtzOption) — prefer confirming its numeric code before shipping.

## Command SURFACE (names/params/enums HIGH confidence from decompiled Java;
## numeric METHOD codes NOT yet extracted except the two above — need Ghidra on libbusiness.so)
- PTZ presets: add/goto/rename/delete (Cmd_*PtzPresetPoint*), cruise add/del/start, watch point.
- Lens: switchCamLens(did,lensId) = Cmd_SwitchPeerCamLen (live active lens); setDefaultLensId persisted.
  lensId indexes lensList; wide=lower focal, tele=higher. curLensId read from CameraBean.
- Camera cfg setters: IR mode (IRModeEnum AUTO0/AUTO_NOLAMP1/FULLCOLOR2/NATURAL3/IR4),
  inversion/flip, mirror, OSD text+pos (OSDPositionEnum 0..4), OSD on/off, WDR, cam on/off,
  video params, audio params. HDR/antiflicker/privacy via setInIoTBuss JSON. Generic: ctrlDeviceFunc.
- Device: get/set zone&time, reboot, factory reset, name, volume, version/upgrade, TF info/format,
  network info + wifi list/set, play sound, alarm/timer policy, human count.
- Events: register listener (callback, no request); device pushes EventInfBean async;
  EventID 100000=motion, 100001=human. Enable/disable via setAlarmPolicy.
- Media (separate channel): openLiveStream/closeStream, getLiveStreamImage (JPEG snapshot),
  record calendar/list, openRecordStream/seek, downloads; talkback push.

## To finish the numeric-code table (safe, offline)
Load libbusiness.so (armeabi-v7a) in Ghidra; for each Cmd_*, read the 16-bit method constant it
passes into the request/header builder, and the iTrd_Json_AddItemToObject key strings for body
fields. DO NOT brute-force method codes against a live camera (space includes reboot/factory-reset).

## Onboarding for real users (not yet built)
The only per-user secret is the OwnerToken. To avoid manual config dumps, log into the ZJ/CareCam
cloud once (loginByEmail/Mobile -> token), fetch the device OwnerToken, then run fully local.

## CONFIRMED numeric METHOD codes (from libbusiness.so, family A = JSON, high byte 0x34)
| command | METHOD | body | status |
|---|---|---|---|
| login | 3114/3115 | UserToken,OsType,SDKVersion,EncType,EncKey,EncLoad | LIVE ✓ |
| PTZ move | 3428/3429 | PTZType"0", PTZControl 1=up 2=down 3=left 4=right, Step, Speed | LIVE ✓ |
| PTZ stop | 3428 | PTZType"0", PTZControl"0" (or PTZType"3") | LIVE ✓ |
| goto preset | 3428 | PTZType, PresetID | high conf |
| **lens switch** | **3450/3451** | **LenID (0=wide, 1=tele)** | LIVE ✓ |
| set default lens | 34b4 | AutoFlag, DefaultLenId | high conf |
| DANGER reboot | 3412 | ChannelID | AVOID |
| DANGER factory reset | 3416 | (empty) | AVOID |

Legacy CmdOld_* use a different binary channel (class 5, 1-byte cmd id) — not needed; the 34xx JSON family works live.
Full command surface (IR mode, OSD, WDR, inversion, presets, events, media) mapped in earlier notes; remaining 34xx codes readable with the same movs-low-byte + movs r3,0x34 pattern.

## Audio / speaker (decoded on paper; needs a live noise-making test to finish)
Two transports share TCP 16668, same 8-byte header (Tras_EncMsgHead). Demux on byte[2]:
- command/JSON: byte[2] = 0x30-0x37 (e.g. METHOD hi 0x34). Body AES per EncType byte.
- STREAM DATA: byte[2] = 0x50 ('P'), byte[3] = msgtype (0x13 live A/V, 0x12 sound-file). PLAINTEXT.

Stream data header: 23 24 | 50 | msgtype | BE len | 00 00 | BE channelID | BE blockCtr | raw bytes.
Audio = G.711 mu-law, 8000 Hz, mono, 160-byte (20ms) frames.

Easy TTS route (upload clip then play):
1. Open: JSON command BuildSoundFileReq, BODY {ChannelID, SoundName, FileSize}. METHOD unknown; probe
   showed 34A6/34A8/34AA/34AC are accepted (one is the sound-file open) - needs a live upload to confirm which.
2. Upload: raw file bytes in 0x50/0x12 packets (12-byte header above), blockCtr increments.
3. Play: METHOD 34A4 {CtrlType:"1", Name}. (confirmed)
Known sound cmds: list 34A0 {SoundType}, delete 34A2 {Name}, play 34A4, volume 34B0, audio param 342A.
Cloud TTS (needs internet): 5206 {Text, VoiceType}.

Remaining unknowns (need a live capture or noise-making trial): exact sound-file-open METHOD,
the clip container the device expects, blockCtr rule, whether open must be ACKed before data,
and pure-audio inner header size (14 vs 22 bytes) for real-time push.
Play-sound of an EXISTING clip (button "Play sound b1") is fully working via 34A4.

## More commands (CareCam Pro 2.9.48, libbusiness.so arm64; static analysis)
Method codes read from each Cmd_* function (high byte 0x34 + low byte), checked against the
live-confirmed 342e (IR mode) and 3450 (lens). Body values are strings unless noted.
| command | METHOD | body |
|---|---|---|
| go to preset | 3428 | PTZType "1", PresetID |
| start cruise | 3428 | PTZType "2", CruiseID |
| save / rename preset | 3422 | SetCmd "1", PresetID, Name, PicID |
| delete preset | 3422 | SetCmd "2", PresetID |
| PTZ self-check (calibrate) | 3448 | (empty) |
| OSD on/off | 34d0 | DisplayFlag, OSDType "1" (always 1; the SDK books it as OSDCustomSwitch = the name text) |
| inner IoT on/off | 3432 | AIIoTType, AIIoTID, OpenFlag (+ PropType, PropID only for NVR channels) |
| control an IoT device | 3430 | AIIoTType, AIIoTID, Param (JSON string) |
| set timer policy | 3436 | SetCmd "1", OpenFlag, PolicyID, PolicyName, Week, StartTime, EndTime, LoopType, Day, Action[{AIIoTType, AIIoTID, Output}] |
| delete timer policy | 3436 | SetCmd "2", PolicyID |
| get zone and time | 343e | (empty) → BODY {Zone (s east of UTC), SyncFlag, Time "YYYY-MM-DD HH:MM:SS " (camera local, trailing space), DstArea, DstZone} |
| set zone and time | 343c | Time, SyncFlag "1", Zone, DstUseFlag "0", Area "", TimeMode "0" (seen in the app log) |

Config sync 331c: in the app ConfType is a bit flag (DeviceCfgItemEnum: DEVICE 1, CAMERA 2,
PTZ 4, IN_IOT 8, IOT_HUB 16, TIME_POLICY 32, ALARM_POLICY 64, SYSTEM 128), but LIVE the
AJL33PQ0866 ignores it and always returns Device, Camera, PresetSetting, InAIIoT and System
(System holds keys). Timer policies are never returned, so a lamp timer can't be read back.
Inner IoT types (AIIoTTypeEnum): MOTION 1000, RECORD 1002, SNAP 1005, PTZ 1006,
INNER_LAMP 1007 (white lamp), INNER_STATE_LAMP 1008 (status LED), BUZZER 1009.
The IN_IOT block has the abilities (LampAbility, StatusLampAbility, MotionAbility, ...) and
IoTS[{AIIoTType, AIIoTID, OpenFlag, Prop}].

White lamp: the app has no direct "on". "On for N minutes" = delete timer policies 20 and 21,
set IR mode Auto, then set policy 20 from now (camera time, seconds since midnight) to
now + N*60, Day = today, Action [{AIIoTType 1007, AIIoTID 0, Output {CtrlType "1"}}]. If that
crosses midnight, policy 20 ends at 86400 and policy 21 covers 0.. on the next day. Off =
delete 20 and 21. (The newer "LightMode" screen uses the vendor cloud, not this.)

### Checked live on the AJL33PQ0866 (2026-12-06)
- Presets 3422/3428 work. The save reply is BODY {Point {X, Y, Z}}; PreSets items use
  "PresetId" (lower-case d), "Name", "PicID", "Point".
- 3432 motion detection OpenFlag 0/1 works and reads back in InAIIoT.IoTS.
- 3436 set/delete of policy 20 is accepted (CODE 0); deleting a policy that does not exist is
  also CODE 0. This camera has no lamp (LampAbility 0), so the light itself is untested.
- 34d0 works (OSDCustomSwitch follows DisplayFlag) but the camera sends no 34D1 reply,
  sometimes a stray 3402 instead: send it without waiting.
- 343e: the camera clock had fallen back to 2026-09-30 (it was 2026-12-06), zone 28800.
- 343c set zone and time works: after it, 343e returned the sent time and Zone 3600, SyncFlag 1.
- 3448 PTZ self-check: accepted once (CODE 0) and later unanswered, but the camera never moved
  (3 tries, watched). Not used by the integration.
- 341E camera on/off and 3434 microphone on/off take BODY {"Status": "0"|"1", "CamID": "0"}
  (seen in the app log). State: Camera.CamStatus / Camera.MicroPhoneStatus. A body with the
  wrong key ({"CamStatus": 1}) is accepted and sets the flag to 0. With either flag at 0, RTSP
  video and audio kept flowing (checked with packet counts): the flags only affect the app/cloud
  (the app shows a "camera closed" view).
- 3412 reboot: BODY {"ChannelID": "0"}; the camera answers again ~25 s later.
- The boot voice ("welcome to use") is built into the firmware: it plays equally loud with
  speaker volume 55, 10 and 0, it is not in the 34A0 sound list, and the app has no command
  to turn it off.
