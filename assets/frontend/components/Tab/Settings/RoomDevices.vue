<template>
  <SectionCard
    data-id="settings-section-room-devices"
    title="Room devices"
    subtitle="What each symbol on the room screen controls"
    :ui="{ titleWrapper: 'gap-2' }"
  >
    <template #leading-actions>
      <SectionBackButton
        data-id="settings-section-room-devices-back-button"
        @click="emit('back')"
      />
    </template>

    <template #actions>
      <span
        v-if="roomStore.isSaving"
        class="flex items-center gap-2 text-sm text-muted"
      >
        <UIcon
          name="i-bi-loader"
          class="size-4 animate-spin"
        />
        Saving
      </span>
    </template>

    <template #raw-body>
      <div class="flex flex-col gap-8">
        <p
          v-if="filledNames"
          class="rounded-xl bg-accented/25 p-4 text-sm text-muted dark:bg-elevated/75"
        >
          Devices that had only a number are now named from the Lutron processor and the Hue bridge.
        </p>

        <div
          v-for="group in groups"
          :key="group.title"
          class="flex flex-col gap-3"
        >
          <h3 class="px-1 text-sm text-muted">
            {{ group.title }}
          </h3>

          <div
            v-for="icon in group.icons"
            :key="icon.id"
            :data-id="`room-symbol-${icon.id}`"
            class="rounded-group flex flex-col gap-1 [&>*:first-child]:rounded-b-sm! [&>*:last-child]:rounded-t-sm! [&>*:only-child]:rounded-xl!"
          >
            <div class="flex items-center gap-4 bg-accented/25 p-4 dark:bg-elevated/75">
              <TabSettingsRoomSymbol :icon="icon.id" />
              <div class="flex min-w-0 grow flex-col gap-1">
                <span class="truncate">{{ icon.label }}</span>
                <span class="text-sm text-muted">{{ countText(icon.id) }}</span>
              </div>
              <UButton
                :label="icon.is_shade ? 'Add a shade' : 'Add a light'"
                icon="i-bi-plus"
                variant="soft"
                color="neutral"
                class="shrink-0 rounded-full bg-accented/50"
                :disabled="roomStore.isSaving"
                @click="openPicker(icon)"
              />
            </div>

            <div
              v-for="(device, index) in roomStore.symbols[icon.id] || []"
              :key="`${device.system}-${device.key}`"
              class="flex items-center gap-4 bg-accented/25 py-3 pr-4 pl-17 dark:bg-elevated/75"
            >
              <div class="flex min-w-0 grow flex-col gap-0.5">
                <span class="truncate">{{ roomDeviceName(device) }}</span>
                <span class="truncate text-sm text-muted">{{ deviceDetail(device) }}</span>
              </div>
              <UBadge
                :label="device.system === 'lutron' ? 'Lutron' : 'Hue'"
                variant="subtle"
                color="neutral"
                class="shrink-0"
              />
              <UButton
                icon="i-bi-trash-fill"
                :aria-label="`Remove ${roomDeviceName(device)}`"
                variant="ghost"
                color="neutral"
                square
                class="shrink-0 rounded-full text-muted"
                :disabled="roomStore.isSaving"
                @click="roomStore.removeDevice(icon.id, index)"
              />
            </div>
          </div>
        </div>

        <div class="flex flex-col gap-3">
          <h3 class="px-1 text-sm text-muted">
            Room screen
          </h3>
          <div class="rounded-group flex flex-col gap-1 [&>*:first-child]:rounded-b-sm! [&>*:last-child]:rounded-t-sm!">
            <div class="flex flex-col gap-3 bg-accented/25 p-4 sm:flex-row sm:items-center dark:bg-elevated/75">
              <div class="flex grow flex-col gap-1">
                <span>White light steps</span>
                <span class="text-sm text-muted">The whites the knob steps through, warm to cool</span>
              </div>
              <div class="flex flex-wrap items-center gap-1.5">
                <span
                  v-for="(kelvin, index) in roomStore.kelvins"
                  :key="kelvin"
                  class="flex items-center gap-1 rounded-full py-1 pr-1 pl-3 text-sm font-medium text-neutral-900"
                  :style="{ background: kelvinColor(kelvin) }"
                >
                  {{ kelvin }} K
                  <UButton
                    icon="i-bi-cross"
                    :aria-label="`Remove ${kelvin} K`"
                    variant="link"
                    size="xs"
                    square
                    class="rounded-full p-0.5 text-neutral-900/70 hover:text-neutral-900"
                    :disabled="roomStore.kelvins.length <= 1 || roomStore.isSaving"
                    @click="removeKelvin(index)"
                  />
                </span>
                <UInput
                  v-if="roomStore.kelvins.length < ROOM_KELVINS_MAX"
                  v-model="newKelvin"
                  type="number"
                  :min="ROOM_KELVIN_MIN"
                  :max="ROOM_KELVIN_MAX"
                  step="100"
                  placeholder="Add K"
                  variant="soft"
                  class="w-24"
                  @keydown.enter="addKelvin"
                  @blur="addKelvin"
                />
              </div>
            </div>

            <div class="flex flex-col gap-3 bg-accented/25 p-4 sm:flex-row sm:items-center dark:bg-elevated/75">
              <div class="flex grow flex-col gap-1">
                <span>Leave the room screen</span>
                <span class="text-sm text-muted">Seconds without a turn or a press</span>
              </div>
              <UInput
                v-model="idleText"
                type="number"
                :min="ROOM_IDLE_MIN"
                :max="ROOM_IDLE_MAX"
                step="5"
                variant="soft"
                class="w-28"
                @keydown.enter="saveIdle"
                @blur="saveIdle"
              />
            </div>

            <div class="flex flex-col gap-3 bg-accented/25 p-4 sm:flex-row sm:items-center dark:bg-elevated/75">
              <div class="flex grow flex-col gap-1">
                <span>Front display</span>
                <span class="text-sm text-muted">When it fades while the room screen is open</span>
              </div>
              <USelect
                v-model="roomStore.frontOff"
                :items="roomStore.frontOffChoices.map(choice => ({ label: choice.label, value: choice.id }))"
                variant="soft"
                class="min-w-64"
                @update:model-value="roomStore.save()"
              />
            </div>
          </div>
          <p class="px-1 text-sm text-muted">
            Changes are saved on the bar at once. The room screen uses them the next time it opens.
          </p>
        </div>
      </div>
    </template>
  </SectionCard>

  <ModalGeneric
    v-model:open="isPickerOpen"
    data-id="modal-room-device-picker"
    :title="pickerIcon ? `Add to ${pickerIcon.label}` : ''"
    wide
    show-close-button
    no-actions
    sticky-actions
    content-class="max-h-[85vh]"
  >
    <template #icon>
      <TabSettingsRoomSymbol
        v-if="pickerIcon"
        :icon="pickerIcon.id"
        class="mr-1 h-8 w-7"
      />
    </template>
    <template #body>
      <div class="flex flex-col gap-4">
        <div class="flex gap-2">
          <UInput
            v-model="search"
            icon="i-bi-search"
            placeholder="Search by name or room"
            variant="soft"
            size="lg"
            class="grow"
            autofocus
          />
          <UButton
            icon="i-bi-refresh"
            aria-label="Ask Lutron and Hue again"
            variant="soft"
            color="neutral"
            size="lg"
            square
            :loading="roomStore.catalog.is_loading"
            @click="roomStore.fetchCatalog(true)"
          />
        </div>

        <p
          v-for="error in catalogErrors"
          :key="error"
          class="text-sm text-muted"
        >
          {{ error }}
        </p>

        <p
          v-if="roomStore.catalog.is_loading && !pickerGroups.length"
          class="flex items-center gap-2 py-6 text-muted"
        >
          <UIcon
            name="i-bi-loader"
            class="size-5 animate-spin"
          />
          Asking the Lutron processor and the Hue bridge…
        </p>
        <p
          v-else-if="!pickerGroups.length"
          class="py-6 text-muted"
        >
          {{ search ? 'Nothing matches.' : 'Nothing to add.' }}
        </p>

        <div
          v-for="group in pickerGroups"
          :key="group.key"
          class="flex flex-col gap-1"
        >
          <h4 class="px-1 pt-2 text-xs tracking-wide text-muted uppercase">
            {{ group.title }}
          </h4>
          <UButton
            v-for="item in group.items"
            :key="item.key"
            variant="ghost"
            color="neutral"
            class="w-full gap-3 rounded-xl p-3 text-left text-base font-normal"
            :disabled="item.isHere || roomStore.isSaving"
            @click="pick(group.system, item.device)"
          >
            <span class="flex min-w-0 grow flex-col gap-0.5">
              <span class="truncate">{{ item.device.name }}</span>
              <span class="truncate text-sm text-muted">{{ roomKindLabel(item.device) }}</span>
            </span>
            <span
              v-if="item.where"
              class="shrink-0 text-sm text-muted"
            >{{ item.where }}</span>
          </UButton>
        </div>

        <p
          v-if="roomStore.catalog.is_loading && pickerGroups.length"
          class="flex items-center gap-2 text-sm text-muted"
        >
          <UIcon
            name="i-bi-loader"
            class="size-4 animate-spin"
          />
          Still reading…
        </p>
      </div>
    </template>
  </ModalGeneric>
