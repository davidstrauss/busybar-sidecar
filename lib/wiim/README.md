# WiiM / LinkPlay local control

`wiim_client` controls a WiiM (LinkPlay-based) player on the LAN. This page describes the player's local interfaces as a reference for extending it.

Status used in the tables:
- **Used**: called by `wiim_client`.
- **Known**: behaviour and arguments are established.
- **Name only**: the command exists. Its arguments and response are not confirmed. Check them against a player before using it.

Which commands a player accepts depends on the model and the firmware. Commands for hardware a model lacks (HDMI, phono, subwoofer output, display) fail or are ignored. `getStatusEx` and `getFeatureCapbility` report what a player supports.

# Discovery and transports

Players advertise the DNS-SD service `_linkplay._tcp` over mDNS. A PTR query for `_linkplay._tcp.local` is answered with one frame per player: a PTR record naming the instance (`<device name>._linkplay._tcp.local`) and, as additional records, its SRV, TXT and A records. `wiim scan` and `wiim set` without an address use this (`wiim_discovery`), on the Wi-Fi interface only.

Players also answer SSDP `M-SEARCH` for `upnp:rootdevice`, for the standard UPnP device and service types, and for the vendor search target `ssdp:wiimudevice`. The `LOCATION` header points at `/description.xml` on the UPnP port.

| Port | Protocol | Use |
|------|----------|-----|
| 443 | HTTPS, self-signed certificate | HTTP API `/httpapi.asp?command=…` on current firmware. No authentication. |
| 80 | HTTP | HTTP API on older firmware. |
| 4443 | HTTPS with mutual TLS | HTTP API, plus `/data/sys.log` (system log) and `/upload.asp` (file upload). Requires the vendor's client certificate, so it is not usable here. |
| 59152 (some builds 49152) | HTTP | UPnP: device description at `/description.xml`, SOAP control at `/upnp/control/<service>`, GENA events at `/upnp/event/<service>`. |

# HTTP API conventions

- Request: `GET /httpapi.asp?command=<name>[:<arg>[:<arg>…]]`. Commands are case-sensitive.
- Arguments that are not URL-safe are percent-encoded. Some commands (`setSSID`, `setHexDeviceName`, `wlanConnectApEx`) take text as hex instead.
- Setters answer `OK` or `Failed` (sometimes `unknown command`). Most getters answer with a JSON object. Older firmware may answer with plain text.
- In JSON answers, many numbers come as strings. Names, titles and SSIDs are often hex-encoded UTF-8.
- A command that a model does not implement still answers HTTP 200, so check the body, not only the status code.

# HTTP API

## Status and device

| Command | Status | Notes |
|---------|--------|-------|
| `getStatusEx` | Used | Device information as JSON: name, UUID, firmware and project, MAC, network (SSID, RSSI, IP), group role, and capability flags. |
| `getStatus` | Known | Older, shorter form of `getStatusEx`. |
| `getPlayerStatus` | Known | Playback as JSON: `status` (`play`, `pause`, `stop`, `load`), `mode` (source), `vol`, `mute`, `loop`, `curpos`/`totlen` (ms), `Title`/`Artist`/`Album` (hex), `plicurr`/`plicount`. |
| `getMetaInfo` | Known | Metadata of the current track as JSON, including album art URL. |
| `getDeviceInfo` | Name only | |
| `getFeatureCapbility` | Name only | Feature flags of the model. The spelling is the device's. |
| `getControlDeviceInfo` | Name only | Also available as a UPnP action. |
| `getDisplayInfo`, `get_ui_config`, `set_ui_config:` | Name only | Display settings on models with a screen. |
| `get_ui_wallpaper_list`, `set_ui_wallpaper_list:` | Name only | |
| `set_ui_roomfit_status:` | Name only | |
| `setDeviceName:<name>` | Known | |
| `setHexDeviceName:<hex>` | Name only | Hex form of `setDeviceName`. |
| `getDeviceNameChangeable`, `getRenameEnableStatus` | Name only | |
| `setLanguage:` | Name only | Prompt language. |
| `getLowPriorityPromptDisable`, `disableLowPriorityPrompt:` | Name only | Voice prompts. |
| `getDiskFreeSpace` | Name only | |
| `getAudioDspVersion` | Name only | |
| `getCurrentPowerMode` | Name only | |
| `getPowerModeTime`, `setPowerModeTime` | Name only | Standby delay. |
| `getShutdown`, `setShutdown:<seconds>` | Known | Sleep timer. `0` shuts down at once, `-1` cancels. |
| `timeSync:<YYYYMMDDHHMMSS>` | Known | Sets the clock (UTC). |
| `setTimezone:`, `setTimezoneEx:` | Name only | |
| `setWeatherLocation:`, `getWeatherInfo` | Name only | |
| `reboot` | Known | |
| `StartRebootTime:<n>` | Name only | Scheduled reboot. |
| `restoreToDefault` | Known | Factory reset. |
| `setInitialConfiguration:<n>` | Name only | First-setup state. |
| `getsyslog`, `getprivatesyslog` | Name only | Prepares logs for download. |
| `getDebugInfo` | Name only | |
| `health_monitor:start`, `health_monitor:count`, `health_monitor:value` | Name only | |
| `setTestTimes:` | Name only | |

