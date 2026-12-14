import { defineStore } from 'pinia';

// The room screen's devices (Sidecar firmware): what each symbol controls,
// kept in room.json on the bar, and what the Lutron processor and Hue bridge
// offer to add. See applications/services/web_server/http_api/api_room.c.

export type RoomSystem = 'lutron' | 'hue';

export interface RoomTargetConfig {
  icon: string;
  lutron?: number[];
  hue?: string[];
  names?: Record<string, string>;
  places?: Record<string, string>;
}

export interface RoomConfig {
  targets: RoomTargetConfig[];
  kelvins: number[];
  idle_seconds: number;
  front_off: string;
}

export interface RoomIconInfo {
  id: string;
  label: string;
  is_shade: boolean;
  is_editable: boolean;
}

export interface RoomChoice {
  id: string;
  label: string;
}

interface RoomResponse {
  config: RoomConfig;
  icons: RoomIconInfo[];
  front_off: RoomChoice[];
}

export interface RoomCatalogDevice {
  zone?: number;
  id?: string;
  name: string;
  place: string;
  kind: string;
  is_shade: boolean;
  is_light: boolean;
}

interface RoomCatalogPart {
  error: string | null;
  devices: RoomCatalogDevice[];
}

export interface RoomCatalog {
  is_loading: boolean;
  lutron: RoomCatalogPart;
  hue: RoomCatalogPart;
}

export interface RoomDevice {
  system: RoomSystem;
  key: number | string;
  name: string;
  place: string;
}

// What room.json holds for one symbol (see lib/room/room_config.h).
export const ROOM_LUTRON_MAX = 16;
export const ROOM_HUE_MAX = 8;
export const ROOM_KELVINS_MAX = 8;
export const ROOM_KELVIN_MIN = 1400;
export const ROOM_KELVIN_MAX = 10000;
export const ROOM_IDLE_MIN = 5;
export const ROOM_IDLE_MAX = 3600;
const ROOM_NAME_MAX = 23;
const ROOM_PLACE_MAX = 39;
const CATALOG_POLL_MS = 1500;

const LUTRON_KINDS: Record<string, string> = {
  Dimmed: 'Dimmer',
  Switched: 'Switch',
  WhiteTune: 'Tunable white',
  SpectrumTune: 'Colour',
  ColorTune: 'Colour',
  Shade: 'Shade',
  SwitchedShade: 'Shade'
};

const EMPTY_CATALOG: RoomCatalog = {
  is_loading: false,
  lutron: { error: null, devices: [] },
  hue: { error: null, devices: [] }
};

export function roomDeviceKey (system: RoomSystem, device: RoomCatalogDevice): number | string {
  return system === 'lutron' ? device.zone ?? 0 : device.id ?? '';
}

export function roomKindLabel (device: RoomCatalogDevice | null): string {
  return device ? LUTRON_KINDS[device.kind] || device.kind : '';
}

export function roomDeviceName (device: RoomDevice): string {
  return device.name || (device.system === 'lutron' ? `Lutron zone ${device.key}` : 'Hue light');
}

