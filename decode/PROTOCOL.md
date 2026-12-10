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
| **set stream video param** | **3418/3419** | **StreamID, Resolution, EncType, SmartEncFlag, Quality, FrameRate, BitRate (note: the read-back 331c key is misspelled "BiteRate"), RateType, FrameInterval, CamID — every field is needed, not just the one changed** | LIVE ✓ |
| DANGER reboot | 3412 | ChannelID | AVOID |
| DANGER factory reset | 3416 | (empty) | AVOID |

Resolution codes (app enum `CameraResolutionAbility`; each Streamer's `ResolutionAbility` field
is a bitmask of the codes that model supports): 240p=4096, 360p=1, 480p=2, 720p=4, 960p=8,
1080p=16, 1200p=32, 300w=64, 400w=128, 500w=256, 4k=512, 8k=1024, 1440p=2048. On the
AJL33PQ0866 the sensor (GC1054, 1280×720 native per `/app/sensor.def`) defaulted to code 16
("1080p") — i.e. the camera was upscaling 720p to a fake 1080p, no real extra detail. Setting
`Resolution` to 4 via 3418 removed the upscale (confirmed 1280x720 over RTSP) and, on this
unit, *lowered* encoder CPU use while frame rate went 17→25 fps.

Other 3418 fields, measured live on the AJL33PQ0866 (each set, then config and ONVIF
`GetVideoEncoderConfigurations` read back, then the RTSP stream measured with ffprobe):

- **The camera answers CODE 0 even to values it does not support and keeps its own.**
  Only the read-back tells. So every set must be followed by a 331C read and a compare.
- `BitRate` (read back as `BiteRate`) is a level, the cap in kbit/s is (ONVIF `BitrateLimit`),
  one table for every stream: 1=96, 2=128, 3=196, 4=256, 5=384, 6=512, 7=768, 8=1024, 9=1536,
  10=2048, 11=2560, 12=3072, 13=4096; 14 and up → CODE -1. Each stream clamps it to its own
  range: main (720p) 256–4096, sub and low (360p) 96–2048. Factory: main 7 (768), sub 5 (384),
  low 2 (128).
- `FrameInterval` is the GOP length in frames (ONVIF `GovLength`), 1–400 (above clamps to 400).
  **Factory main stream: 2** — a keyframe every 2nd frame (measured: 49 I / 49 P in 8 s,
  I ≈ 15 KB, P ≈ 2.8 KB), which spends most of the bitrate on keyframes. At 50, a keyframe
  is ≈ 62 KB (4× the detail) and P frames on a still scene ≈ 0.7 KB.
- `RateType`: 0 = CBR (still scene, cap 2048: 1212 kbit/s), 1 = VBR (same scene: 257 kbit/s).
  2 and 3 read back as 1.
- `SmartEncFlag`: 0/1 stick (2 reads back as 1).
- `EncType` (2 = H.264; `VideoEncAbility` is the bitmask, 2 here): 1, 3, 4, 5 read back as 2.
- `Quality`: every value 0–10 reads back as 2 (fixed on this model).
- The read-back only works for the **main stream**. After a 3418 on StreamID 1 (sub), 331C
  keeps the old `FrameRate` (30) while ONVIF `FrameRateLimit` and the RTSP stream (counted
  by the clock) show the new one (10).
- StreamID 2 (profile2, "Low": 640x360, 5 fps) is not in 331C `Streamers`, but 3418 sets it
  (ONVIF `V_ENC_002` follows).
- So the integration and the web app read resolution, frame rate, bitrate and GOP from ONVIF
  `GetVideoEncoderConfigurations` (all three streams, real values) and only rate control,
  smart encoding and codec from 331C; without ONVIF, 331C alone (main and sub).
- All three streams are encoded all the time, with no client connected (`/proc/driver/enc`
  `Encode Cnt`: main 30/s, sub 30/s, low 5/s). Hardware encode time per frame: 720p ≈ 19 ms,
  1080p ≈ 42 ms, 640x360 ≈ 5 ms. So 1080p alone does not fit in a 33 ms frame (30 fps): the
  VPU drops 1 frame in 3 (`VPU_ABONDON_FRM_CNT`) and 1080p gives 20 of 30 fps (15 of 25 at
  50 Hz), with the sub stream at 10 fps just the same. 720p keeps every frame.