</template>

<script setup lang="ts">
import {
  ROOM_HUE_MAX,
  ROOM_IDLE_MAX,
  ROOM_IDLE_MIN,
  ROOM_KELVIN_MAX,
  ROOM_KELVIN_MIN,
  ROOM_KELVINS_MAX,
  ROOM_LUTRON_MAX,
  roomDeviceKey,
  roomDeviceName,
  roomKindLabel
} from '../../../stores/roomStore';
import type { RoomCatalogDevice, RoomDevice, RoomIconInfo, RoomSystem } from '../../../stores/roomStore';

const emit = defineEmits<{
  back: [];
}>();

const roomStore = useRoomStore();
const configStore = useConfigStore();

const isPickerOpen = ref(false);
const pickerIcon = ref<RoomIconInfo | null>(null);
const search = ref('');
const newKelvin = ref<string | number>('');
const idleText = ref<string | number>('');
const filledNames = computed(() => roomStore.filledCount > 0);

const groups = computed(() => [
  { title: 'Shades', icons: roomStore.editableIcons.filter(icon => icon.is_shade) },
  { title: 'Lights', icons: roomStore.editableIcons.filter(icon => !icon.is_shade) }
]);

const catalogErrors = computed(() => (['lutron', 'hue'] as RoomSystem[])
  .map(system => roomStore.catalog[system].error ? `${system === 'lutron' ? 'Lutron' : 'Hue'}: ${roomStore.catalog[system].error}` : '')
  .filter(Boolean));