## Playback

`setPlayerCmd:<sub-command>` controls playback:

| Sub-command | Status | Notes |
|-------------|--------|-------|
| `pause`, `resume`, `onepause` | Known | `onepause` toggles. |
| `stop`, `prev`, `next` | Known | |
| `seek:<seconds>` | Known | |
| `vol:<0..100>` | Known | Also `vol%2b%2b` and `vol--` for one step. |
| `mute:<0 or 1>` | Known | |
| `loopmode:<n>` | Known | `0` repeat all, `1` repeat one, `2` shuffle and repeat, `3` shuffle, `4` no repeat; some firmware uses `-1` for no repeat. |
| `switchmode:<source>` | Known | Input source, e.g. `wifi`, `line-in`, `line-in2`, `bluetooth`, `optical`, `co-axial`, `HDMI`, `phono`, `udisk` (depends on the model). |
| `play:<url>` | Known | Plays a stream or file URL. |
| `playlist:<url>:<index>` | Known | Plays an M3U/ASX playlist from track `index`. |
| `hex_playlist:<hex url>:<index>` | Known | Hex form of `playlist`. |
| `slave_channel:<n>` | Name only | Channel of a multiroom follower. |

| Command | Status | Notes |
|---------|--------|-------|
| `MCUKeyShortClick:<n>` | Used | Starts preset `n` (1-based). |
| `setKeyItem:` | Name only | Writes a preset. |
| `setMaxVolume:` | Name only | Volume limit. |
| `getVolumeList` | Name only | |
| `setVolumeControl:` | Name only | Fixed or variable output volume. |
| `getChannelBalance`, `setChannelBalance:` | Name only | |
| `setChannelMode:` | Name only | Stereo, left or right. |
| `getSoftMute`, `setSoftMute:` | Name only | |
| `getEndTrackEnable`, `setEndTrackEnable:` | Name only | |
| `getPlayModeVolumeEnable`, `setPlayModeVolumeEnable:` | Name only | Separate volume per source. |
| `getPlayModeVolumeValue`, `setPlayModeVolumeValue:` | Name only | |
| `getPlayModeGainConfig` | Name only | |
| `getVolumeAdjustUvmeterFlag`, `setVolumeAdjustUvmeterFlag:` | Name only | |
| `get_button_volume_step`, `set_button_volume_step:` | Name only | Volume step of the device buttons. |
| `get_remote_volume_step`, `set_remote_volume_step:` | Name only | Volume step of the remote. |
| `get_tv_remote_volume_step`, `set_tv_remote_volume_step` | Name only | |
| `get_cec_volume_step`, `set_cec_volume_step:` | Name only | |
| `setMusicExplicit:` | Name only | Explicit-content filter. |

## Inputs and outputs

