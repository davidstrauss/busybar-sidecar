<template>
  <svg
    viewBox="0 0 9 11"
    shape-rendering="crispEdges"
    aria-hidden="true"
    class="h-11 w-9 shrink-0"
  >
    <rect
      v-for="pixel in pixels"
      :key="`${pixel.x}-${pixel.y}`"
      :x="pixel.x"
      :y="pixel.y"
      width="1"
      height="1"
      :class="pixel.className"
    />
  </svg>
</template>

<script setup lang="ts">
// The room screen's symbols, 9x11, as the bar draws them
// (applications/main/room/room_draw.c).
const ART: Record<string, string[]> = {
  bed: ['#........', '#........', '#........', '#........', '#.##.....', '#.##.....', '#.#######', '#########', '#########', '#.......#', '#.......#'],
  closet: ['...###...', '..#...#..', '......#..', '.....#...', '....#....', '....#....', '...#.#...', '..#...#..', '.#.....#.', '#.......#', '#########'],
  door: ['.#######.', '.#.....#.', '.#.....#.', '.#.....#.', '.#.....#.', '.#...#.#.', '.#.....#.', '.#.....#.', '.#.....#.', '.#.....#.', '#########'],
  bath: ['.##......', '#........', '#........', '#........', '#........', '#########', '#.......#', '#.......#', '.#.....#.', '..#####..', '.#.....#.'],
  lamp: ['...###...', '..#...#..', '.#.....#.', '.#.....#.', '.#.....#.', '.#.....#.', '..#...#..', '...#.#...', '...###...', '...###...', '....#....']
};

// A window with its blind half down: b is the blind, # the frame.
const SHADE = ['bbbbbbbbb', '#bbbbbbb#', '#bbbbbbb#', '#bbbbbbb#', '#bbbbbbb#', '#.......#', '#.......#', '#.......#', '#.......#', '#.......#', '#########'];

const props = defineProps<{
  icon: string;
}>();

const pixels = computed(() => {
  const isShade = props.icon.startsWith('shade');
  const art = isShade ? SHADE : ART[props.icon] || ART.lamp!;
  const result: { x: number; y: number; className: string }[] = [];
  art.forEach((line, y) => {
    [...line].forEach((cell, x) => {
      if (cell === '.') {
        return;
      }
      const className = !isShade ? 'fill-amber-400' : cell === 'b' ? 'fill-blue-500' : 'fill-slate-400';
      result.push({ x, y, className });
    });
  });
  return result;
});
</script>