export const useRoomStore = defineStore('room', () => {
  const apiStore = useApiStore();

  // False on a bar without the room API (stock firmware).
  const isAvailable = ref(false);
  const isLoaded = ref(false);
  const icons = ref<RoomIconInfo[]>([]);
  const frontOffChoices = ref<RoomChoice[]>([]);
  const symbols = ref<Record<string, RoomDevice[]>>({});
  const kelvins = ref<number[]>([]);
  const idleSeconds = ref(30);
  const frontOff = ref('dark');
  const catalog = ref<RoomCatalog>(structuredClone(EMPTY_CATALOG));
  const isCatalogStarted = ref(false);
  const isSaving = ref(false);
  // Devices named from the catalog since the page opened.
  const filledCount = ref(0);
  let catalogTimer: ReturnType<typeof setTimeout> | null = null;

  const editableIcons = computed(() => icons.value.filter(icon => icon.is_editable));
  const deviceCount = computed(() => Object.values(symbols.value).reduce((sum, list) => sum + list.length, 0));
  const symbolCount = computed(() => Object.values(symbols.value).filter(list => list.length > 0).length);

  function fromConfig (config: RoomConfig) {
    const next: Record<string, RoomDevice[]> = {};
    for (const icon of editableIcons.value) {
      next[icon.id] = [];
    }
    for (const target of config.targets) {
      const list = next[target.icon] || (next[target.icon] = []);
      for (const zone of target.lutron || []) {
        list.push({
          system: 'lutron',
          key: zone,
          name: target.names?.[String(zone)] || '',
          place: target.places?.[String(zone)] || ''
        });
      }
      for (const id of target.hue || []) {
        list.push({ system: 'hue', key: id, name: target.names?.[id] || '', place: target.places?.[id] || '' });
      }
    }
    symbols.value = next;
    kelvins.value = [...config.kelvins];
    idleSeconds.value = config.idle_seconds;
    frontOff.value = config.front_off;
  }

  function toConfig (): RoomConfig {
    const targets: RoomTargetConfig[] = [];
    for (const icon of icons.value) {
      const list = symbols.value[icon.id];
      if (!list?.length) {
        continue;
      }
      const target: Required<RoomTargetConfig> = { icon: icon.id, lutron: [], hue: [], names: {}, places: {} };
      for (const device of list) {
        if (device.system === 'lutron') {
          target.lutron.push(Number(device.key));
        } else {
          target.hue.push(String(device.key));
        }
        if (device.name) {
          target.names[String(device.key)] = device.name.slice(0, ROOM_NAME_MAX);
        }
        if (device.place) {
          target.places[String(device.key)] = device.place.slice(0, ROOM_PLACE_MAX);
        }
      }
      targets.push(target);
    }
    return { targets, kelvins: kelvins.value, idle_seconds: idleSeconds.value, front_off: frontOff.value };
  }

  async function fetchRoom (): Promise<void> {
    try {
      const response = await apiStore.apiRequest<RoomResponse>('/api/room');
      icons.value = response.icons;
      frontOffChoices.value = response.front_off;
      fromConfig(response.config);
      isAvailable.value = true;
      isLoaded.value = true;
    } catch (error) {
      if (httpErrorStatus(error) === 404) {
        isAvailable.value = false;
        return;
      }
      await handleHTTPError(error, 'Couldn\'t read the room devices', true);
    }
  }

  async function save (): Promise<boolean> {
    isSaving.value = true;
    try {
      const response = await apiStore.apiRequest<RoomResponse>('/api/room', { method: 'PUT', body: toConfig() });
      fromConfig(response.config);
      return true;
    } catch (error) {
      await handleHTTPError(error, 'Couldn\'t save the room devices');
      await fetchRoom();
      return false;
    } finally {
      isSaving.value = false;
    }
  }

  function findInCatalog (device: RoomDevice): RoomCatalogDevice | null {
    const part = catalog.value[device.system];
    return part.devices.find(item => roomDeviceKey(device.system, item) === device.key) || null;
  }

  // Devices saved without a name or a place (the built-in room lists bare
  // zone numbers) are named from the processor and the bridge.
  function fillNames (): boolean {
    let count = 0;
    for (const list of Object.values(symbols.value)) {
      for (const device of list) {
        const found = findInCatalog(device);
        if (found && ((!device.name && found.name) || (!device.place && found.place))) {
          device.name = device.name || found.name;
          device.place = device.place || found.place;
          ++count;
        }
      }
    }
    filledCount.value += count;
    return count > 0;
  }

  function stopCatalogPolling () {
    if (catalogTimer) {
      clearTimeout(catalogTimer);
      catalogTimer = null;
    }
  }

  async function fetchCatalog (refresh = false): Promise<void> {
    stopCatalogPolling();
    isCatalogStarted.value = true;
    try {
      const response = await apiStore.apiRequest<RoomCatalog>('/api/room/catalog', { method: refresh ? 'POST' : 'GET' });
      catalog.value = response;
    } catch (error) {
      catalog.value = {
        is_loading: false,
        lutron: { error: 'Couldn\'t ask the bar for its devices', devices: [] },
        hue: { error: null, devices: [] }
      };
      console.error('Room catalog', error);
      return;
    }
    if (catalog.value.is_loading) {
      catalogTimer = setTimeout(() => fetchCatalog(false), CATALOG_POLL_MS);
    } else if (isLoaded.value && fillNames()) {
      await save();
    }
  }

  // Puts a device on a symbol, taking it off any other first.
  async function addDevice (iconId: string, system: RoomSystem, device: RoomCatalogDevice): Promise<void> {
    const key = roomDeviceKey(system, device);
    for (const [id, list] of Object.entries(symbols.value)) {
      symbols.value[id] = list.filter(item => !(item.system === system && item.key === key));
    }
    (symbols.value[iconId] ||= []).push({ system, key, name: device.name, place: device.place });
    await save();
  }

  async function removeDevice (iconId: string, index: number): Promise<void> {
    symbols.value[iconId]?.splice(index, 1);
    await save();
  }

  function symbolOf (system: RoomSystem, key: number | string): RoomIconInfo | null {
    return icons.value.find(icon => (symbols.value[icon.id] || []).some(item => item.system === system && item.key === key)) || null;
  }

  return {
    isAvailable,
    isLoaded,
    icons,
    editableIcons,
    frontOffChoices,
    symbols,
    kelvins,
    idleSeconds,
    frontOff,
    catalog,
    isCatalogStarted,
    isSaving,
    filledCount,
    deviceCount,
    symbolCount,
    fetchRoom,
    save,
    fetchCatalog,
    stopCatalogPolling,
    findInCatalog,
    addDevice,
    removeDevice,
    symbolOf
  };
});
