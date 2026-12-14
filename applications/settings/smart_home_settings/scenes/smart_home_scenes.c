#include "smart_home_scenes.h"

extern const Scene smart_home_scene_main;

extern const Scene smart_home_scene_matter;
extern const Scene smart_home_scene_pairing;

extern const Scene smart_home_scene_matter_commission_start;
extern const Scene smart_home_scene_matter_commission_done;
extern const Scene smart_home_scene_matter_commission_fail;

extern const Scene smart_home_scene_home_assistant;
extern const Scene smart_home_scene_home_assistant_guide;
extern const Scene smart_home_scene_home_assistant_tokens;
extern const Scene smart_home_scene_home_assistant_revoke;

extern const Scene smart_home_scene_wrecked;

extern const Scene smart_home_scene_lan;
extern const Scene smart_home_scene_lan_scan;
extern const Scene smart_home_scene_lan_connect;

extern const Scene smart_home_scene_room;
extern const Scene smart_home_scene_room_devices;
extern const Scene smart_home_scene_room_groups;
extern const Scene smart_home_scene_room_items;
extern const Scene smart_home_scene_room_device;
extern const Scene smart_home_scene_room_remove;

const Scene* const smart_home_scenes[SceneIdsCount] = {
    [SceneIdMain] = &smart_home_scene_main,

    [SceneIdMatter] = &smart_home_scene_matter,
    [SceneIdMatterPairing] = &smart_home_scene_pairing,

    [SceneIdMatterCommissionStart] = &smart_home_scene_matter_commission_start,
    [SceneIdMatterCommissionDone] = &smart_home_scene_matter_commission_done,
    [SceneIdMatterCommissionFail] = &smart_home_scene_matter_commission_fail,

    [SceneIdHomeAssistant] = &smart_home_scene_home_assistant,
    [SceneIdHomeAssistantGuide] = &smart_home_scene_home_assistant_guide,
    [SceneIdHomeAssistantTokens] = &smart_home_scene_home_assistant_tokens,
    [SceneIdHomeAssistantRevoke] = &smart_home_scene_home_assistant_revoke,

    [SceneIdWrecked] = &smart_home_scene_wrecked,

    [SceneIdLan] = &smart_home_scene_lan,
    [SceneIdLanScan] = &smart_home_scene_lan_scan,
    [SceneIdLanConnect] = &smart_home_scene_lan_connect,

    [SceneIdRoom] = &smart_home_scene_room,
    [SceneIdRoomDevices] = &smart_home_scene_room_devices,
    [SceneIdRoomGroups] = &smart_home_scene_room_groups,
    [SceneIdRoomItems] = &smart_home_scene_room_items,
    [SceneIdRoomDevice] = &smart_home_scene_room_device,
    [SceneIdRoomRemove] = &smart_home_scene_room_remove,
};