| Command | Status | Notes |
|---------|--------|-------|
| `getInputModeSupportList` | Name only | Sources the model has. |
| `getInputStatus`, `getAudioInputStreamState`, `getTotalAudioInsertState` | Name only | |
| `getModeRename`, `setModeRename:` | Name only | Custom source names. |
| `getAudioInputCapbility`, `getAudioOutputCapbility` | Name only | |
| `getAudioInputEnable`, `setAudioInputEnable:` | Name only | |
| `getAudioInputPassThroughEnable`, `setAudioInputPassThroughEnable:` | Name only | |
| `getAudioInputPassThroughSrc`, `setAudioInputPassThroughSrc:` | Name only | |
| `get_pass_through_enable`, `set_pass_through_enable`, `get_pass_through_src`, `set_pass_through_src` | Name only | |
| `getAutoSenseEnable`, `setAutoSenseEnable:`, `getAutoSenseStatus` | Name only | Switch to an input when it gets a signal. |
| `setInputmodeAutoSense:` | Name only | |
| `getAuxAutoSenseEnable`, `setAuxAutoSenseEnable:<0 or 1>` | Name only | |
| `getSpdifAutoSenseEnable`, `setSpdifAutoSenseEnable:<0 or 1>` | Name only | |
| `getHDMIAutoSenseEnable`, `setHDMIAutoSenseEnable:<0 or 1>` | Name only | |
| `getHdmiArcState` | Name only | |
| `getCecPowerCtrl`, `setCecPowerCtrl:` | Name only | |
| `setNonHDMIModeSwitchSpkCtrl:` | Name only | |
| `getPhonoGain`, `setPhonoGain:`, `getSupportedPhonoGainList` | Name only | |
| `PHONO_MODE_SWITCH_SET:` | Name only | MM/MC phono input. |
| `getSpdifInNoiseRemove`, `setSpdifInNoiseRemove:` | Name only | |
| `getSpdifOutSwitchDelayMs`, `setSpdifOutSwitchDelayMs:` | Name only | |
| `getDigitalInputAudioTypeSupport` | Name only | |
| `getNewAudioOutputHardwareMode` | Known | Current output as JSON (`hardware`, `source`, `audiocast`). |
| `setAudioOutputHardwareMode:<n>` | Known | `1` optical, `2` line out, `3` coaxial; other values on some models. |
| `getActiveOutputMode:`, `getActiveSoundCardOutputMode` | Name only | |
| `setSoundCardOutputMode:`, `getSoundCardModeSupportList` | Name only | |
| `getDigitalAudioMultiChnlOutput`, `setDigitalAudioMultiChnlOutput:` | Name only | |
| `getOutputVoltage`, `setOutputVoltage:<n>`, `getAuxVoltageSupportList` | Name only | Line-out level. |
| `getAudioOutputVrms:` | Name only | |
| `getAuxOutMaxCap`, `setAuxOutMaxCap` | Name only | |
| `getDigitalFilterType`, `setDigitalFilterType:<n>`, `getDigitalFilterTypeSupportList` | Name only | DAC filter. |
| `getOutputDigitalFilterType:`, `setOutputDigitalFilterType:`, `getOutputDigitalFilterTypeSupportList` | Name only | |
| `getMQAReceiverCap`, `setMQAReceiverCap:` | Name only | |
| `getTriggeroutStatus`, `setTriggeroutStatus:` | Name only | 12 V trigger output. |
| `get_bt_latency`, `set_bt_latency:<ms>` | Name only | Bluetooth output delay. |
| `get_virtualx_enable`, `set_virtualx_enable:<0 or 1>` | Name only | Virtual surround. |
| `get_soundeffect:`, `set_soundeffect:dap:` | Name only | Sound effect processing. |
| `getSurroundNatInfo` | Name only | |
| `getSyncPlayDelay`, `setSyncPlayDelay` | Name only | Audio/video sync. |
| `getMainSubExtraDelay` | Name only | |

## Subwoofer

| Command | Status | Notes |
|---------|--------|-------|
| `getSubwoofer:`, `getSubwooferWithType:` | Name only | |
| `setSubLPF:` | Name only | Crossover of the local subwoofer output. |
| `getMRMSubLPF:`, `setMRMSubLPF:` | Name only | Crossover of a wireless subwoofer. |
| `multiroom:subwooferPair:`, `multiroom:subwooferForget:`, `multiroom:subwooferGetPairInfo` | Name only | Wireless subwoofer pairing. |

