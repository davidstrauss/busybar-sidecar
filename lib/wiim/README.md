# WiiM / LinkPlay local control

`wiim_client` controls a WiiM (LinkPlay-based) player on the LAN. This page describes the player's local interfaces as a reference for extending it.

Status used in the tables:
- **Used**: called by `wiim_client`.
- **Known**: behaviour and arguments are established.
- **Name only**: the command exists. Its arguments and response are not confirmed. Check them against a player before using it.

# Transports

| Port | Protocol | Use |
|------|----------|-----|
| 443 | HTTPS, self-signed certificate | HTTP API `/httpapi.asp?command=…` on current firmware. No authentication. |
| 80 | HTTP | HTTP API on older firmware. |
| 4443 | HTTPS with mutual TLS | HTTP API plus `/data/sys.log` and `/upload.asp`. Requires the vendor's client certificate, so it is not usable here. |
| 59152 (some builds 49152) | HTTP | UPnP: device description at `/description.xml`, SOAP control at `/upnp/control/<service>`. |

The HTTP API answers with plain `OK`/`Failed` for setters and with JSON for most getters. Commands and arguments are separated by `:`. Arguments that are not URL-safe must be percent-encoded, and some commands take hex-encoded text instead.

# HTTP API

## Status and device

| Command | Status | Notes |
|---------|--------|-------|
| `getStatusEx` | Used | Device information as JSON: name, firmware, network, UUID and more. |
| `getPlayerStatus` | Known | Playback state, source mode, volume, mute, loop mode, position, title. |
| `getDeviceInfo` | Name only | |
| `getStaticIpInfo` | Name only | |
| `getNetwork`, `setNetwork:` | Name only | |
| `setDeviceName:<name>` | Known | |
| `getShutdown`, `setShutdown:<seconds>` | Known | Sleep timer. `-1` cancels it. |
| `timeSync:<YYYYMMDDHHMMSS>` | Known | Sets the clock (UTC). |
| `setTimezone:`, `setTimezoneEx:` | Name only | |
| `reboot` | Known | |
| `restoreToDefault` | Known | Factory reset. |
| `getsyslog` | Name only | |
| `getDebugInfo` | Name only | |

## Playback

`setPlayerCmd:<sub-command>` controls playback:

| Sub-command | Status | Notes |
|-------------|--------|-------|
| `pause`, `resume`, `onepause` | Known | `onepause` toggles. |
| `stop`, `prev`, `next` | Known | |
| `seek:<seconds>` | Known | |
| `vol:<0..100>` | Known | Also `vol%2b%2b` / `vol--` for one step. |
| `mute:<0|1>` | Known | |
| `loopmode:<n>` | Known | Repeat and shuffle mode. |
| `switchmode:<source>` | Known | Input source, e.g. `wifi`, `line-in`, `bluetooth`, `optical`, `hdmi`, `phono` (depends on the model). |
| `slave_channel:<n>` | Name only | Channel of a multiroom follower. |
| `play:<url>` | Known | Plays a URL. |

| Command | Status | Notes |
|---------|--------|-------|
| `MCUKeyShortClick:<n>` | Used | Starts preset `n` (1-based). |
| `setMaxVolume:` | Name only | |
| `setVolumeControl:` | Name only | Fixed or variable output volume. |
| `setChannelBalance:` | Name only | |
| `setSoftMute:` | Name only | |

## Multiroom

| Command | Status | Notes |
|---------|--------|-------|
| `multiroom:getSlaveList` | Known | Followers of this leader. |
| `multiroom:SlaveKickout:<ip>` | Known | |
| `multiroom:SlaveVolume:<ip>:<vol>` | Known | |
| `multiroom:SlaveChannel:` | Name only | |
| `multiroom:SlaveDeviceName:` | Name only | |
| `multiroom:LeaveGroup` | Known | Run on a follower. |
| `multiroom:Ungroup` | Known | Run on the leader. |
| `ConnectMasterAp:` | Known | Joins a leader's group. |
| `multiroom:getnamegrouplist`, `multiroom:setcurrentnamegroup:`, `multiroom:savenamegrouplist:` | Name only | Named groups. |
| `multiroom:subwooferPair:`, `multiroom:subwooferForget:`, `multiroom:subwooferGetPairInfo` | Name only | |

