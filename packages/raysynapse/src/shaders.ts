// Which shader programs a pipeline needs, and how they get into the module.
import { fail } from './errors.js';
import type { Quality } from './options.gen.js';

/** One group from pack-shaders.mjs, which explains the parts. */
export interface Packed {
  readonly format: number;
  readonly files: readonly string[];
  readonly sets: readonly (readonly number[])[];
  readonly of: readonly number[];
  readonly shared: readonly (readonly [set: number, from: number, count: number])[];
  readonly text: string;
  /** Biased cameras share base plus the ordinary camera group loaded beside them. */
  readonly parent?: Group;
  /** Only in base: which build of the package this is. */
  readonly id?: string;
}

// Bundlers find these files because each address is written out.
export const addresses = {
  base: () => new URL('./shaders/base.json', import.meta.url),
  upscaling: () => new URL('./shaders/upscaling.json', import.meta.url),
  'upscale-base': () => new URL('./shaders/upscale-base.json', import.meta.url),
  'upscale-plain': () => new URL('./shaders/upscale-plain.json', import.meta.url),
  'upscale-grid-base': () => new URL('./shaders/upscale-grid-base.json', import.meta.url),
  'upscale-ground': () => new URL('./shaders/upscale-ground.json', import.meta.url),
  'upscale-grid-ground': () => new URL('./shaders/upscale-grid-ground.json', import.meta.url),
  'upscale-occlusion': () => new URL('./shaders/upscale-occlusion.json', import.meta.url),
  'upscale-grid-occlusion': () => new URL('./shaders/upscale-grid-occlusion.json', import.meta.url),
  'upscale-indirect': () => new URL('./shaders/upscale-indirect.json', import.meta.url),
  'upscale-filters': () => new URL('./shaders/upscale-filters.json', import.meta.url),
  'upscale-grid-filters': () => new URL('./shaders/upscale-grid-filters.json', import.meta.url),
  'upscale-refinement': () => new URL('./shaders/upscale-refinement.json', import.meta.url),
  'upscale-grid-refinement': () => new URL('./shaders/upscale-grid-refinement.json', import.meta.url),
  'upscale-motion': () => new URL('./shaders/upscale-motion.json', import.meta.url),
  'upscale-grid-motion': () => new URL('./shaders/upscale-grid-motion.json', import.meta.url),
  'upscale-lobes': () => new URL('./shaders/upscale-lobes.json', import.meta.url),
  'upscale-grid-lobes': () => new URL('./shaders/upscale-grid-lobes.json', import.meta.url),
  'upscale-scatter': () => new URL('./shaders/upscale-scatter.json', import.meta.url),
  'upscale-grid-scatter': () => new URL('./shaders/upscale-grid-scatter.json', import.meta.url),
  'upscale-air-base': () => new URL('./shaders/upscale-air-base.json', import.meta.url),
  'upscale-air-grid-base': () => new URL('./shaders/upscale-air-grid-base.json', import.meta.url),
  'upscale-air-lobes': () => new URL('./shaders/upscale-air-lobes.json', import.meta.url),
  'upscale-air-grid-lobes': () => new URL('./shaders/upscale-air-grid-lobes.json', import.meta.url),
  'upscale-air-scatter': () => new URL('./shaders/upscale-air-scatter.json', import.meta.url),
  'upscale-air-grid-scatter': () => new URL('./shaders/upscale-air-grid-scatter.json', import.meta.url),
  'upscale-air-ground': () => new URL('./shaders/upscale-air-ground.json', import.meta.url),
  'upscale-air-grid-ground': () => new URL('./shaders/upscale-air-grid-ground.json', import.meta.url),
  'upscale-air-occlusion': () => new URL('./shaders/upscale-air-occlusion.json', import.meta.url),
  'upscale-air-grid-occlusion': () => new URL('./shaders/upscale-air-grid-occlusion.json', import.meta.url),
  'upscale-air-indirect': () => new URL('./shaders/upscale-air-indirect.json', import.meta.url),
  'upscale-air-filters': () => new URL('./shaders/upscale-air-filters.json', import.meta.url),
  'upscale-air-grid-filters': () => new URL('./shaders/upscale-air-grid-filters.json', import.meta.url),
  'upscale-air-refinement': () => new URL('./shaders/upscale-air-refinement.json', import.meta.url),
  'upscale-air-grid-refinement': () => new URL('./shaders/upscale-air-grid-refinement.json', import.meta.url),
  'upscale-air-motion': () => new URL('./shaders/upscale-air-motion.json', import.meta.url),
  'upscale-air-grid-motion': () => new URL('./shaders/upscale-air-grid-motion.json', import.meta.url),
  sky: () => new URL('./shaders/sky.json', import.meta.url),
  plain: () => new URL('./shaders/plain.json', import.meta.url),
  direct: () => new URL('./shaders/direct.json', import.meta.url),
  samples: () => new URL('./shaders/samples.json', import.meta.url),
  rest: () => new URL('./shaders/rest.json', import.meta.url),
  lobes: () => new URL('./shaders/lobes.json', import.meta.url),
  scatter: () => new URL('./shaders/scatter.json', import.meta.url),
  reflections: () => new URL('./shaders/reflections.json', import.meta.url),
  fog: () => new URL('./shaders/fog.json', import.meta.url),
  outlines: () => new URL('./shaders/outlines.json', import.meta.url),
  debug: () => new URL('./shaders/debug.json', import.meta.url),
  fire: () => new URL('./shaders/fire.json', import.meta.url),
  ground: () => new URL('./shaders/ground.json', import.meta.url),
  behind: () => new URL('./shaders/behind.json', import.meta.url),
  hidden: () => new URL('./shaders/hidden.json', import.meta.url),
  clusters: () => new URL('./shaders/clusters.json', import.meta.url),
  occlusion: () => new URL('./shaders/occlusion.json', import.meta.url),
  contact: () => new URL('./shaders/contact.json', import.meta.url),
  probes: () => new URL('./shaders/probes.json', import.meta.url),
  indirect: () => new URL('./shaders/indirect.json', import.meta.url),
  filters: () => new URL('./shaders/filters.json', import.meta.url),
  refinement: () => new URL('./shaders/refinement.json', import.meta.url),
  cutouts: () => new URL('./shaders/cutouts.json', import.meta.url),
  'open-sky': () => new URL('./shaders/open-sky.json', import.meta.url),
  weather: () => new URL('./shaders/weather.json', import.meta.url),
  motion: () => new URL('./shaders/motion.json', import.meta.url),
  joint: () => new URL('./shaders/joint.json', import.meta.url),
  'grid-base': () => new URL('./shaders/grid-base.json', import.meta.url),
  'grid-lobes': () => new URL('./shaders/grid-lobes.json', import.meta.url),
  'grid-scatter': () => new URL('./shaders/grid-scatter.json', import.meta.url),
  'grid-ground': () => new URL('./shaders/grid-ground.json', import.meta.url),
  'grid-occlusion': () => new URL('./shaders/grid-occlusion.json', import.meta.url),
  'grid-filters': () => new URL('./shaders/grid-filters.json', import.meta.url),
  'grid-refinement': () => new URL('./shaders/grid-refinement.json', import.meta.url),
  'grid-cutouts': () => new URL('./shaders/grid-cutouts.json', import.meta.url),
  'grid-motion': () => new URL('./shaders/grid-motion.json', import.meta.url),
  'grid-joint': () => new URL('./shaders/grid-joint.json', import.meta.url),
  'air-base': () => new URL('./shaders/air-base.json', import.meta.url),
  'air-lobes': () => new URL('./shaders/air-lobes.json', import.meta.url),
  'air-scatter': () => new URL('./shaders/air-scatter.json', import.meta.url),
  'air-fog': () => new URL('./shaders/air-fog.json', import.meta.url),
  'air-fire': () => new URL('./shaders/air-fire.json', import.meta.url),
  'air-probes': () => new URL('./shaders/air-probes.json', import.meta.url),
  'air-indirect': () => new URL('./shaders/air-indirect.json', import.meta.url),
  'air-ground': () => new URL('./shaders/air-ground.json', import.meta.url),
  'air-occlusion': () => new URL('./shaders/air-occlusion.json', import.meta.url),
  'air-filters': () => new URL('./shaders/air-filters.json', import.meta.url),
  'air-refinement': () => new URL('./shaders/air-refinement.json', import.meta.url),
  'air-cutouts': () => new URL('./shaders/air-cutouts.json', import.meta.url),
  'air-motion': () => new URL('./shaders/air-motion.json', import.meta.url),
  'air-joint': () => new URL('./shaders/air-joint.json', import.meta.url),
  'air-grid-base': () => new URL('./shaders/air-grid-base.json', import.meta.url),
  'air-grid-lobes': () => new URL('./shaders/air-grid-lobes.json', import.meta.url),
  'air-grid-scatter': () => new URL('./shaders/air-grid-scatter.json', import.meta.url),
  'air-grid-ground': () => new URL('./shaders/air-grid-ground.json', import.meta.url),
  'air-grid-occlusion': () => new URL('./shaders/air-grid-occlusion.json', import.meta.url),
  'air-grid-filters': () => new URL('./shaders/air-grid-filters.json', import.meta.url),
  'air-grid-refinement': () => new URL('./shaders/air-grid-refinement.json', import.meta.url),
  'air-grid-cutouts': () => new URL('./shaders/air-grid-cutouts.json', import.meta.url),
  'air-grid-motion': () => new URL('./shaders/air-grid-motion.json', import.meta.url),
  'air-grid-joint': () => new URL('./shaders/air-grid-joint.json', import.meta.url),
};
export type Group = keyof typeof addresses;