## Equalizer and room correction

| Command | Status | Notes |
|---------|--------|-------|
| `EQOn`, `EQOff` | Known | |
| `EQGetStat` | Known | Whether EQ is on, as JSON. |
| `EQGetList` | Known | Preset names as a JSON array. |
| `EQLoad:<name>` | Known | Loads a preset by name. |
| `EQSave:` | Name only | |
| `EQGetBand`, `EQSetBand:` | Name only | Graphic EQ bands. |
| `EQSet:Bass:<n>`, `EQSet:Treble:<n>` | Name only | |
| `EQGetChannels:`, `EQSetChannels:`, `EQSetChannelMode:` | Name only | |
| `EQGetDynamicBass` | Name only | |
| `EQGetHeadroom` | Name only | |
| `EQGetModeParam:`, `EQSetSoundMode:` | Name only | |
| `EQChangeFX:`, `EQChangeSourceFX:` | Name only | |
| `EQGetLV2Band:`, `EQSetLV2Band:` | Name only | Parametric EQ. |
| `EQGetLV2SourceBand:`, `EQGetLV2SourceBandEx:`, `EQSetLV2SourceBand:` | Name only | Parametric EQ per source. |
| `EQSourceOff:`, `EQSourceSave:` | Name only | |
| `EQv2GetList:`, `EQv2GetNewList:`, `EQv2Load:`, `EQv2SourceLoad:`, `EQv2Rename:`, `EQv2Delete:` | Name only | Second-generation EQ presets. |
| `getEQList:` | Name only | |
| `EQGetRCSubCal`, `EQSetRCSubCal:`, `getRCSubCal:`, `setRCSubCal:` | Name only | Subwoofer room calibration. |
| `EQMoveRCModes:` | Name only | |
| `getRCConfig:` | Name only | Room correction configuration. |
| `getRoomCorrection`, `setRoomCorrection:` | Name only | |
| `RoomCorrSet:`, `RoomCorrSetLR:`, `RoomCorrSetMode:` | Name only | |

## Multiroom

| Command | Status | Notes |
|---------|--------|-------|
| `multiroom:getSlaveList` | Known | Followers of this leader as JSON. |
| `multiroom:SlaveKickout:<ip>` | Known | Removes a follower. |
| `multiroom:SlaveVolume:<ip>:<vol>` | Known | |
| `multiroom:SlaveMute:<ip>:<0 or 1>` | Known | |
| `multiroom:SlaveChannel:<ip>:<n>` | Name only | |
| `multiroom:SlaveDeviceName:<ip>:<name>` | Name only | |
| `setSlaveVolume:`, `setSlaveDeviceName:` | Name only | |
| `multiroom:LeaveGroup` | Known | Run on a follower. |
| `multiroom:Ungroup` | Known | Run on the leader. |
| `ConnectMasterAp:JoinGroupMaster:eth<leader ip>:wifi0.0.0.0` | Known | Run on the player that joins a group. |
| `multiroom:getnamegrouplist`, `multiroom:savenamegrouplist:`, `multiroom:setcurrentnamegroup:` | Name only | Named groups. |
| `multiroom:NameGroupPingTest:`, `multiroom:GetNameGroupPingTestResult`, `multiroom:GetNameGroupPingSuggestion` | Name only | Link-quality test before grouping. |
| `multiroom:ConfigGet:leadtime`, `multiroom:ConfigSet:leadtime:` | Name only | Group buffering. |
| `multiroom:ConfigGet:realtime_cache_limit`, `multiroom:ConfigSet:realtime_cache_limit:` | Name only | |
| `multiroom:get_source_cache_time`, `multiroom:set_source_cache_time:` | Name only | |

## Network

