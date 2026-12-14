<template>
  <TabSettingsHomeAssistant
    v-if="showHomeAssistant"
    @back="showHomeAssistant = false"
  />
  <TabSettingsRoomDevices
    v-else-if="showRoomDevices"
    @back="showRoomDevices = false"
  />
  <template v-else>
    <TabSettingsCardSliders />
    <TabSettingsCardTimezone />
    <TabSettingsCardSmartHome
      @open-home-assistant="showHomeAssistant = true"
      @open-room-devices="showRoomDevices = true"
    />
    <TabSettingsCardAbout />
    <TabSettingsCardDebug />
  </template>
</template>

<script setup lang="ts">
const showHomeAssistant = ref(false);
const showRoomDevices = ref(false);
</script>