/** What groupsFor may leave out by mistake. The engine names a program that it misses, and then these load. */
export const spare: readonly Group[] = ['sky', 'plain', 'direct', 'samples', 'rest'];

/** The groups that a pipeline with these settings draws with. base is always first. `sky` tells whether a picture is behind the scene, `ground` whether terrain has layers, and `behind` whether a surface shader of the game reads what is behind it. */
export function groupsFor(quality: Partial<Quality>, sky: boolean, ground = false, behind = false): Group[] {
  const groups: Group[] = ['base'];
  if (sky) groups.push('sky');
  if (!quality.shadowPages) groups.push('plain');
  if (quality.sceneSamples === 4) groups.push('samples');
  else if (quality.temporalScale === undefined || quality.temporalScale === 'off') groups.push('direct');
  const cameras: [boolean | undefined, Group][] = [
    [quality.lobes, 'lobes'], [quality.scatterBlur, 'scatter'], [quality.ambientOcclusion, 'occlusion'], [(quality.pageFilter ?? 'soft') !== 'soft', 'filters'],
    [quality.directionalRefinement, 'refinement'], [quality.sampleCutouts, 'cutouts'], [quality.differentialMotion, 'motion'], [quality.jointFiltering, 'joint'], [ground, 'ground'],
  ];
  for (const [on, group] of cameras) if (on) groups.push(group);
  if (quality.contactShadows) groups.push('contact');
  if (quality.screenReflections) groups.push('reflections');
  if (quality.fogTile) groups.push('fog');
  if (quality.openSky) groups.push('open-sky');
  if (quality.weather) groups.push('weather');
  if (quality.outlineSamples) groups.push('outlines');
  if (quality.debugDraw) groups.push('debug');
  if (quality.volumes) groups.push('fire');
  if (behind) groups.push('behind');
  // Both are on unless a game turns them off, and read the same depth.
  if (quality.shadowPages && (quality.occlusionCulling !== false || quality.virtualGeometry !== 0)) groups.push('hidden');
  if (quality.shadowPages && quality.virtualGeometry !== 0) groups.push('clusters');
  if (quality.indirectSurfaces) groups.push('indirect');
  if (quality.diffuseGrid) {
    groups.push('probes', 'grid-base');
    for (const [on, group] of cameras) if (on) groups.push(`grid-${group}` as Group);
  }
  // Cameras, fog and fire that know the air of a sky and the weather, under the names of the plain ones.
  if (quality.openSky || quality.weather) groups.push(...groups.map((group) => `air-${group}` as Group).filter((group) => group in addresses));
  if (quality.upscale != null) {
    const cameras = groups.map((group) => `upscale-${group}` as Group).filter((group) => group in addresses);
    groups.push('upscaling', ...cameras);
  }
  return groups;
}

export function unpack(group: Packed, base: Packed, parent?: Packed): [name: string, text: string][] {
  const lines = group.text ? group.text.split('\n') : [], shared = base.text ? base.text.split('\n') : [], texts: string[][] = group.files.map(() => []);
  if (group.parent) {
    if (!parent || parent.format !== 2) return fail('internal', 'The shader files are from different versions of raysynapse. Install the package again and clear the bundler cache');
    if (parent.text) shared.push(...parent.text.split('\n'));
  }
  const give = (set: number, some: readonly string[]): void => { for (const file of group.sets[set]!) texts[file]!.push(...some); };
  // A cache can hold a file of another version.
  if (group.format !== 2 || base.format !== 2 || group.shared.some(([, from, count]) => from + count > shared.length)) fail('internal', 'The shader files are from different versions of raysynapse. Install the package again and clear the bundler cache');
  group.of.forEach((set, i) => give(set, [lines[i]!]));
  for (const [set, from, count] of group.shared) give(set, shared.slice(from, from + count));
  return group.files.map((name, i) => [name, texts[i]!.join('\n')]);
}
