#pragma once

#include <gui/scene_manager.h>

typedef enum {
    SceneIdMain,

    SceneIdMatter,
    SceneIdMatterPairing,

    SceneIdMatterCommissionStart,
    SceneIdMatterCommissionDone,
    SceneIdMatterCommissionFail,

    SceneIdHomeAssistant,
    SceneIdHomeAssistantGuide,
    SceneIdHomeAssistantTokens,
    SceneIdHomeAssistantRevoke,

    SceneIdWrecked,

    SceneIdLan,
    SceneIdLanScan,
    SceneIdLanConnect,

    SceneIdRoom,
    SceneIdRoomDevices,
    SceneIdRoomGroups,
    SceneIdRoomItems,
    SceneIdRoomDevice,
    SceneIdRoomRemove,

    SceneIdsCount,
} SceneId;

extern const Scene* const smart_home_scenes[SceneIdsCount];