const pickerGroups = computed(() => {
  const icon = pickerIcon.value;
  if (!icon) {
    return [];
  }
  const query = search.value.trim().toLowerCase();
  const result: {
    key: string;
    title: string;
    system: RoomSystem;
    items: { key: string; device: RoomCatalogDevice; isHere: boolean; where: string }[];
  }[] = [];

  for (const system of ['lutron', 'hue'] as RoomSystem[]) {
    const byPlace = new Map<string, RoomCatalogDevice[]>();
    for (const device of roomStore.catalog[system].devices) {
      if (!(icon.is_shade ? device.is_shade : device.is_light)) {
        continue;
      }
      if (query && !`${device.name} ${device.place} ${device.kind}`.toLowerCase().includes(query)) {
        continue;
      }
      const list = byPlace.get(device.place) || [];
      list.push(device);
      byPlace.set(device.place, list);
    }
    const places = [...byPlace.keys()].sort((a, b) => a.localeCompare(b));
    for (const place of places) {
      result.push({
        key: `${system}-${place}`,
        title: `${place || 'No room'} · ${system === 'lutron' ? 'Lutron' : 'Hue'}`,
        system,
        items: byPlace.get(place)!.map(device => {
          const key = roomDeviceKey(system, device);
          const at = roomStore.symbolOf(system, key);
          return {
            key: String(key),
            device,
            isHere: at?.id === icon.id,
            where: !at ? '' : at.id === icon.id ? 'Added' : `On ${at.label} · move here`
          };
        })
      });
    }
  }
  return result;
});