## Equalizer and audio

| Command | Status | Notes |
|---------|--------|-------|
| `EQOn`, `EQOff` | Known | |
| `EQGetList` | Known | Preset names as JSON. |
| `EQLoad:<name>` | Known | |
| `EQGetStat` / `EQStat` | Name only | |
| `EQSet:Bass:`, `EQSet:Treble:` | Name only | |
| `EQv2GetList`, `EQv2Load:`, `EQv2Rename:`, `EQv2Delete:` | Name only | Second-generation EQ presets. |
| `EQGetLV2Band`, `EQSetLV2Band:`, `EQGetLV2SourceBand:`, `EQSetLV2SourceBand:`, `EQSourceOff:`, `EQSourceSave:` | Name only | Parametric EQ, per source. |
| `getNewAudioOutputHardwareMode`, `setAudioOutputHardwareMode:` | Name only | Output (line, optical, coax, …). |
| `setAudioInputEnable:` | Name only | |
| `getSubwoofer`, `setSubLPF:` | Name only | |
| `setRoomCorrection:` | Name only | |

## Bluetooth

All are name only: `getbtstatus`, `getbthistory`, `delbthistory:<mac>`, `startbtdiscovery:<seconds>`, `stopbtdiscovery`, `getbtdiscoveryresult`, `clearbtdiscoveryresult`, `connectbta2dpsynk:<mac>`, `disconnectbta2dpsynk:<mac>`, `connectbta2dpsource:<mac>`, `btdisconnectall`, `getbtpairstatus`, `startbtserver:<n>`, `stopbtserver:<n>`.

## Lights

All are name only: `LED_SWITCH_SET:<0|1>`, `LED_SWITCH_GET`, `getLightOperationBrightConfig`, `setLightOperationBrightConfig:<json>`.

## Routines

All are name only. Routines are stored on the player: `getAllRoutines`, `createRoutine:<payload>`, `updateRoutine:<payload>`. The payload format has not been confirmed.

## Casting to other speakers

All are name only: `audio_cast:get_speaker_list`, `audio_cast:scan_speaker`, `audio_cast:speaker_enable:`, `audio_cast:speaker_disable:`, `audio_cast:speaker_set_volume:<id>:<vol>`.

# UPnP

Services listed in `/description.xml`:

| Service | Control URL | Use |
|---------|-------------|-----|
| `urn:schemas-upnp-org:service:AVTransport:1` | `/upnp/control/rendertransport1` | Standard. `wiim_client` uses `Play`, `Pause` and `GetTransportInfo`. |
| `urn:schemas-upnp-org:service:RenderingControl:1` | `/upnp/control/rendercontrol1` | Standard. `wiim_client` uses `SetVolume` and `GetVolume`. |
| `urn:schemas-upnp-org:service:ConnectionManager:1` | `/upnp/control/renderconnmgr1` | Standard. |
| `urn:schemas-wiimu-com:service:PlayQueue:1` | `/upnp/control/PlayQueue1` | Queues and presets, see below. |
| `urn:schemas-wiimu-com:service:LightManager:1` | `/upnp/control/LightManager1` | Lights. Actions not confirmed. |

PlayQueue actions:

| Action | Status | Notes |
|--------|--------|-------|
| `GetKeyMapping` | Used | Preset list (`KeyList` XML, with `MaxNumber`). |
| `SetKeyMapping` | Name only | Writes the preset list. |
| `CreateQueue`, `ReplaceQueue`, `DeleteQueue`, `BackUpQueue` | Name only | |
| `BrowseQueue`, `GetQueueIndex` | Name only | |
| `AppendTracksInQueueEx`, `RemoveTracksInQueue` | Name only | |
| `PlayQueueWithIndex` | Name only | Starts a queue at a track. |
| `SetQueueLoopMode`, `SetQueuePolicy` | Name only | |
| `GetAlarmQueue`, `SetAlarmQueue` | Name only | Alarm content. |
| `SetSpotifyPreset` | Name only | |
| `SetMediaServerInfo` | Name only | |
| `GetInfoEx`, `GetControlDeviceInfo`, `GetUserInfo` | Name only | |