| Command | Status | Notes |
|---------|--------|-------|
| `wlanGetApListEx`, `wlanGetNewApListEx`, `wlanGetApFullList` | Known | Wi-Fi scan as JSON (SSIDs hex). |
| `wlanConnectApEx:`, `wlanConnectApExAES:` | Name only | Joins a network. |
| `connectAp:` | Name only | |
| `setNetwork:`, `setNetworkExAES:` | Name only | |
| `CancelChangeNetwork:` | Name only | |
| `getNetwork` | Name only | |
| `setSSID:<hex>` | Known | Name of the player's own setup access point. |
| `setHideSSID:` | Name only | |
| `getStaticIpInfo`, `setWlanStaticIp`, `setEthStaticIp` | Name only | |
| `getNetworkPreferDNS`, `setNetworkPreferDNS:` | Name only | |
| `getSmartDNSEnable`, `setSmartDNSEnable:` | Name only | |
| `getSmartDNSSpeedCheckEnable`, `setSmartDNSSpeedCheckEnable:` | Name only | |
| `getIPV6Enable`, `setIPV6Enable:` | Name only | |
| `getWlanBandConfig`, `setWlanBandConfig:`, `setWlanUserBandConfig:` | Name only | 2.4/5 GHz selection. |
| `getWlanRoamConfig`, `setWlanRoamConfig:` | Name only | |
| `setWlanConnectDisable:` | Name only | |
| `wpsclientmode` | Name only | WPS. |
| `netPerformanceTestCapability:`, `netPerformanceTestStart:`, `netPerformanceTestSave:`, `netPerformanceResult:` | Name only | Throughput test. |

## Firmware update

| Command | Status | Notes |
|---------|--------|-------|
| `getMvRemoteUpdateStartCheck` | Name only | Checks for an update. |
| `getMvRemoteUpdateStart` | Name only | Starts it. |
| `getMvRemoteUpdateDeviceOtaInfo` | Name only | |
| `getMVRemoteCheckResult` | Name only | |
| `getMvRomDownloadStatus`, `getMvRomDownloadV2Status` | Name only | Download progress. |
| `getMvRomBurnPrecent` | Name only | Flash progress. The spelling is the device's. |
| `NotifyUpgradeType:firmware` | Name only | |
| `setMVRemoteAutoEnable:`, `getMVRemoteAutoOTAEnable`, `setMVRemoteAutoOTAEnable:<0 or 1>` | Name only | Automatic updates. |
| `getMvRemoteSilenceUpdateTime`, `setMvRemoteSilenceUpdateTime:<HH:MM_HH:MM>` | Name only | Update window. |
| `getMvKillProcess` | Name only | |

## Bluetooth

| Command | Status | Notes |
|---------|--------|-------|
| `getbtstatus`, `getbtpairstatus` | Name only | |
| `getbthistory`, `delbthistory:<mac>` | Name only | Paired devices. |
| `startbtdiscovery:<seconds>`, `stopbtdiscovery`, `getbtdiscoveryresult`, `clearbtdiscoveryresult` | Name only | Scan for devices. |
| `connectbta2dpsynk:<mac>`, `disconnectbta2dpsynk:<mac>` | Name only | Output to a Bluetooth speaker or headphones. |
| `connectbta2dpsource:<mac>` | Name only | Input from a phone. |
| `btdisconnectall` | Name only | |
| `startbtserver:<n>`, `stopbtserver:<n>` | Name only | |
| `startgetbtPairDevStat`, `getbtPairDevStat` | Name only | |
| `btavkenterpair` | Name only | Enters pairing mode. |
| `btrecovery` | Name only | |
| `startblescan:<seconds>`, `getblediscoveryresult`, `blehidpair:`, `getblehidstatus` | Name only | Bluetooth LE remotes. |
| `setBleActiveStatus:<0 or 1>` | Name only | |

## Lights and buttons

| Command | Status | Notes |
|---------|--------|-------|
| `getLightOperationBrightConfig` | Known | Status light settings as JSON (`auto_sense`, `light_operation_brightness`, `light_operation_brightness_off`). |
| `setLightOperationBrightConfig:<json>` | Known | Same JSON as the getter. |
| `LED_SWITCH_GET`, `LED_SWITCH_STATUS_GET`, `LED_SWITCH_SET:<0 or 1>` | Name only | Status light on or off. |
| `VOL_LED_SWITCH_GET:`, `VOL_LED_SWITCH_SET:` | Name only | Volume ring light. |
| `Button_Enable_SET:` | Name only | Locks the device buttons. |

## Routines

Routines are stored and run on the player.