function countText (iconId: string) {
  const count = roomStore.symbols[iconId]?.length || 0;
  return count === 0 ? 'Not on the screen' : `${count} ${count === 1 ? 'device' : 'devices'}`;
}

function deviceDetail (device: RoomDevice) {
  return [device.place, roomKindLabel(roomStore.findInCatalog(device))].filter(Boolean).join(' · ') || ' ';
}

function notify (title: string, description: string) {
  toast.add({
    id: 'room-devices-notice',
    title,
    description,
    icon: 'i-bi-alert',
    color: 'warning',
    duration: Number(configStore.get('notificationDuration'))
  });
}

function openPicker (icon: RoomIconInfo) {
  pickerIcon.value = icon;
  search.value = '';
  isPickerOpen.value = true;
  if (!roomStore.isCatalogStarted) {
    roomStore.fetchCatalog(false);
  }
}

async function pick (system: RoomSystem, device: RoomCatalogDevice) {
  const icon = pickerIcon.value;
  if (!icon) {
    return;
  }
  const count = (roomStore.symbols[icon.id] || []).filter(item => item.system === system).length;
  const max = system === 'lutron' ? ROOM_LUTRON_MAX : ROOM_HUE_MAX;
  if (count >= max) {
    notify('This symbol is full', `A symbol holds up to ${max} ${system === 'lutron' ? 'Lutron zones' : 'Hue lights or rooms'}.`);
    return;
  }
  await roomStore.addDevice(icon.id, system, device);
}

function kelvinColor (kelvin: number) {
  const stops: [number, number[]][] = [
    [1400, [255, 96, 0]], [2200, [255, 147, 44]], [2700, [255, 169, 87]], [3500, [255, 200, 145]],
    [4000, [240, 225, 210]], [5000, [190, 210, 255]], [6500, [130, 175, 255]], [10000, [96, 150, 255]]
  ];
  let upper = 1;
  while (upper < stops.length - 1 && stops[upper]![0] < kelvin) {
    upper++;
  }
  const [k0, from] = stops[upper - 1]!;
  const [k1, to] = stops[upper]!;
  const at = Math.max(0, Math.min(1, (kelvin - k0) / (k1 - k0)));
  return `rgb(${from.map((value, i) => Math.round(value + ((to[i]! - value) * at))).join(',')})`;
}

async function addKelvin () {
  const kelvin = Math.round(Number(newKelvin.value));
  newKelvin.value = '';
  if (!kelvin) {
    return;
  }
  if (kelvin < ROOM_KELVIN_MIN || kelvin > ROOM_KELVIN_MAX) {
    notify('Out of range', `White light steps go from ${ROOM_KELVIN_MIN} K to ${ROOM_KELVIN_MAX} K.`);
    return;
  }
  if (roomStore.kelvins.includes(kelvin)) {
    return;
  }
  roomStore.kelvins = [...roomStore.kelvins, kelvin].sort((a, b) => a - b);
  await roomStore.save();
}

async function removeKelvin (index: number) {
  roomStore.kelvins = roomStore.kelvins.filter((_, i) => i !== index);
  await roomStore.save();
}

async function saveIdle () {
  const seconds = Math.round(Number(idleText.value));
  const clamped = Math.max(ROOM_IDLE_MIN, Math.min(ROOM_IDLE_MAX, seconds || roomStore.idleSeconds));
  idleText.value = clamped;
  if (clamped === roomStore.idleSeconds) {
    return;
  }
  roomStore.idleSeconds = clamped;
  await roomStore.save();
}

watch(() => roomStore.idleSeconds, seconds => {
  idleText.value = seconds;
}, { immediate: true });

async function init () {
  await roomStore.fetchRoom();
  await roomStore.fetchCatalog(false);
}

onMounted(async () => {
  window.scrollTo({ top: 0 });
  window.addEventListener('device-reconnected', init);
  await init();
});

onBeforeUnmount(() => {
  window.removeEventListener('device-reconnected', init);
  roomStore.stopCatalogPolling();
});
</script>