- Sensor frame rate (`/proc/driver/isp` `Sensor FPS`) comes from the 50/60 Hz mode:
  `/app/abin/app.cfg` `fps_50hz:gc1054_mipi=25`, `fps_60hz:gc1054_mipi=30`. The internal tool
  `/app/bin/cmd set_vsrc_mode 60` switches it live (25 → 30 fps). In low light the sensor
  halves its frame rate; ONVIF imaging `MaxExposureTime` 33000 (µs) stops that.

3418 was found by following `Java_..._NativeCommand_setVideoParam` → `ZJ_SetPeerCamEncParam`
→ `Cmd_SetPeerVideoParam`, which calls the generic frame-builder `Tras_SendDataToPeer(reqBuf,
0x34, 0x18, jsonStr)` — the same function ~120 other `Cmd_Set*/Cmd_Get*` use, each with its own
method-byte pair, so it's the function to `axt` from if you need another still-unknown method.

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
- The voice prompts ("welcome to use" at power-on, "okay" when the WiFi connects) play equally
  loud with speaker volume 55, 10 and 0, are not in the 34A0 sound list, and the app has no
  command to turn them off. They are files in /app/res/wav: see addons/better-voice-prompts/README.md.

## Full command table (every Cmd_* in libbusiness.so with its METHOD)

Extracted from the CareCam Pro app (libbusiness.so, arm64): each `Cmd_*` function builds its
frame with `Tras_SendDataToPeer(req, HI, LO, json)`, and HI/LO are the METHOD. Cross-checked
against the camera firmware (`apollo` has the matching `zj_*` handlers). "LIVE" = tested on my
AJL33PQ0866; "static only" = read from the code, never sent. Several functions share one
METHOD and differ by a body field: 3428 by `PTZType` (0 move, 1 go to preset, 2 start cruise,
3 stop), 3422/3424/3436/3438 by `SetCmd` (1 add/set, 2 delete). Never send the DANGER rows
to try them out.