| Command | Status | Notes |
|---------|--------|-------|
| `getRoutineCapability` | Name only | |
| `getAllRoutines` | Name only | List of routines. |
| `createRoutine:<payload>` | Name only | |
| `updateRoutine:<payload>` | Name only | |

## Casting to other speakers

| Command | Status | Notes |
|---------|--------|-------|
| `audio_cast:scan_speaker`, `audio_cast:get_speaker_list` | Name only | Finds speakers to cast to. |
| `audio_cast:speaker_enable:<id>`, `audio_cast:speaker_disable:<id>` | Name only | |
| `audio_cast:speaker_set_volume:<id>:<vol>` | Name only | |
| `audio_cast:speaker_set_password:` | Name only | |
| `audio_cast:speaker_stereo_group_enable:`, `audio_cast:speaker_stereo_group_disable:` | Name only | |
| `audio_cast:speaker_get_transcode_profile`, `audio_cast:speaker_set_transcode_profile:` | Name only | |
| `audio_cast:speaker_get_transcode_buffer_time`, `audio_cast:speaker_set_transcode_buffer_time:` | Name only | |

## Streaming services and voice assistants

| Command | Status | Notes |
|---------|--------|-------|
| `getStreamServiceConfig:`, `setStreamServiceConfig:` | Name only | |
| `Cast:GetRegisterStatus`, `Cast:Register`, `Cast:Deregister` | Name only | Chromecast built-in. |
| `Cast:EnableCast`, `Cast:Disable` | Name only | |
| `Cast:EnableUsageReport`, `Cast:DisableUsageReport` | Name only | |
| `Squeezelite:discover`, `Squeezelite:connectServer:`, `Squeezelite:getState`, `Squeezelite:autoConnectEnable:` | Name only | Squeezebox / Lyrion client. |
| `mediaserver:scan:`, `mediaserver:rebuild:`, `mediaserver:udiskumount` | Name only | Library of an attached USB drive. |
| `getAvsMusicHDEnable`, `setAvsMusicHDEnable:` | Name only | |
| `EnableAmazonHD:`, `EnableAmazonAtmos:` | Name only | |
| `getAlexaCountry`, `setAlexaCountry:`, `alexaSetLanguage:` | Name only | |
| `getAvsDevInfo`, `getAsrStatus` | Name only | |
| `setAmazonAccessToken:` | Name only | |
| `getUserLogin`, `getUserLogout` | Name only | |

# UPnP

Services listed in `/description.xml`:

| Service | Control URL | Use |
|---------|-------------|-----|
| `urn:schemas-upnp-org:service:AVTransport:1` | `/upnp/control/rendertransport1` | Standard media renderer transport. |
| `urn:schemas-upnp-org:service:RenderingControl:1` | `/upnp/control/rendercontrol1` | Standard volume, mute and channel. |
| `urn:schemas-upnp-org:service:ConnectionManager:1` | `/upnp/control/renderconnmgr1` | Standard. |
| `urn:schemas-wiimu-com:service:PlayQueue:1` | `/upnp/control/PlayQueue1` | Queues, presets and alarms. |
| `urn:schemas-wiimu-com:service:LightManager:1` | `/upnp/control/LightManager1` | Lights. Actions not confirmed. |
| `urn:schemas-tencent-com:service:QPlay:1` | `/upnp/control/QPlay1` | Present on some builds. |

Each service's SCPD (action list) is at the `SCPDURL` given in `/description.xml`, for example `/upnp/PlayQueueSCPD.xml`.

## AVTransport

| Action | Status | Notes |
|--------|--------|-------|
| `Play`, `Pause` | Used | |
| `GetTransportInfo` | Used | `PLAYING`, `PAUSED_PLAYBACK`, `STOPPED`, `TRANSITIONING`, `NO_MEDIA_PRESENT`. |
| `Stop`, `Next`, `Previous`, `Seek` | Known | Standard. |
| `SetAVTransportURI` | Known | Standard. Takes a URL and DIDL-Lite metadata. |
| `GetMediaInfo`, `GetPositionInfo` | Known | Standard. |
| `GetInfoEx` | Name only | Vendor extension with transport, position, volume and metadata in one answer. |

