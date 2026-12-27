// Values follow the public C++ enums. Visibility and wording come from the running renderer host.
export const UPSCALE_MODES = Object.freeze(['Off', 'Native anti-aliasing', 'Quality', 'Balanced', 'Performance', 'Ultra Performance']);
export const UPSCALE_TECHNIQUES = Object.freeze(['Automatic', 'NVIDIA DLSS', 'AMD runtime', 'Built-in FSR', 'Temporal reconstruction']);
export const UPSCALE_QUALITY_MESSAGE = 'Choose Cinematic to use upscaling';
export const UPSCALE_CHANGE_FAILED = 'Could not change upscaling. Choose another mode or reload the player.';
export const UPSCALE_TIMEOUT = 'The upscaling change did not finish. Choose another mode or reload the viewer.';

export function readUpscale(mod) {
  const mode = mod._rs_upscale_choice(0), technique = mod._rs_upscale_choice(1);
  if (!Number.isInteger(mode) || !UPSCALE_MODES[mode] || !Number.isInteger(technique) || !UPSCALE_TECHNIQUES[technique])
    throw Error('Invalid viewer upscaling state');
  return { mode, technique, summary: mod.UTF8ToString(mod._rs_upscale_status()),
    eligible: Boolean(mod._rs_upscale_info(0)), preparing: Boolean(mod._rs_upscale_info(1)),
    heldLastPicture: Boolean(mod._rs_upscale_info(2)), techniqueMask: mod._rs_upscale_info(3) };
}

export function techniqueChoices(mask) {
  return UPSCALE_TECHNIQUES.flatMap((label, value) => (mask & (1 << value)) ? [{ label, value }] : []);
}

export function selectUpscale(mod, mode, technique) {
  const state = readUpscale(mod);
  if (!Number.isInteger(mode) || !UPSCALE_MODES[mode] || !Number.isInteger(technique) || !UPSCALE_TECHNIQUES[technique])
    return { ok: false, state, message: UPSCALE_CHANGE_FAILED };
  if (mode && !state.eligible) return { ok: false, state, message: UPSCALE_QUALITY_MESSAGE };
  const ok = mod._rs_set_upscale(mode, technique) === 1;
  return { ok, state: readUpscale(mod), message: ok ? '' : UPSCALE_CHANGE_FAILED };
}

// A paused scene must still submit frames while a quality change prepares or holds its last picture.
// A failed transition must not keep an otherwise idle editor drawing forever.
export class UpscaleTransition {
  constructor(limit = 600) { this.limit = limit; this.reset(); }
  reset() { this.frames = 0; this.message = ''; }
  afterFrame(state) {
    if (!state.preparing && !state.heldLastPicture) { this.reset(); return false; }
    if (++this.frames >= this.limit) { this.message = UPSCALE_TIMEOUT; return false; }
    return true;
  }
}