| METHOD | app function | body keys | status |
|---|---|---|---|
| 3360 | GetPhotoFramePicList | DID AIIoTType AIIoTID Module PageNo PageSize | static only |
| 3394 | SetPeerIotBussToCloud | DID AIIoTType AIIoTID OpenFlag Buss | static only |
| 340e | CtrlDevFunc | ChannelNum AIIoTType AIIoTID PropType PropID Param | static only |
| 3410 | StartPeer3DPosition | CamID | static only |
| 3412 | SetPeerReboot | ChannelID | ⚠️ DANGER: reboots |
| 3414 | CheckPeerDevVersion | (empty) | static only |
| 3416 | ReturnToFactorySettings | (empty) | ⚠️ DANGER: factory reset |
| 3418 | SetPeerVideoParam | StreamID Resolution EncType SmartEncFlag Quality FrameRate BitRate RateType FrameInterval CamID | LIVE ✓ |
| 341a | SetPeerCamInversionType | InversionType Inversion CamID | LIVE ✓ |
| 341c | SetPeerCamOsdInf | Position Name | static only |
| 341e | SetPeerCamStatus | CamStatus Status CamID | LIVE ✓ |
| 3422 | AddPeerPtzPresetPoint | SetCmd PresetID Name PicID | LIVE ✓ |
| 3422 | AddPeerPtzPresetPointEx | SetCmd PresetID Name PicID | LIVE ✓ |
| 3422 | DeletePeerPtzPresetPoint | SetCmd PresetID | LIVE ✓ |
| 3422 | SetPeerPtzPresetPointName | SetCmd PresetID Name PicID | LIVE ✓ |
| 3424 | AddPeerPtzCruise | SetCmd CruiseID OpenFlag CruiseName PresetPoints PresetID Speed CriuseType AutoHome Action AIIoTType AIIoTID OutPut | LIVE ✓ |
| 3424 | DeletePeerPtzCruise | SetCmd CruiseID | LIVE ✓ |
| 3426 | DeletePeerPtzWatchPoint | SetCmd | static only |
| 3426 | SetPeerPtzWatchPoint | SetCmd PresetID WatchTime | static only |
| 3428 | StartPeerPtz | PTZType PTZControl Speed Step | LIVE ✓ |
| 3428 | StopPtzOption | PTZType | LIVE ✓ |
| 3428 | TurnPeerPtzToCruise | PTZType CruiseID | LIVE ✓ |
| 3428 | TurnPeerPtzToPresetPoint | PTZType PresetID | LIVE ✓ |
| 342a | SetAudioParam | EncType SampleRate Channel Depth | static only |
| 342c | SetPeerRecordProp | OpenFlag RecordLoop RecordFull StreamID ChannelID | static only |
| 342e | SetPeerCamIrRedWorkMode | IRRedMode CamID | LIVE ✓ |
| 3430 | CtrlPeerAiIotDev | AIIoTType AIIoTID Param | LIVE ✓ |
| 3432 | SetPeerInIotOpenFlag | AIIoTType AIIoTID PropType PropID OpenFlag | LIVE ✓ |
| 3432 | SetPeerInIotProp | AIIoTType AIIoTID ChannelNum PropType PropID Prop | LIVE ✓ |
| 3432 | SetPeerStorage | Mode Items Selected MaxSize UsedSize Path | LIVE ✓ |
| 3434 | SetPeerMicPhoneStatus | MicroPhoneStatus Status CamID | LIVE ✓ |
| 3436 | DeleteTimerPolicy | SetCmd ChannelNum PolicyID | LIVE ✓ |
| 3436 | SetTimerPolicy | ChannelNum SetCmd Policy OpenFlag PolicyID PolicyName Week StartTime EndTime LoopType Day Action AIIoTType AIIoTID Output | LIVE ✓ |
| 3438 | DeleteAlarmPolicy | SetCmd ChannelNum PolicyID AIIoTType AIIoTID | static only |
| 3438 | SetAlarmPolicy | ChannelNum SetCmd Policy AIIoTType AIIoTID PolicyID OpenFlag PolicyName Prop Events TriggerType Interval EventID Week StartTime EndTime SpanFlag SnapFlag Status Action OutPut FenceID SceneID ge TriggerInfo linkPort | static only |
| 343c | SetPeerZoneAndTime | Time SyncFlag Zone DstUseFlag Area TimeMode | LIVE ✓ |
| 343e | GetPeerZoneAndTime | (empty) | LIVE ✓ |
| 3440 | AiIotSearch | AutoAddFlag | static only |
| 3442 | AddFenceCoordinate | Direction RegionPoints | static only |
| 3444 | DelFenceCoordinate | RegionID | static only |
| 3446 | ChangeFenceCoordinate | RegionID Direction RegionPoints | static only |
| 3448 | SetPtzSelfCheck | (empty) | LIVE ✓ |
| 344a | SetPeerWaitSleepTime | AwakeInterval | static only |
| 344c | FormatPeerHardDisk | StoragePath | ⚠️ DANGER: erases the SD card |
| 344c | FormatPeerTfCard | (empty) | ⚠️ DANGER: erases the SD card |
| 344e | GetPeerTfCardInf | (empty) | LIVE ✓ |
| 3450 | SwitchPeerCamLen | LenID | LIVE ✓ |
| 3452 | AddAiIotToHub | AIIoTType AIIoTID OpenFlag | static only |
| 3454 | GetIotsStatus | (empty) | static only |
| 3456 | SetAiIotInHubOpenFlag | AIIoTType AIIoTID OpenFlag | static only |
| 3456 | SetAiIotNameInHub | AIIoTType AIIoTID IoTName | static only |
| 3456 | SetAiIotPropInHub | AIIoTType AIIoTID Prop | static only |
| 3458 | RemoveAiIotFromHub | AIIoTType AIIoTID | static only |
| 345a | RemoveAllAiIotsFromHub | (empty) | static only |
| 345c | NoticeDevDownloadSound | FileUrls FileID | static only |
| 3466 | SetPeerDevName | ChannelNum DevName | static only |
| 3468 | PlayPeerAlarmFile | (empty) | static only |
| 346e | SetPeerCamWDR | Status | LIVE ✓ |
| 3470 | SetPeerWifi | SSID Password | ⚠️ DANGER: changes Wi-Fi (camera can drop off the network) |
| 3472 | GetPeerCurNetInfo | (empty) | LIVE ✓ |
| 3474 | GetPeerWifiList | (empty) | static only |
| 3476 | GetPeerEventCalender | ChannelNum Date EndDate | static only |
| 3478 | GetPeerEventList | ChannelNum Date PageSize | static only |
| 347a | GetPeerRecordCalender | ChannelNum Date EndDate | static only |
| 347c | GetPeerRecordAxis | ChannelNum Date PageSize | static only |
| 347e | GetPeerJpgFileList | Date PageSize SnapType CamID ChannelNum | static only |
| 3480 | GetPeerJpgCalender | Date EndDate ChannelNum CamID | static only |
| 3482 | SetAndAddPeerApDevice | GID SSID BindCode Password NativeUser DstArea Country | static only |
| 3484 | SetPeerStartUpgrade | (empty) | ⚠️ DANGER: starts a firmware upgrade |
| 3486 | SetPeerStopUpgrade | (empty) | ⚠️ DANGER: stops a firmware upgrade |
| 348e | SetPeerGBCfgInfo | EnableFlag Enable35114 RefreshContact StreamId SipProtocal RemotePswd Channel AlarmChannel RemoteInf LocalInf RegistInterval RegistExpire HeartBeat HeartBeatTimeouts | static only |
| 3494 | DeleteScenePolicy | SetCmd SceneID | static only |
| 3494 | SetScenePolicy | SetCmd SceneID SceneName Action AIIoTType AIIoTID Output | static only |
| 3498 | SetPeerRelayOpenFlag | Flag | static only |
| 349c | NoticePeerUploadLogFile | ErrDesc | static only |
| 349e | SetDevAutoUpgrade | Flag WeekDay Time | ⚠️ DANGER: auto-upgrade schedule |
| 34a0 | GetPeerSoundFileList | SoundType | LIVE ✓ |
| 34a2 | DeletePeerSoundFile | Name | static only |
| 34a4 | PlayPeerSoundFile | CtrlType Name | LIVE ✓ |
| 34a6 | SetRelayDevAwakeStatus | CtrlType | static only |
| 34b0 | SetDevVolume | Volume | LIVE ✓ |
| 34b2 | SetMaxSessionCount | MaxSessionCnt | static only |
| 34b4 | SetDefaultLenId | AutoFlag DefaultLenId | static only |
| 34ba | SetLowPowerDevAwake | (empty) | static only |
| 34c4 | GetPeerPtzStatus | (empty) | LIVE ✓ |
| 34c6 | SetCurrSceneMode | CurrentMode | static only |
| 34c8 | SetSceneModeParam | Param | static only |
| 34d0 | SetPeerCamOsdOpenFlag | DisplayFlag OSDType | LIVE ✓ |
| 34d4 | SetHumanCountParam | OpenFlag Interval | static only |
| 34d6 | SetAiAutoInPutFlag | OpenFlag | static only |
| 34d8 | SetLenFocalLenth | CamID LenID CtrlType Derection ZoomValue | static only |
| 34da | GetAILableList | PageCnt PageNo | static only |
| 34dc | GetAIPicFileList | PageCnt PageNo | static only |
| 34de | ResetPeerCTEI | Produce_Root UserInf | ⚠️ DANGER: resets the cloud identity |
| 34f6 | SetPeerEnergyModelParam | ModeId Uplevel Downlevel AIIotType AIIotId OutPut Action | static only |
| 34f8 | SetAcceptDevCallStatus | Status | static only |
| 34fe | SetPeerEnergyWorkType | WorkType ModeId | static only |
| 388c | GetPeerPowerLevelStat | DID StartTime EndTime StatCycle | static only |