Track metadata uses DIDL-Lite with the vendor namespace `www.linkplay.com/song/` (`song:` fields such as `song:quality`, `song:rate_hz`, `song:format_s`, `song:bitrate`).

## RenderingControl

| Action | Status | Notes |
|--------|--------|-------|
| `SetVolume`, `GetVolume` | Used | |
| `SetMute`, `GetMute` | Known | Standard. |
| `SetChannel` | Name only | Vendor extension. |

## PlayQueue

| Action | Status | Notes |
|--------|--------|-------|
| `GetKeyMapping` | Used | Preset list (`KeyList` XML, with `MaxNumber`). |
| `SetKeyMapping` | Name only | Writes the preset list. |
| `SetSpotifyPreset` | Name only | |
| `CreateQueue` | Used | `QueueContext`: a `PlayList` document, see below. Replaces the current queue. |
| `ReplaceQueue`, `DeleteQueue`, `BackUpQueue` | Name only | |
| `BrowseQueue`, `BrowseQueueEx`, `BrowseCurrentQueueEx`, `GetQueueIndex` | Name only | |
| `AppendTracksInQueue`, `AppendTracksInQueueEx`, `RemoveTracksInQueue` | Name only | |
| `PlayQueueWithIndex` | Used | `QueueName` (the queue's `ListName`) and `Index` (1-based). Starts the queue at that track. |
| `SetQueueLoopMode`, `SetQueuePolicy` | Name only | |
| `GetAlarmQueue`, `SetAlarmQueue`, `DeleteAlarmQueue` | Name only | Alarms and their content. |
| `SetMediaServerInfo` | Name only | |
| `GetControlDeviceInfo` | Name only | |
| `UserLogin`, `UserLogout`, `GetUserInfo` | Name only | Streaming-service account on the player (`AccountSource`, `Code`, `CodeVerifier`, …). |
| `GetSyncPlayExtraDelay`, `SetSyncPlayExtraDelay` | Name only | |

## PlayList documents

`CreateQueue` takes a `PlayList` document, XML-escaped as the `QueueContext` argument. Values inside it are XML-escaped as well.

```xml
<?xml version="1.0" ?><PlayList>
  <ListName>name</ListName>
  <ListInfo>
    <SourceName>service</SourceName>
    <SearchUrl>url the player loads the tracks from, or empty</SearchUrl>
    <TrackNumber>number of Track elements</TrackNumber>
    <PicUrl>cover image</PicUrl>
    <StreamType>playlist | album | artist | song | station | radio | podcast | folder</StreamType>
    <StreamId>service's id of the list</StreamId>
    <ShowName>name</ShowName>
    <Quality>182</Quality>
  </ListInfo>
  <Tracks>
    <Track1><Source>service</Source><Id>track id</Id><URL>stream url</URL><Metadata>DIDL-Lite</Metadata></Track1>
  </Tracks>
</PlayList>
```

With a `SearchUrl` the document has no `Tracks`, and the player loads the list itself, the same way it plays a stored preset. A list given as `Tracks` without a `SearchUrl` adds `<Group_name>WiimuCustomList</Group_name>` to `ListInfo`.

### YouTube Music

The queue is the player's own PlayQueue. A YouTube Music queue holds no tracks: its `SearchUrl` is a YouTube Music list endpoint that returns the tracks of one playlist, album or artist, 50 per page. The player calls it, and fetches the audio, with the YouTube Music account it is signed in to. The bar needs no YouTube access.

| Resource | `SearchUrl` (list endpoint the player calls) | `StreamType` |
|----------|----------------------------------------------|--------------|
| `playlists/<id>` (`playlists/LM` is liked music) | `https://youtubemediaconnect.googleapis.com/v1/playlists/<id>:loadItems?pageSize=50` | `playlist` |
| `albums/<id>` | `…/v1/albums/<id>:loadItems?pageSize=50` | `album` |
| `artists/<id>` (top tracks) | `…/v1/artists/<id>:loadTopTracks?pageSize=50` | `artist` |

`SourceName` is `YouTubeMusic` and `StreamId` is the resource. `wiim_client_play_youtube_music()` builds this queue and starts it at track 1.
